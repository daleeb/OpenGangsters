// / (L21B, people_ai): the run-time person init chains
// (core/sim/person_init.h), the session name grids and id counter (GOCS v184), the officials'
// top-up 0x663080, the civilian top-up 0x65FA00 f.774-f.792 and the hood top-up's 0x6F1BE0 chain.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/heads/heads.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/sim/person_init.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::PersonInitCtx;

namespace {

bool l21b_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// A scripted stream: the values in order, each draw counted; past the end it wraps.
struct Seq final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return v[i++ % v.size()]; }
    void seed(std::uint32_t) override {}
};

struct Counting final : goc::core::IRng {
    goc::core::DefaultRng inner;
    std::size_t n = 0;
    std::uint32_t next_u32() override { ++n; return inner.next_u32(); }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

std::optional<goc::core::World> l21b_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    auto decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

const goc::game::AppAssets& l21b_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<goc::core::PersonLookTables> l21b_looks() {
    const fs::path root(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return std::nullopt;
    auto heads = goc::assets::HeadsCatalog::load(
        (root / "Graphics" / "Interface" / "640" / "Heads.dat").string(),
        (root / "Graphics" / "Interface" / "640" / "Faces").string(), *pal, *pal);
    auto people = goc::assets::PeopleBank::load((root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!heads || !people) return std::nullopt;
    goc::core::PersonLookTables t;
    for (const auto& c : heads->categories()) t.categories.push_back({c.male_heads, c.female_heads});
    for (const auto& h : heads->heads()) {
        goc::core::PersonLookTables::Head th;
        for (std::size_t k = 0; k < th.feat_count.size() && k < h.feat_count.size(); ++k)
            th.feat_count[k] = h.feat_count[k];
        th.pool = static_cast<std::int16_t>(h.pool);
        t.heads.push_back(th);
    }
    for (const auto& p : people->pools()) t.pools.push_back({p.a, p.b});
    return t;
}

}  // namespace

// ---- Mobile_init2 0x5A2CD0's draw order and stores ---------------------------------
// 1 look tick, 4 x (hostility, fear), gender, ethnic: eleven draws with no tables wired.
GOC_TEST(w51_154_mobile_init2_draw_order_and_stores) {
    Seq rng;
    //        look   k0: h f    k1: h f    k2: h  f    k3: h  f    gender ethnic
    rng.v = {0x1234, 5, 7, 0, 0, 129, 99, 200, 1, 3, 2};
    std::uint32_t counter = 500;
    PersonInitCtx c{rng};
    c.next_id = [&] { return counter++; };
    Entity e;
    e.raw_tag = 16;
    goc::core::mobile_init2_5A2CD0(e, c);
    EXPECT_EQ(rng.i, std::size_t{11});
    EXPECT_EQ(e.look_tick, 0x34u);   // rand(0x1B9) -> +0x44, a byte
    EXPECT_EQ(e.id, 500u);
    EXPECT_EQ(counter, 501u);
    // h = 20 + r % 130; f = clamp(-20 + r % 100 + h).
    EXPECT_EQ(e.attitude_hostility[0], 25u);
    EXPECT_EQ(e.attitude_fear[0], 12u);              // -20 + 7 + 25
    EXPECT_EQ(e.attitude_hostility[1], 20u);
    EXPECT_EQ(e.attitude_fear[1], 0u);               // -20 + 0 + 20 = 0
    EXPECT_EQ(e.attitude_hostility[2], 20u + 129u % 130u);
    EXPECT_EQ(e.attitude_fear[2], 149u + 99u - 20u > 255u ? 255u : 149u + 99u - 20u);
    // +0x20 = (u8)(h - f + 20 - 76) with no turf wired (0x6096B0 false: + 20).
    EXPECT_EQ(e.attitude_crime[0], static_cast<std::uint8_t>(25 - 12 + 20 - 76));
    EXPECT_EQ(e.gender, 1u);   // rand(0x1BC) % 2 == 0 is female: here 3 (odd) -> male
    EXPECT_EQ(e.ethnic, 8u);   // table[2] (cases 2 / 3 -> 0x10 >> 1)
}

GOC_TEST(w51_154_gender_is_even_roll_female) {
    Seq rng;
    rng.v = {0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 2};   // look, 8 pair draws, gender 4 (even), ethnic 2
    std::uint32_t counter = 1;
    PersonInitCtx c{rng};
    c.next_id = [&] { return counter++; };
    Entity e;
    goc::core::mobile_init2_5A2CD0(e, c);
    EXPECT_EQ(e.gender, 2u);
}

// ---- the civilian init's pairs and the +0x20 cache at the placed cell --------------
GOC_TEST(w51_151_civilian_pairs_and_crime_cache) {
    Seq rng;
    // Mobile_init2 (11) + pose + 4 x (h, f).
    rng.v.assign(11, 1);
    rng.v.push_back(3);                          // rand(0x1C6) % 4 = 3
    for (int k = 0; k < 4; ++k) {
        rng.v.push_back(10 + k);                 // h = 20 + (10 + k)
        rng.v.push_back(30);                     // f = clamp(-20 + h + 30)
    }
    PersonInitCtx c{rng};
    c.place_home = [](Entity& e) { e.home_col = 7; e.home_row = 8; e.has_home = true; e.fine_col = 77; e.fine_row = 88; };
    c.place_pos = [](Entity& e) { e.fine_col = 123; e.fine_row = 45; };
    // Gang 1's turf holds the block of (123, 45); the others' do not (0x6096B0).
    c.turf = [](std::uint32_t col, std::uint32_t row, int g) { return col == 123 && row == 45 && g == 1; };
    Entity e;
    e.raw_tag = 16;
    goc::core::civ_init2_5D1FB0(e, c);
    EXPECT_EQ(rng.i, rng.v.size());
    EXPECT_EQ(e.fine_col, 123u);
    EXPECT_EQ(e.home_col, 7u);
    EXPECT(e.has_home);
    EXPECT_EQ(e.sprite_row & 3u, 3u);   // +0x60 folded into +0x0C
    for (int k = 0; k < 4; ++k) {
        const int h = 20 + 10 + k;
        const int f = -20 + h + 30;
        EXPECT_EQ(e.attitude_hostility[static_cast<std::size_t>(k)], static_cast<std::uint8_t>(h));
        EXPECT_EQ(e.attitude_fear[static_cast<std::size_t>(k)], static_cast<std::uint8_t>(f));
        const int off = k == 1 ? 0 : 20;
        EXPECT_EQ(e.attitude_crime[static_cast<std::size_t>(k)],
                  static_cast<std::uint8_t>(h + off - f - 76));
    }
}

// ---- the judge / D.A. inits ---------------------------------------------------------
GOC_TEST(w51_151_judge_init_rolls_and_courthouse) {
    Seq rng;
    rng.v.assign(11 + 1 + 8, 1);   // civ_init2 with no placement: Mobile_init2, pose, 8 pair draws
    for (int k = 0; k < 4; ++k) {
        rng.v.push_back(static_cast<std::uint32_t>(5 + k));   // rand(0x26B): h = 128 + r % 128
        rng.v.push_back(static_cast<std::uint32_t>(40 + k));  // rand(0x19F): f = r % 128
    }
    const std::size_t base = 11 + 1 + 8;
    PersonInitCtx c{rng};
    goc::core::CourtPos6 court;
    court.col = 300;
    court.row = 211;
    court.sub_x = 12;
    court.sub_y = 34;
    Entity e;
    e.raw_tag = 21;
    goc::core::judge_init2_4870E0(e, c, court);
    EXPECT_EQ(rng.i, base + 8);   // no names / tables wired: the draws are civ_init2's + the 8
    EXPECT_EQ(e.gender, 1u);
    EXPECT_EQ(e.fine_col, 300u);
    EXPECT_EQ(e.fine_row, 211u);
    EXPECT_EQ(e.sub_x, 12u);
    EXPECT_EQ(e.sub_y, 34u);
    EXPECT_EQ(e.home_col, static_cast<std::uint8_t>(300 & 0xFF));
    EXPECT_EQ(e.home_row, 211u);
    for (int k = 0; k < 4; ++k) {
        const int h = 128 + 5 + k, f = 40 + k;
        EXPECT_EQ(e.attitude_hostility[static_cast<std::size_t>(k)], static_cast<std::uint8_t>(h));
        EXPECT_EQ(e.attitude_fear[static_cast<std::size_t>(k)], static_cast<std::uint8_t>(f));
        EXPECT_EQ(e.attitude_crime[static_cast<std::size_t>(k)], static_cast<std::uint8_t>(200 + h - f));
    }
}

GOC_TEST(w51_151_da_prosecutor_byte_is_the_last_draw) {
    Seq rng;
    rng.v.assign(11 + 1 + 8, 1);
    for (int k = 0; k < 4; ++k) {
        rng.v.push_back(9);
        rng.v.push_back(9);
    }
    rng.v.push_back(77);   // rand(0xCA)
    PersonInitCtx c{rng};
    goc::core::CourtPos6 court;
    court.col = 10;
    court.row = 20;
    Entity e;
    e.raw_tag = 22;
    goc::core::da_init2_4FBDC0(e, c, court);
    EXPECT_EQ(rng.i, rng.v.size());
    EXPECT_EQ(e.stealth, static_cast<std::uint8_t>(77 % 128 + 128));
    EXPECT_EQ(e.attitude_crime[0], static_cast<std::uint8_t>(200 + (128 + 9) - 9));
}

// ---- the hood chain takes the retail draws -----------------------------------------
// 18 (Mobile_init2) + 1 + 6 + 8 (0x5D1FB0) + 1 + 6 + 8 + 2 + 1 + 1 + 1 (0x460640) + 6 (pick #3)
// + 12 (0x4F2730) + 1 (pose) + 8 (HOOD pairs) = 80, the placement picks aside.
GOC_TEST(w51_153_hood_chain_takes_the_6F1BE0_draws) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21b_assets();
    auto looks = l21b_looks();
    EXPECT(looks.has_value() && a.names_dat.has_value() && a.chargen_table.has_value());
    if (!looks || !a.names_dat || !a.chargen_table) return;
    goc::core::NameRoller roller(&*a.names_dat);
    Counting rng;
    rng.inner.seed(12345);
    std::uint32_t counter = 9000;
    PersonInitCtx c{rng};
    c.looks = &*looks;
    c.names = &roller;
    c.chargen = &*a.chargen_table;
    c.next_id = [&] { return counter++; };
    Entity e;
    e.raw_tag = 29;
    e.type_index = 29;
    goc::core::hood_init2_6F1BE0(e, c);
    EXPECT_EQ(rng.n, std::size_t{80});
    EXPECT_EQ(e.id, 9000u);
    // +0x20 = (u8)(C[69] + h' - f' + 20) with the HOOD pair just drawn (no turf wired).
    for (std::size_t k = 0; k < 4; ++k)
        EXPECT_EQ(e.attitude_crime[k], static_cast<std::uint8_t>(c.k.hood_squeal + e.attitude_hostility[k] +
                                                                 20 - e.attitude_fear[k]));
    // Two names marks (Mobile_init2's and 0x460640's re-roll): the grid holds them.
    std::size_t marks = 0;
    for (const auto& g : roller.grids())
        for (const std::uint8_t b : g.male) marks += b;
    for (const auto& g : roller.grids())
        for (const std::uint8_t b : g.female) marks += b;
    EXPECT_EQ(marks, std::size_t{2});
}

// ---- a minted civilian has no 0x460640 roll: half are women -------------------------
GOC_TEST(w51_154_minted_civilian_is_fifty_percent_female) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21b_assets();
    auto looks = l21b_looks();
    if (!looks || !a.names_dat) { std::printf("  (skipped: no tables)\n"); return; }
    goc::core::NameRoller roller(&*a.names_dat);
    goc::core::DefaultRng rng;
    rng.seed(777);
    std::uint32_t counter = 1;
    PersonInitCtx c{rng};
    c.looks = &*looks;
    c.names = &roller;
    c.next_id = [&] { return counter++; };
    int women = 0;
    const int n = 600;
    for (int i = 0; i < n; ++i) {
        Entity e;
        e.raw_tag = 16;
        goc::core::civ_init2_5D1FB0(e, c);
        women += e.gender == 2 ? 1 : 0;
    }
    std::printf("  minted civilians %d, women %d\n", n, women);
    EXPECT(women > n * 44 / 100 && women < n * 56 / 100);
}

