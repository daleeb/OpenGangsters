// (the first OpenGangsters playtest).
//  - 0x5D7110 L315's "+0x28 bit 0" female test on the recode's gender
//    encoding (0 unauthored / 1 male / 2 female).
//  - Hood_SetWeapon 0x6F9970's long-gun pose (the sprite word's low bits).
//  - 0x460640's gender roll and the 0x666CC0 look on the minted and generated
//    hoods.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/heads/heads.h"
#include "assets/people/people.h"
#include "assets/pal/palette.h"
#include "core/combat/bout.h"
#include "core/entity/weapon_pose.h"
#include "core/map/city_gen.h"
#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool pt3_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& pt3_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> pt3_fight_world() {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = pt3_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}


}  // namespace

// 0x5D7110 L315's hood arm. A man (gender 1) whose Fists beat his Knives
// fights in set 5 / 4 (rng 0x297), never the women's set 11 (the old `gender & 1` read 1 as
// the female bit); a woman (gender 2) takes 11 with no draw; the unauthored 0 is no woman;
// the ended-order bit gives 0.
GOC_TEST(pt3_bout_gender_male_hood_not_set_11) {
    goc::core::DefaultRng rng;
    rng.seed(11);
    Entity e;
    e.kind = EntityKind::Person;
    e.skills_aux[1] = 60;   // Fists
    e.skills_aux[4] = 10;   // Knives
    int men4 = 0, men5 = 0;
    for (int k = 0; k < 64; ++k) {
        e.gender = static_cast<std::uint8_t>(k % 2);   // 0 unauthored, 1 male
        const std::uint8_t set = goc::core::bout_hood_set(e, rng);
        EXPECT(set == 4 || set == 5);
        (set == 4 ? men4 : men5) += 1;
    }
    EXPECT(men4 > 0 && men5 > 0);
    e.gender = 2;
    EXPECT_EQ(goc::core::bout_hood_set(e, rng), 11);
    e.gender = 1;
    e.skills_aux[1] = 10;   // Fists <= Knives: 11 for anyone
    EXPECT_EQ(goc::core::bout_hood_set(e, rng), 11);
    e.order_ended = true;
    EXPECT_EQ(goc::core::bout_hood_set(e, rng), 0);
}

// ---- -----------------------------------------------------------------------
namespace {

struct Pt3CountRng final : goc::core::IRng {
    std::uint32_t v = 0;
    int draws = 0;
    std::uint32_t next_u32() override { ++draws; return v++; }
    void seed(std::uint32_t) override {}
};

}  // namespace

// Hood_SetWeapon 0x6F9970: the long guns (1 / 2 / 3) store a pose 1..3 with one draw; the
// other codes store pose 0 without one; an unknown code stores weapon 0. The drop
// (0x6F8D70's tail) clears both; the randomizer's roll gives 0 to a pistol man only.
GOC_TEST(pt3_set_weapon_sets_the_long_gun_pose) {
    Entity e;
    e.kind = EntityKind::Person;
    e.sprite_row = 4 * 57 + 2;
    Pt3CountRng rng;
    for (const int ci : {0, 4, 5, 9, 10, 11}) {
        const auto code = static_cast<std::uint8_t>(ci);
        goc::core::hood_set_weapon(e, code, rng);
        EXPECT_EQ(e.weapon, code);
        EXPECT_EQ(e.sprite_row, 4u * 57u);
    }
    EXPECT_EQ(rng.draws, 0);
    for (const int ci : {1, 2, 3}) {
        const auto code = static_cast<std::uint8_t>(ci);
        rng.v = code;   // rand % 3 + 1
        goc::core::hood_set_weapon(e, code, rng);
        EXPECT_EQ(e.weapon, code);
        EXPECT_EQ(e.sprite_row, 4u * 57u + (code % 3u) + 1u);
    }
    EXPECT_EQ(rng.draws, 3);
    goc::core::hood_set_weapon(e, 7, rng);
    EXPECT_EQ(e.weapon, 0);
    EXPECT_EQ(e.sprite_row, 4u * 57u);
    rng.v = 1;
    goc::core::hood_set_weapon(e, 3, rng);
    goc::core::hood_drop_weapon(e);
    EXPECT_EQ(e.weapon, 0);
    EXPECT_EQ(e.sprite_row, 4u * 57u);
    const int before = rng.draws;
    e.weapon = 9;
    goc::core::hood_roll_pose(e, rng);
    EXPECT_EQ(e.sprite_row, 4u * 57u);
    EXPECT_EQ(rng.draws, before);
    e.weapon = 0;
    rng.v = 5;
    goc::core::hood_roll_pose(e, rng);
    EXPECT_EQ(e.sprite_row, 4u * 57u + 3u);
}

// Scene1 through its first AI weeks: every armed AI gang member shows the long gun exactly
// when his weapon is a rifle, shotgun or tommy gun (the weekly 0x6DBFE0 arming).
GOC_TEST(pt3_ai_men_show_the_long_gun_only_when_armed_with_one) {
    if (!pt3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt3_fight_world();
    EXPECT(w.has_value());
    if (!w) return;
    int guard = 0;
    while (w->week() < 3 && ++guard < 200000) w->advance(0.25);
    int long_gun = 0, other = 0, bad = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive || e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        const auto g = static_cast<std::size_t>(e.gang);
        if (g >= w->gangs().size() || w->gangs()[g].human) continue;
        if (e.weapon == 0) continue;   // never armed (the command, a fresh hire)
        const bool lg = e.weapon >= 1 && e.weapon <= 3;
        (lg ? long_gun : other) += 1;
        if (lg != ((e.sprite_row & 3u) != 0)) ++bad;
    }
    std::printf("  week %u: AI men armed with a long gun %d, with a pistol %d, pose mismatches %d\n",
                static_cast<unsigned>(w->week()), long_gun, other, bad);
    EXPECT(long_gun + other > 0);
    EXPECT_EQ(bad, 0);
}

