// (lane civnames, 2026-12-06): pr6sim found the tag-16 civilians of a generated
// city reading "Abel Abart" (ethnic 0, name indices 0 / 0) in every city. Retail runs each
// person's vt+0xC on creation: the new-game builder 0x654C50's civilians (step 20, 0x5D1FB0),
// press walkers (step 18, 0x6EFA50 -> 0x702710) and constables (step 22, 0x56D040 -> 0x516240)
// all roll names; a stock scene's people load their authored ones (Scene1's civilians and
// officials were dropped by the loader too).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

struct CivRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit CivRig(const char* tag) {
        if (!assets.load(vfs)) return;
        cfg.game_root = GOC_GAME_ROOT;
        cfg.scene = "Scene1";
        const fs::path ini = fs::path(goctest::temp_fixture_dir(tag).string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        cmd = std::make_unique<goc::game::SimCommands>(world);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, *cmd});
        session = std::make_unique<goc::game::Session>(*ctx);
        ok = true;
    }
};

std::string full_name(const CivRig& r, const Entity& e) {
    goc::core::PersonName pn;
    if (r.assets.names_dat && goc::core::person_name_parts(&*r.assets.names_dat, e, pn))
        return pn.first + " " + pn.sur;
    return {};
}

}  // namespace

namespace {

std::optional<std::vector<goc::data::Section>> civ_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// 0x58DD20 marks each pair it hands out on the session grid of its (group, gender) pool and
// steps past a marked one, so a pair repeats within a pool only once that pool is full.
// Returns the number of people whose (group, gender, first, second) another one already had.
int repeated_pairs(const std::vector<const Entity*>& people) {
    std::set<std::tuple<int, int, int, int>> seen;
    int repeats = 0;
    for (const Entity* e : people)
        if (!seen.insert({e->ethnic, e->gender == 2 ? 1 : 0, e->first_name, e->second_name}).second)
            ++repeats;
    return repeats;
}

}  // namespace