// ---- step 5: the scenario gender bit is the record's whenever the M base ran -------
GOC_TEST(w51_154_scene_gender_loads_with_zero_face) {
    goc::data::MobileRecord m;
    m.has_m = true;
    m.gender_bit = 1;
    m.face_bits = 0;
    Entity e;
    goc::data::apply_person_bytes(e, m);
    EXPECT_EQ(e.gender, 2u);
    goc::data::MobileRecord none;
    none.gender_bit = 1;
    Entity f;
    goc::data::apply_person_bytes(f, none);
    EXPECT_EQ(f.gender, 0u);   // no M base: nothing authored
}

// ---- Scene1's Courthouse POI --------------------------------------------------------
GOC_TEST(w51_151_section2_courthouse_poi) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l21b_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const auto post = w->courthouse_post();
    EXPECT(post.col >= 0 && post.row >= 0);
    std::printf("  courthouse fine (%d, %d) sub (%u, %u)\n", post.col, post.row,
                static_cast<unsigned>(post.sub_x), static_cast<unsigned>(post.sub_y));
    const auto* cell = w->grid()->at(static_cast<std::uint32_t>(post.col), static_cast<std::uint32_t>(post.row));
    EXPECT(cell != nullptr);
    EXPECT(post.sub_x < 96 && post.sub_y < 96);
}