// ---- the generated roster's looks -----------------------------------------
namespace {

std::optional<goc::core::PersonLookTables> pt3_look_tables() {
    const fs::path root(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return std::nullopt;
    auto heads = goc::assets::HeadsCatalog::load(
        (root / "Graphics" / "Interface" / "640" / "Heads.dat").string(),
        (root / "Graphics" / "Interface" / "640" / "Faces").string(), *pal, *pal);
    auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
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

// A generated city's gang rosters (v74, v73, the crew): each man has a rolled face of his
// gender (a woman's from the female heads) and a long-gun pose 1..3 (the randomizer's, his
// weapon the ctor's 0); over 12 seeds some are women. The pre-v105 generator keeps row 3.
GOC_TEST(pt3_generated_roster_rolls_looks_and_pose) {
    if (!pt3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    auto looks = pt3_look_tables();
    auto names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
    EXPECT(tables.has_value() && looks.has_value());
    if (!tables || !looks) return;
    std::vector<std::string> ver, hor;
    int men = 0, women = 0, female_head_ok = 0, posed = 0, faced = 0;
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        goc::core::CityGenParams p;
        p.seed = seed;
        p.width = 40;
        p.height = 32;
        p.person_looks = &*looks;
        auto r = goc::core::generate_city(p, *tables, nullptr, names ? &*names : nullptr, ver,
                                          hor, nullptr);
        if (!r) continue;
        for (const Entity& e : r->entities) {
            if (e.kind != EntityKind::Person || e.gang < 0) continue;
            if (e.raw_tag != 29 && !(e.raw_tag == 28 && e.source_section >= 6 &&
                                     e.source_section <= 9))
                continue;
            if (e.raw_tag == 28 && e.type_index != 31) continue;   // v74 only, not the host
            ++men;
            if (e.face_bits != 0) ++faced;
            if ((e.sprite_row & 3u) != 0) ++posed;
            if (e.gender == 2) {
                ++women;
                const auto& cat = looks->categories[e.ethnic % looks->categories.size()];
                for (const std::uint32_t f : cat.female)
                    if ((f & 0x3Fu) == (e.face_bits & 0x3Fu)) { ++female_head_ok; break; }
            }
        }
        if (seed == 1) {
            goc::core::CityGenParams q = p;
            q.generator_pre_v105 = true;
            auto old = goc::core::generate_city(q, *tables, nullptr, names ? &*names : nullptr,
                                                ver, hor, nullptr);
            EXPECT(old.has_value());
            if (old)
                for (const Entity& e : old->entities)
                    if (e.kind == EntityKind::Person && e.raw_tag == 29 && e.gang >= 0)
                        EXPECT_EQ(e.sprite_row, 3u);
        }
    }
    std::printf("  roster men %d (faced %d, posed %d), women %d (female head %d)\n", men, faced,
                posed, women, female_head_ok);
    EXPECT(men > 0);
    EXPECT_EQ(faced, men);
    EXPECT_EQ(posed, men);
    EXPECT(women > 0);
    EXPECT_EQ(female_head_ok, women);
}

// The site supply's minted hoods (the reserve every gang recruits from) roll 0x460640's gender
// and the 0x666CC0 look: over Scene1's first weeks some are women, each with a female head and
// a female stand-in forename, and every minted hood shows the randomizer's long-gun pose.
GOC_TEST(pt3_minted_hoods_roll_gender_look_and_pose) {
    if (!pt3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt3_fight_world();
    auto looks = pt3_look_tables();
    EXPECT(w.has_value() && looks.has_value());
    if (!w || !looks) return;
    const auto& a = pt3_assets();
    if (a.chargen_table) w->set_chargen_table(&*a.chargen_table);
    if (a.names_dat) w->set_names(&*a.names_dat);
    w->set_appearance_tables(*looks);
    const std::size_t first = w->entities().all().size();
    int guard = 0;
    while (w->week() < 4 && ++guard < 300000) w->advance(0.25);
    int minted = 0, women = 0, female_head = 0, female_name = 0, posed = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = first; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 29 || e.source_section != 0xFE) continue;
        ++minted;
        if (e.weapon == 0 && (e.sprite_row & 3u) != 0) ++posed;
        if (e.gender != 2) continue;
        ++women;
        const auto& cat = looks->categories[e.ethnic % looks->categories.size()];
        for (const std::uint32_t f : cat.female)
            if ((f & 0x3Fu) == (e.face_bits & 0x3Fu)) { ++female_head; break; }
        if (a.names_dat) {
            const std::string fore = goc::core::person_forename(&*a.names_dat, e);
            for (const auto& g : a.names_dat->groups())
                if (std::find(g.female.begin(), g.female.end(), fore) != g.female.end()) {
                    ++female_name;
                    break;
                }
        }
    }
    std::printf("  minted hoods %d (posed unarmed %d), women %d (female head %d, female name %d)\n",
                minted, posed, women, female_head, female_name);
    EXPECT(minted > 0);
    EXPECT(women > 0);
    EXPECT_EQ(female_head, women);
    if (a.names_dat) EXPECT_EQ(female_name, women);
}