// Step 20 of the new-game builder (0x654C50 @0x655989-@0x6559BD) makes each
// civilian with new(0x70) + 0x5D1D20 and its vt+0xC = 0x407ACC -> 0x5D1FB0 (vtable 0x7803C0
// +0xC): Mobile_init2's gender, group, names and face, the home pick (home := Pos). So a new
// city's civilians carry rolled names (no pair twice in a pool: 0x58DD20's marks), all homed,
// and two cities roll different ones.
GOC_TEST(civnames_generated_civilians_and_constables_roll_their_names_and_cities_differ) {
    std::vector<std::vector<std::string>> seqs;
    for (const std::uint32_t seed : {7u, 1234u}) {
        CivRig r("goc_civnames_civ");
        if (!r.ok || !r.assets.names_dat) {
            std::printf("  (no install - skip)\n");
            return;
        }
        EXPECT(r.session->generate_scene(seed, 1, 1, "L. Test"));
        // 0x4C2FD0 and 0x4F3CE0 clear the gender bit
        // and roll a male first name and surname in the same group.
        for (int which : {World::kOfficialMayor, World::kOfficialFbiHead}) {
            const auto person = r.world.official_person(which);
            const auto& groups = r.assets.names_dat->groups();
            EXPECT_EQ(person.female, 0);
            EXPECT(person.ethnic < groups.size());
            if (person.ethnic >= groups.size()) continue;
            const auto& group = groups[person.ethnic];
            std::string first, last;
            EXPECT(r.world.official_name(which, first, last));
            EXPECT(person.first < group.male.size() && person.second < group.surname.size());
            if (person.first < group.male.size()) EXPECT_EQ(first, group.male[person.first]);
            if (person.second < group.surname.size()) EXPECT_EQ(last, group.surname[person.second]);
        }
        std::vector<const Entity*> civs;
        std::vector<std::string> names;
        int homed = 0, women = 0;
        for (const Entity& e : r.world.entities().all()) {
            if (e.kind != EntityKind::Person || e.raw_tag != 16 || e.source_section != 15) continue;
            civs.push_back(&e);
            names.push_back(full_name(r, e));
            if (e.has_home) ++homed;
            if (e.gender == 2) ++women;
        }
        std::set<std::string> distinct(names.begin(), names.end());
        std::printf("  seed %u: %zu civilians, %zu names, %d homed, %d women, first '%s'\n", seed,
                    civs.size(), distinct.size(), homed, women,
                    names.empty() ? "" : names[0].c_str());
        EXPECT(civs.size() > 100);
        EXPECT_EQ(homed, static_cast<int>(civs.size()));
        EXPECT_EQ(repeated_pairs(civs), 0);
        seqs.push_back(names);
        // Step 22's constables (0x56D040 -> 0x516240's identity half): men, names rolled (no
        // pair twice in a pool), home := the HQ door's low bytes, the pool-B outfit.
        std::vector<const Entity*> cops;
        int cop_men = 0, cop_home = 0, cop_row = 0;
        const auto hq = r.world.justice().chief_post(0);
        EXPECT(hq.col >= 0 && hq.row >= 0);
        // 0x574DF0 calls 0x5D7E30 at 0x575237 and 0x575284 after
        // placement. Seven two-man posts turn away from their anchors.
        // Pin the two stock seeds in officer order, including the
        // different directions at the first and last doors on seed 7.
        const std::vector<int> turns = seed == 7
            ? std::vector<int>{1, 0, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 3, 4}
            : std::vector<int>{3, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
        std::size_t posted = 0;
        int patrol = 0, guard = 0;
        for (const Entity& e : r.world.entities().all()) {
            if (e.kind != EntityKind::Person || e.source_section != 15 ||
                (e.raw_tag != 17 && e.raw_tag != 18))
                continue;
            cops.push_back(&e);
            // 0x516240, after the two 0x58DD20 draws (L32 ->
            // 0x58DD20). +0x3C/3D are names. 0x56D040
            // sets the separate home bytes +0x3E/3F to the HQ afterwards.
            const auto duty = r.world.police_duty_view(
                static_cast<std::size_t>(&e - r.world.entities().all().data()));
            if (duty.role == 3) {
                EXPECT(posted < turns.size());
                if (posted < turns.size()) EXPECT_EQ(e.facing, turns[posted]);
                ++posted;
            } else {
                EXPECT_EQ(e.facing, 0);
            }
            // At the first planning book only the pool and backups are
            // still at the HQ. Assignment must never change home bytes.
            const bool at_hq = e.fine_col == hq.col && e.fine_row == hq.row;
            EXPECT_EQ(at_hq, duty.role == 0 || duty.role == 5);
            if (duty.role == 1) ++patrol;
            if (duty.role == 2) ++guard;
            EXPECT_EQ(e.frame, 0);
            EXPECT_EQ(e.anim_set, e.police_stats[3]);
            EXPECT(!full_name(r, e).empty());
            if (e.gender == 1) ++cop_men;
            if (e.has_home && e.home_col == (hq.col & 0xFF) && e.home_row == (hq.row & 0xFF))
                ++cop_home;
            // (lane people2): his outfit is 0x516240 f.33's second
            // 0x666CC0, pool B of his face's pool for class 17 (066/00666CC0.txt f.75-f.78), no
            // longer the generator's fixed row 1620.
            {
                const auto& t = r.world.appearance_tables();
                const std::size_t head = e.face_bits & 0x3Fu;
                if (head < t.heads.size() && t.heads[head].pool >= 0 &&
                    static_cast<std::size_t>(t.heads[head].pool) < t.pools.size() &&
                    e.sprite_row % 4u == 0) {
                    const auto& b = t.pools[static_cast<std::size_t>(t.heads[head].pool)].b;
                    if (std::find(b.begin(), b.end(),
                                  static_cast<std::uint16_t>(e.sprite_row / 4u)) != b.end())
                        ++cop_row;
                }
            }
        }
        std::printf("  seed %u: %zu constables, first '%s'\n", seed, cops.size(),
                    cops.empty() ? "" : full_name(r, *cops[0]).c_str());
        EXPECT_EQ(posted, turns.size());
        EXPECT_EQ(guard, 14);
        EXPECT_EQ(patrol, seed == 7 ? 45 : 47);
        EXPECT_EQ(cops.size(), 400u);
        EXPECT_EQ(cop_men, static_cast<int>(cops.size()));
        EXPECT_EQ(cop_home, static_cast<int>(cops.size()));
        EXPECT_EQ(cop_row, static_cast<int>(cops.size()));
        EXPECT_EQ(repeated_pairs(cops), 0);
    }
    EXPECT(seqs.size() == 2 && seqs[0] != seqs[1]);
}

// The generated press walkers (0x6EFA50, 8 per org) run their vt+0xC
// 0x702710 (vtable 0x781E58 +0xC): 0x5D1FB0, the man bit, the male names re-rolled, then
// SetPos(org+204) with home := its low bytes, +0x58 := 6.
GOC_TEST(civnames_generated_press_walkers_roll_male_names_and_home_on_the_office) {
    CivRig r("goc_civnames_press");
    if (!r.ok || !r.assets.names_dat) {
        std::printf("  (no install - skip)\n");
        return;
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));
    std::vector<const Entity*> walkers;
    int men = 0, home_ok = 0, set6 = 0;
    for (const Entity& e : r.world.entities().all()) {
        if (e.kind != EntityKind::Person || e.raw_tag != 25) continue;
        walkers.push_back(&e);
        if (e.gender == 1) ++men;
        if (e.has_home && e.home_col == (e.fine_col & 0xFF) && e.home_row == (e.fine_row & 0xFF))
            ++home_ok;
        if (e.anim_set == 6) ++set6;
        std::printf("  walker '%s' ethnic %u at %d,%d\n", full_name(r, e).c_str(), e.ethnic,
                    e.fine_col, e.fine_row);
    }
    EXPECT(!walkers.empty());
    const int n = static_cast<int>(walkers.size());
    EXPECT_EQ(men, n);
    EXPECT_EQ(home_ok, n);
    EXPECT_EQ(set6, n);
    EXPECT_EQ(repeated_pairs(walkers), 0);
}