// ---- the officials' top-up ------------------------------------------------------------
GOC_TEST(w51_151_officials_top_up_mints_through_the_courthouse_chain) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l21b_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = w->entities_mutable().all_mutable();
    int killed_j = 0, killed_d = 0;
    for (auto& e : all) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 21 && killed_j < 3) { e.alive = false; ++killed_j; }
        if (e.raw_tag == 22 && killed_d < 2) { e.alive = false; ++killed_d; }
    }
    const std::size_t before = w->entities().all().size();
    const int minted = w->debug_run_officials_top_up();
    std::printf("  killed %d judges %d D.A.s, minted %d\n", killed_j, killed_d, minted);
    EXPECT(minted >= killed_j + killed_d);
    int judges = 0, das = 0;
    const auto post = w->courthouse_post();
    const auto& after = w->entities().all();
    for (std::size_t i = 0; i < after.size(); ++i) {
        const Entity& e = after[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 21) ++judges;
        if (e.raw_tag == 22) ++das;
        if (i >= before) {
            EXPECT_EQ(e.gender, 1u);
            EXPECT_EQ(static_cast<int>(e.fine_col), post.col);
            EXPECT_EQ(static_cast<int>(e.fine_row), post.row);
            EXPECT_EQ(e.home_col, static_cast<std::uint8_t>(post.col & 0xFF));
            EXPECT(e.id < 0x7E000000u);   // the shared counter, not the 0xFFD00000 stand-in
        }
    }
    EXPECT(judges >= 12 || judges + 1 >= 12);   // the seated mayor (if any) leaves the bench count
    EXPECT(das >= 12);
}

