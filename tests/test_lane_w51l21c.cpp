// W51L21C (people_ai follow-ups): the re-made record's +0x20 reads as its NEW class (0x6F9720 /
// 0x4DB6A0 / 0x49B4A0, not the civilian 0x5DD730), the constable and the site supply's accountant /
// lawyer mint through the retail identity chains, and step 6: the id-keyed name pick and the
// voice hash stand-ins are gone from the readers (a pre-v184 save has them written into the records).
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
#include "core/sim/person_identity.h"
#include "core/sim/person_init.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/app_assets.h"
#include "game/sound_events.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::PersonInitCtx;

namespace {

bool l21c_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Counting21c final : goc::core::IRng {
    goc::core::DefaultRng inner;
    std::size_t n = 0;
    std::uint32_t next_u32() override { ++n; return inner.next_u32(); }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

std::optional<goc::core::World> l21c_scene1() {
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

const goc::game::AppAssets& l21c_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<goc::core::PersonLookTables> l21c_looks() {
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

std::size_t l21c_first_person(goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person) return i;
    return all.size();
}

}  // namespace

// ---- item 1: remake_person reads the new class's own vt+0x78 --------------------------------
// 0x6F9720 = C[69] + h + off - f (06F/006F9720: `add cl, byte_9028B8`), 0x4DB6A0 the same with 50
// (@0x4DB6F1 `add bl, 32h`), 0x49B4A0 with 10 (@0x49B4F1 `add bl, 0Ah`), the civilian 0x5DD730
// with -76 (@0x5DD781). The cut gave the hood (and, off by C[69] - 50 / C[69] - 10, the
// other two) the civilian value: 176 low at the stock C[69] = 100.
GOC_TEST(w51l21c_remake_person_reads_the_new_class_baseline) {
    if (!l21c_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l21c_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t i = l21c_first_person(*w);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    EXPECT(i < all.size());
    if (i >= all.size()) return;
    Entity& e = all[i];
    for (int k = 0; k < 4; ++k) {
        e.attitude_hostility[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(40 + k);
        e.attitude_fear[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(30 + 2 * k);
        e.attitude_crime[static_cast<std::size_t>(k)] = 77;
    }
    w->remake_person(i, 29);
    const std::array<std::uint8_t, 4> hood = all[i].attitude_crime;
    w->remake_person(i, 28);
    const std::array<std::uint8_t, 4> head = all[i].attitude_crime;
    w->remake_person(i, 31);
    const std::array<std::uint8_t, 4> lt = all[i].attitude_crime;
    for (std::size_t k = 0; k < 4; ++k) {
        const int h = 40 + static_cast<int>(k), f = 30 + 2 * static_cast<int>(k);
        // off = 0 on the gang's turf, 20 off it: the person's cell decides, the same for all three.
        const int off = (static_cast<std::uint8_t>(hood[k] - (100 + h - f)) == 0) ? 0 : 20;
        EXPECT_EQ(static_cast<int>(hood[k]), (100 + h - f + off) & 0xFF);
        EXPECT_EQ(static_cast<int>(head[k]), (50 + h - f + off) & 0xFF);
        EXPECT_EQ(static_cast<int>(lt[k]), (10 + h - f + off) & 0xFF);
    }
    // The classes are told apart by their constants alone.
    EXPECT_EQ(static_cast<int>(static_cast<std::uint8_t>(hood[0] - head[0])), 50);
    EXPECT_EQ(static_cast<int>(static_cast<std::uint8_t>(head[0] - lt[0])), 40);
}

// ---- item 2: the constable's identity chain (0x516240 f.28-f.37) ----------------------------
// 18 (Mobile_init2) + 1 (+0x60) + 6 (pick #1, pool A) + 8 (CIV pairs) + 2 (male names) + 7 (pick #2,
// pool B), the placement picks not drawn here: 42. Male, +0x0A stays 17, the id from the counter,
// two name marks, +0x0C a pool-B row with +0x60 = 0.
GOC_TEST(w51l21c_constable_identity_chain) {
    if (!l21c_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21c_assets();
    auto looks = l21c_looks();
    EXPECT(looks.has_value() && a.names_dat.has_value());
    if (!looks || !a.names_dat) return;
    goc::core::NameRoller roller(&*a.names_dat);
    Counting21c rng;
    rng.inner.seed(777);
    std::uint32_t counter = 4000;
    PersonInitCtx c{rng};
    c.looks = &*looks;
    c.names = &roller;
    c.next_id = [&] { return counter++; };
    Entity e;
    e.raw_tag = 17;
    goc::core::constable_init_516240_identity(e, c);
    EXPECT_EQ(rng.n, std::size_t{42});
    EXPECT_EQ(static_cast<int>(e.raw_tag), 17);
    EXPECT_EQ(e.gender, 1u);
    EXPECT_EQ(e.id, 4000u);
    EXPECT_EQ(counter, 4001u);
    EXPECT_EQ(e.sprite_row & 3u, 0u);
    std::size_t marks = 0;
    for (const auto& g : roller.grids()) {
        for (const std::uint8_t b : g.male) marks += b;
        for (const std::uint8_t b : g.female) marks += b;
    }
    EXPECT_EQ(marks, std::size_t{2});
}

// ---- item 2: the accountant / lawyer +0x20 channel is 0x462A80's (C[67]) --------------------
GOC_TEST(w51l21c_class_26_27_crime_cache_uses_the_illegal_squeal_base) {
    Counting21c rng;
    rng.inner.seed(31);
    std::uint32_t counter = 1;
    PersonInitCtx c{rng};
    c.next_id = [&] { return counter++; };
    c.turf = [](std::uint32_t, std::uint32_t, int) { return false; };
    for (const std::uint8_t tag : {std::uint8_t{26}, std::uint8_t{27}}) {
        Entity e;
        e.raw_tag = tag;
        goc::core::person_init2_460640(e, c);
        for (std::size_t k = 0; k < 4; ++k)
            EXPECT_EQ(e.attitude_crime[k],
                      static_cast<std::uint8_t>(c.k.illegal_squeal + e.attitude_hostility[k] + 20 -
                                                e.attitude_fear[k]));
    }
}

// ---- step 6: readers have no stand-ins; the pre-v184 migration writes them in --------------
GOC_TEST(w51l21c_unrolled_person_reads_group_zero_and_is_male) {
    if (!l21c_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21c_assets();
    EXPECT(a.names_dat.has_value());
    if (!a.names_dat) return;
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 36;   // a spy: 0x663480 has no init2 (ethnic / first / second all 0)
    e.id = 91234;
    goc::core::PersonName pn;
    EXPECT(goc::core::person_name_parts(&*a.names_dat, e, pn));
    const auto& g0 = a.names_dat->groups()[0];
    EXPECT(!g0.male.empty() && !g0.surname.empty());
    if (g0.male.empty() || g0.surname.empty()) return;
    EXPECT(pn.first == g0.male[0]);
    EXPECT(pn.sur == g0.surname[0]);
    EXPECT(goc::core::person_forename(&*a.names_dat, e) == g0.male[0]);
    // The voice bit: a clear bit is a man (no id ^ group hash).
    e.raw_tag = 16;
    for (std::uint32_t id = 1; id < 200; id += 7) {
        e.id = id;
        e.sprite_row = static_cast<std::uint16_t>(id * 4);
        EXPECT(!goc::game::person_female(e));
    }
    e.gender = 2;
    EXPECT(goc::game::person_female(e));
}

GOC_TEST(w51l21c_pre_v184_load_freezes_the_old_displayed_identity) {
    if (!l21c_install()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = l21c_assets();
    auto w = l21c_scene1();
    EXPECT(w.has_value() && a.names_dat.has_value());
    if (!w || !a.names_dat) return;
    w->set_names(&*a.names_dat);
    const std::size_t i = l21c_first_person(*w);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    e.raw_tag = 16;
    e.gang = -1;
    e.gender = 0;
    e.ethnic = e.first_name = e.second_name = e.nick_name = 0;
    e.name_first.clear();
    e.name_last.clear();
    e.name_nick.clear();
    // What a pre-v184 build showed for him.
    goc::core::PersonName old_parts;
    EXPECT(goc::core::person_name_parts_legacy(&*a.names_dat, e, old_parts));
    const std::uint32_t h = (e.id ^ (static_cast<std::uint32_t>(e.sprite_row) >> 2)) * 2654435761u;
    const std::uint8_t old_gender = ((h >> 16) & 1u) != 0 ? 2 : 1;
    w->debug_freeze_legacy_identities();
    EXPECT(all[i].name_first == old_parts.first);
    EXPECT(all[i].name_last == old_parts.sur);
    EXPECT_EQ(all[i].gender, old_gender);
    goc::core::PersonName now_parts;
    EXPECT(goc::core::person_name_parts(&*a.names_dat, all[i], now_parts));
    EXPECT(now_parts.first == old_parts.first && now_parts.sur == old_parts.sur);
    // A constable stays unmarked: male by the bit being clear.
    Entity cop;
    cop.kind = EntityKind::Person;
    cop.raw_tag = 17;
    EXPECT(!goc::game::person_female(cop));
}