// A stock scene's people are its file's: the load 0x450F80 builds each record and
// its class load reads the M base (+0x3C / +0x3D names, +0x28 bit 0 and bits 1-4); no vt+0xC
// runs. Scene1's civilians are section 5's L1 (tag 16) and its officials section 22's
// (tags 21 / 22): each keeps its authored names, group and gender bit.
GOC_TEST(civnames_stock_scene_people_keep_their_authored_names) {
    const auto secs = civ_sections("Scene1");
    CivRig r("goc_civnames_stock");
    if (!secs || !r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::map<std::uint32_t, goc::data::MobileRecord> authored;
    for (const auto& s : *secs) {
        if (s.id == 5)
            for (const auto& m : goc::data::parse_section5(s.data).l1)
                if (m.tag == 16) authored[m.id] = m;
        if (s.id == 22) {
            const auto d = goc::data::parse_section22(s.data);
            for (const auto& dr : d.doors21) authored[dr.base.id] = dr.base;
            for (const auto& dr : d.doors22) authored[dr.base.id] = dr.base;
        }
    }
    std::set<std::string> file_names;
    for (const auto& [id, m] : authored)
        file_names.insert(std::to_string(m.ethnic) + "/" + std::to_string(m.first_name) + "/" +
                          std::to_string(m.second_name));
    EXPECT(r.session->load_scene("Scene1"));
    std::map<int, int> people, same;
    std::set<std::string> names;
    for (const Entity& e : r.world.entities().all()) {
        if (e.kind != EntityKind::Person) continue;
        const bool civ = e.raw_tag == 16 && e.source_section == 5;
        const bool official = (e.raw_tag == 21 || e.raw_tag == 22) && e.source_section == 22;
        if (!civ && !official) continue;
        ++people[e.raw_tag];
        names.insert(full_name(r, e));
        const auto it = authored.find(e.id);
        if (it != authored.end() && it->second.first_name == e.first_name &&
            it->second.second_name == e.second_name && it->second.ethnic == e.ethnic &&
            (it->second.gender_bit & 1u) == (e.gender == 2 ? 1u : 0u))
            ++same[e.raw_tag];
    }
    std::printf("  Scene1: %zu authored records, %zu authored identities, %zu loaded names\n",
                authored.size(), file_names.size(), names.size());
    for (const auto& [tag, n] : people)
        std::printf("  tag %d: %d people, %d as authored\n", tag, n, same[tag]);
    EXPECT(people[16] > 0);
    EXPECT(people[21] > 0);
    EXPECT(people[22] > 0);
    for (const auto& [tag, n] : people) EXPECT_EQ(same[tag], n);
}