// ---- the civilian top-up counts priests and has no cap -------------------------------
GOC_TEST(w51_151_civilian_topup_counts_priests_and_has_no_cap) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l21b_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = w->entities_mutable().all_mutable();
    int alive = 0;
    for (const auto& e : all)
        if (e.alive && ((e.kind == EntityKind::Person && e.raw_tag == 16) ||
                        (e.kind == EntityKind::Building && e.raw_tag == 24)))
            ++alive;
    // Leave 300 under the target 2000: kill civilians until the live count is 1700.
    for (auto& e : all) {
        if (alive <= 1700) break;
        if (e.alive && e.kind == EntityKind::Person && e.raw_tag == 16) {
            e.alive = false;
            --alive;
        }
    }
    if (alive != 1700) { std::printf("  (skipped: scene has too few civilians: %d)\n", alive); return; }
    const std::size_t before = w->entities().all().size();
    w->debug_run_weekly_population();
    int civ = 0;
    const auto& after = w->entities().all();
    for (std::size_t i = before; i < after.size(); ++i)
        if (after[i].kind == EntityKind::Person && after[i].raw_tag == 16) ++civ;
    EXPECT_EQ(civ, 300);   // 2000 - (the live civilians + priests), once, with no 64 cap
}

// ---- the id counter and the name grids ride the save ---------------------------------
GOC_TEST(w51_154_counter_and_name_grid_marks_survive_save) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21b_assets();
    if (!a.names_dat) { std::printf("  (skipped: no names)\n"); return; }
    auto w = l21b_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_names(&*a.names_dat);
    auto& roller = w->debug_names_roller();
    goc::core::DefaultRng rng;
    rng.seed(5);
    std::uint8_t f = 0, s = 0;
    for (int i = 0; i < 3; ++i) EXPECT(roller.roll(static_cast<std::uint8_t>(i), i % 2 == 1, rng, f, s));
    const std::uint32_t counter = w->debug_person_id_counter();
    EXPECT(counter > 1);
    auto count_marks = [](goc::core::NameRoller& r) {
        std::size_t n = 0;
        for (const auto& g : r.grids()) {
            for (const std::uint8_t b : g.male) n += b;
            for (const std::uint8_t b : g.female) n += b;
        }
        return n;
    };
    EXPECT_EQ(count_marks(roller), std::size_t{3});
    const std::string tmp = goctest::temp_fixture("w51l21b_names");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = l21b_scene1();
    EXPECT(fresh.has_value());
    if (!fresh) return;
    fresh->set_names(&*a.names_dat);
    EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
    EXPECT_EQ(count_marks(fresh->debug_names_roller()), std::size_t{3});
    EXPECT_EQ(fresh->debug_person_id_counter(), counter);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The fixture defaults of PersonInitConsts are the stock file's words.
