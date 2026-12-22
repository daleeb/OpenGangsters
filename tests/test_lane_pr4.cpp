// PR4 (player report 2026-12-05): "all my recruits are black". Mobile_init2 0x5A2CD0 rolls the
// gender bit (rand(0x1BC) % 2 == 0: female), the ethnic group (rand(0x1BD) % 29 through its
// table) and the names 0x58DD20 (L136) ahead of its +0x24 face roll; the hood randomizer 0x460640
// then re-rolls the gender, picks the look 0x666CC0
// and re-rolls the names and nickname. The recode's runtime mints ran the face roll
// alone, so every minted recruit kept ethnic 0 (Heads.dat group 0: three male, two female heads).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <algorithm>
#include <set>
#include <string>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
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

struct Pr4Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit Pr4Rig(const char* tag) {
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

}  // namespace

// A generated city's supply (0x654C50 L1351 -> 0x661160) mints every free man on the recruiting
// sites through 0x5A2CD0: the men spread over the ethnic groups, each face is one of his group's
// heads for his gender, and his names come from his group's pools.
GOC_TEST(pr4_minted_recruits_roll_their_ethnic_group_face_and_names) {
    Pr4Rig r("goc_pr4_eth");
    if (!r.ok || !r.assets.names_dat) {
        std::printf("  (no install - skip)\n");
        return;
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));
    const goc::core::PersonLookTables& looks = r.world.appearance_tables();
    if (!looks.ready()) {
        std::printf("  (no look tables - skip)\n");
        return;
    }
    const goc::data::NamesDat& names = *r.assets.names_dat;
    int men = 0, face_ok = 0, name_ok = 0;
    std::set<int> groups;
    const auto& all = r.world.entities().all();
    const auto& topped = r.world.hood_mints();   // Hoods.xtx men: the record's group and face
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.source_section != 0xFE || e.gang >= 0) continue;
        if (std::find(topped.begin(), topped.end(), static_cast<std::uint32_t>(i + 1)) !=
            topped.end())
            continue;
        if (e.raw_tag != 26 && e.raw_tag != 27 && e.raw_tag != 29) continue;
        ++men;
        groups.insert(e.ethnic);
        bool fok = false;
        if (e.ethnic < looks.categories.size()) {
            const auto& list = e.gender == 2 ? looks.categories[e.ethnic].female
                                             : looks.categories[e.ethnic].male;
            for (const std::uint32_t f : list)
                if ((f & 0x3Fu) == (e.face_bits & 0x3Fu)) {
                    fok = true;
                    break;
                }
        }
        if (fok) ++face_ok;
        else
            std::printf("  off-group face: tag %d gender %d ethnic %d head %u\n", e.raw_tag,
                        e.gender, e.ethnic, e.face_bits & 0x3Fu);
        goc::core::PersonName pn;
        if (e.ethnic < names.groups().size() && goc::core::person_name_parts(&names, e, pn)) {
            const auto& g = names.groups()[e.ethnic];
            const auto& pool = e.gender == 2 ? g.female : g.male;
            if (e.first_name < pool.size() && pn.first == pool[e.first_name] &&
                e.second_name < g.surname.size() && pn.sur == g.surname[e.second_name])
                ++name_ok;
        }
    }
    std::printf("  minted free men %d, ethnic groups %zu, faces in group %d, names in group %d\n",
                men, groups.size(), face_ok, name_ok);
    EXPECT(men >= 20);
    EXPECT(groups.size() >= 6);   // 13 groups in the table; ethnic 0 alone was the bug
    EXPECT_EQ(face_ok, men);
    EXPECT_EQ(name_ok, men);
}