GOC_TEST(w51_154_init_consts_defaults_are_the_stock_file) {
    if (!l21b_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21b_assets();
    if (!a.game_constants) { std::printf("  (skipped: no Constants)\n"); return; }
    const goc::core::PersonInitConsts def;
    const goc::core::PersonInitConsts file = goc::core::PersonInitConsts::from(&*a.game_constants);
    EXPECT_EQ(file.owner_host_range, def.owner_host_range);
    EXPECT_EQ(file.owner_host_base, def.owner_host_base);
    EXPECT_EQ(file.owner_fear_range, def.owner_fear_range);
    EXPECT_EQ(file.owner_fear_base, def.owner_fear_base);
    EXPECT_EQ(file.civ_host_range, def.civ_host_range);
    EXPECT_EQ(file.civ_fear_base, def.civ_fear_base);
    EXPECT_EQ(file.ill_host_range, def.ill_host_range);
    EXPECT_EQ(file.ill_host_base, def.ill_host_base);
    EXPECT_EQ(file.ill_fear_range, def.ill_fear_range);
    EXPECT_EQ(file.ill_fear_base, def.ill_fear_base);
    EXPECT_EQ(file.loyalty_range, def.loyalty_range);
    EXPECT_EQ(file.loyalty_base, def.loyalty_base);
    EXPECT_EQ(file.hood_host_range, def.hood_host_range);
    EXPECT_EQ(file.hood_fear_range, def.hood_fear_range);
    EXPECT_EQ(file.hood_squeal & 0xFF, def.hood_squeal & 0xFF);   // byte_9028B8
    EXPECT_EQ(file.judge_host_base, def.judge_host_base);
    EXPECT_EQ(file.judge_squeal, def.judge_squeal);
    EXPECT_EQ(file.da_host_base, def.da_host_base);
    EXPECT_EQ(file.da_squeal, def.da_squeal);
    std::printf("  C[69] %d C[81] %d C[79] %d C[40] %d C[88] %d\n", file.hood_squeal, file.judge_squeal,
                file.da_squeal, file.ill_host_range, file.loyalty_range);
}
