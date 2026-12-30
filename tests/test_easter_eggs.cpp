// The Easter Eggs of New Custom Game. Who the hidden people are, from the original's files; that a game has
// each of them once and that saves keep them; how they are found, and what does not count; the names and the lines the
// original never reads; and what the page and the papers show.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "core/rules/characters.h"
#include "core/rules/mod_tables.h"
#include "core/sim/gang.h"
#include "custom_rig.h"
#include "data/xtx/data_file.h"
#include "game/command_log.h"
#include "game/easter_eggs.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/custom_setup.h"
#include "game/ui/newspaper.h"
#include "menu_rig.h"
#include "test_framework.h"

using goc::core::CharacterId;
using goc::core::CustomGame;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::core::RulePage;
using goc::core::World;
using goc::game::character;
using goc::game::Discoveries;
using goc::game::EggWatch;
using goc::game::MenuPage;
using goc::game::replay_state_hash;
using goc::game::Secret;
using goc::game::ui::CustomSetup;
using goc::game::ui::MenuWidget;
using goctest::CustomRig;
using goctest::rules_with;
using namespace goc::game::ui::menu_id;
namespace book = goc::game::ui::book;
namespace core = goc::core;
namespace fs = std::filesystem;

namespace {

// Hoods.xtx: intelligence, then organisation, business, firearms, fists, knives, arson, explosives, intimidation,
// driving, stealth.
struct Known {
    CharacterId who;
    const char *first, *nick, *last;
    int head;
    std::array<int, 11> stats;
};
const std::array<Known, 4> kLeaders{{
    {core::kLucky, "Ian", "Lucky", "Livingstone", 60, {255, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63}},
    {core::kDiamonds, "Charles", "Diamonds", "Cornwall", 61, {255, 44, 63, 36, 44, 52, 36, 36, 63, 63, 36}},
    {core::kJoker, "Ada", "Joker", "Halpin", 1, {255, 50, 50, 63, 63, 63, 63, 63, 63, 63, 63}},
    {core::kBones, "Indiana", "Bones", "Simmons", -1, {}},
}};
// The Hall of Fame's own men, in the file's order.
const std::array<const char*, core::kHistorical> kHall{"Capone",   "Luciano", "Torrio", "Yale",  "O'Banion", "Weiss",
                                                       "Moran", "Genovese", "Schulz", "Genna", "Masseria"};

std::array<int, 11> stats_of(const Entity& e) {
    return {e.intelligence, e.organisation, e.business, e.firearms, e.skills_aux[1], e.skills_aux[4],
            e.skills_aux[0], e.skills_aux[3], e.intimidation, e.skills_aux[2], e.stealth};
}

goc::game::Session::CustomGamePtr game_of(CharacterId leader, core::CustomRules rules = {},
                                          std::array<CharacterId, core::kCrewMax> crew = {}) {
    CustomGame g{std::move(rules), {}};
    g.leader = leader;
    g.crew = crew;
    return std::make_shared<const CustomGame>(std::move(g));
}

bool start(CustomRig& rig, const std::string& pick, const goc::game::Session::CustomGamePtr& game) {
    core::CityGenParams::LeaderIdentity menu;   // the player's own, as the app hands it over
    menu.first = "John";
    menu.nick = "The Baker";
    menu.last = "Smith";
    menu.ethnic = 3;
    menu.face = 5;
    rig.session->set_leader_blob(menu);
    return rig.session->start_pick(pick, 1, 1, "J. Smith", game).started;
}

const Entity* boss(const World& w, std::size_t g = 0) {
    const std::uint32_t b1 = w.designated_boss_index1(g);
    return b1 == 0 || b1 > w.entities().size() ? nullptr : &w.entities().all()[b1 - 1];
}

const goc::data::HoodRecord& record(const CustomRig& rig, CharacterId who) {
    return rig.assets.hoods_table->record(who - 1u);
}

// How many of the city's people are this record's, a leader who is him left out.
int people_of(const CustomRig& rig, CharacterId who) {
    int n = 0;
    for (const Entity& e : rig.world.entities().all())
        if (e.kind == EntityKind::Person && e.alive && &e != boss(rig.world) && core::is_of_record(e, record(rig, who))) ++n;
    return n;
}

struct Identity {
    std::string first, nick, last;
    bool female = false;
    int ethnic = -1;
    std::uint32_t face = 0;
};
Identity identity(const World& w, std::size_t g) {
    Identity i;
    EXPECT(w.command_identity(g, i.first, i.nick, i.last, i.female, i.ethnic, i.face));
    return i;
}

void check_leader(const CustomRig& rig, CharacterId who) {
    const auto c = character(rig.assets, who, true);
    EXPECT(c.has_value());
    if (!c) return;
    const Identity i = identity(rig.world, 0);
    EXPECT_EQ(i.first + "|" + i.nick + "|" + i.last, c->name.first + "|" + c->name.nick + "|" + c->name.last);
    EXPECT_EQ(i.female, c->person.gender == 2);
    EXPECT_EQ(i.ethnic, static_cast<int>(c->person.ethnic));
    EXPECT_EQ(i.face & 0x7FFFu, c->person.face_bits & 0x7FFFu);
    EXPECT_EQ(rig.world.gangs()[0].name, std::string(1, c->name.first[0]) + ". " + c->name.last);
}

const std::array<const char*, 3> kPicks{"new:20260712", "Scene1", "Scene4"};   // Scene4: Open Season
constexpr std::array<CharacterId, 3> kNeverPlaced{22, 35, 36};                  // in no map's people

void rivals_gone(World& w) {
    for (std::size_t g = 1; g < w.gangs().size(); ++g) const_cast<core::GangDef&>(w.gangs()[g]).active = false;
}

std::uint32_t bit(Secret s) { return 1u << static_cast<int>(s); }

}  // namespace

// ---- the original's files ---------------------------------------------------------------------------------

GOC_TEST(cg16_egg_records_are_the_originals) {
    CustomRig rig("egg_rec");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    for (const Known& k : kLeaders) {
        const auto c = character(rig.assets, k.who, false);
        EXPECT(c && c->record);
        if (!c || !c->record) continue;
        EXPECT_EQ(c->name.first + "|" + c->name.nick + "|" + c->name.last,
                  std::string(k.first) + "|" + k.nick + "|" + k.last);
        if (k.head < 0) continue;
        EXPECT_EQ(static_cast<int>(c->person.face_bits & 0x3Fu), k.head);
        Entity e;
        core::give_record_skills(e, *c->record);
        EXPECT(stats_of(e) == k.stats);
    }
    const auto& bones = record(rig, core::kBones);
    EXPECT_EQ(static_cast<int>(bones.skills[0]), 63);   // organisation, arson, stealth
    EXPECT_EQ(static_cast<int>(bones.skills[5]), 63);
    EXPECT_EQ(static_cast<int>(bones.skills[9]), 63);
    // Ada: a woman with a man's head in the file. A leader gets one of the women's, the hood stays as she is.
    const auto hood = character(rig.assets, core::kJoker, false), lady = character(rig.assets, core::kJoker, true);
    const auto& women = rig.assets.heads_cat->categories()[record(rig, core::kJoker).ethnic].female_heads;
    EXPECT(hood && lady && lady->person.gender == 2);
    EXPECT(std::ranges::find(women, hood->person.face_bits & 0x3Fu) == women.end());
    EXPECT(std::ranges::find(women, lady->person.face_bits & 0x3Fu) != women.end());
    EXPECT_EQ(static_cast<int>(record(rig, core::kJoker).head), 1);
}

GOC_TEST(cg16_egg_historical_portraits) {
    CustomRig rig("egg_hst");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(rig.assets.historical.size(), core::kHistorical);
    std::set<std::string> names;
    for (std::size_t i = 0; i < kHall.size(); ++i) {
        const auto who = static_cast<CharacterId>(core::kFirstHistorical + i);
        const auto c = character(rig.assets, who, true);
        EXPECT(c && !c->record);
        if (!c) continue;
        EXPECT_EQ(c->name.last, std::string(kHall[i]));
        EXPECT((c->person.face_bits & 0x3Fu) < rig.assets.heads_cat->heads().size());
        EXPECT(goc::game::character_story(who)[0] != '\0');
        names.insert(c->name.full());
    }
    EXPECT_EQ(names.size(), core::kHistorical);
}

// The register goes by the whole identity: no two records are the same person, and every named hood of the ten
// maps is one record's.
GOC_TEST(cg16_egg_forty_identities) {
    CustomRig rig("egg_forty");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(rig.assets.hoods_table->size(), core::kTemplates);
    std::set<std::string> names;
    for (std::size_t a = 0; a < core::kTemplates; ++a) {
        Entity e;
        core::give_record_identity(e, rig.assets.hoods_table->record(a));
        for (std::size_t b = 0; b < core::kTemplates; ++b)
            EXPECT_EQ(core::is_of_record(e, rig.assets.hoods_table->record(b)), a == b);
        const auto c = character(rig.assets, core::template_id(a), false);
        EXPECT(c.has_value());
        if (c) names.insert(c->name.full());
    }
    EXPECT_EQ(names.size(), core::kTemplates);
    std::array<int, core::kTemplates> seen{};
    for (int m = 1; m <= 10; ++m) {
        EXPECT(start(rig, "Scene" + std::to_string(m), nullptr));
        int here = 0;
        for (std::size_t r = 0; r < core::kTemplates; ++r)
            if (const int n = people_of(rig, core::template_id(r)); n != 0) {
                EXPECT_EQ(n, 1);
                ++seen[r];
                ++here;
            }
        std::printf("  Scene%d: %d of the forty, %zu gangs\n", m, here, rig.world.gangs().size());
    }
    for (std::size_t r = 0; r < core::kTemplates; ++r)
        EXPECT_EQ(seen[r] == 0, std::ranges::find(kNeverPlaced, core::template_id(r)) != kNeverPlaced.end());
}

// The three whom no map has come up in new cities like all others, and on a map when a hood's place is free.
GOC_TEST(cg16_egg_all_forty_can_be_met) {
    CustomRig rig("egg_meet");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    std::set<std::size_t> met;
    int cities = 0;
    while (met.size() < core::kTemplates && cities < 60) {
        EXPECT(start(rig, "new:" + std::to_string(1000 + 37 * ++cities), nullptr));
        for (std::size_t r = 0; r < core::kTemplates; ++r)
            if (people_of(rig, core::template_id(r)) != 0) met.insert(r);
    }
    std::printf("  all forty within %d new cities\n", cities);
    EXPECT_EQ(met.size(), core::kTemplates);
    EXPECT(start(rig, "Scene1", nullptr));
    int late = 0;
    for (int week = 0; week < 40 && late < 3; ++week) {
        for (const std::uint32_t i1 : rig.world.hood_list())
            const_cast<Entity&>(rig.world.entities().all()[i1 - 1]).alive = false;
        (void)rig.world.debug_hood_top_up();
        late = 0;
        for (const CharacterId who : kNeverPlaced) late += rig.world.hoods_used()[who - 1u] != 0 ? 1 : 0;
    }
    EXPECT_EQ(late, 3);
}

// ---- the cast ---------------------------------------------------------------------------------------------

GOC_TEST(cg16_egg_leader_leads_a_new_city_and_a_map) {
    CustomRig rig("egg_lead");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    for (const Known& k : kLeaders)
        for (const char* pick : kPicks) {
            EXPECT(start(rig, pick, game_of(k.who)));
            check_leader(rig, k.who);
            const Entity* b = boss(rig.world);
            EXPECT(b != nullptr);
            if (!b) continue;
            Entity e;
            core::give_record_skills(e, record(rig, k.who));
            EXPECT(stats_of(*b) == stats_of(e));
            // Once in the city, and not for hire: the original's own mark for a man who is taken.
            EXPECT_EQ(static_cast<int>(rig.world.hoods_used()[k.who - 1u]), 1);
            EXPECT_EQ(people_of(rig, k.who), 0);
            rig.weeks(3);
            EXPECT_EQ(people_of(rig, k.who), 0);
            check_leader(rig, k.who);
        }
    // The men of the Hall of Fame: names and face, and the skills of the leader whose place they take.
    for (const char* pick : kPicks) {
        EXPECT(start(rig, pick, game_of(0)));
        const auto own = stats_of(*boss(rig.world));
        for (std::size_t i = 0; i < core::kHistorical; i += 5) {
            const auto who = static_cast<CharacterId>(core::kFirstHistorical + i);
            EXPECT(start(rig, pick, game_of(who)));
            check_leader(rig, who);
            EXPECT(stats_of(*boss(rig.world)) == own);
        }
    }
}

// Without him the men come up for hire as ever: what the test above sees is the holding back.
GOC_TEST(cg16_egg_open_season_keeps_the_other_one) {
    CustomRig rig("egg_other");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(start(rig, "Scene4", nullptr));
    EXPECT_EQ(people_of(rig, core::kLucky), 1);
    EXPECT_EQ(people_of(rig, core::kDiamonds), 1);
    const std::size_t all = rig.world.entities().size();
    EXPECT(start(rig, "Scene4", game_of(core::kLucky)));
    EXPECT_EQ(people_of(rig, core::kLucky), 0);
    EXPECT_EQ(people_of(rig, core::kDiamonds), 1);
    EXPECT_EQ(rig.world.entities().size(), all);   // another of the forty stands in his place
    EXPECT(start(rig, "Scene4", game_of(core::kDiamonds)));
    EXPECT_EQ(people_of(rig, core::kLucky), 1);
    EXPECT_EQ(people_of(rig, core::kDiamonds), 0);
}

GOC_TEST(cg16_egg_crew_starts_in_the_gang) {
    CustomRig rig("egg_crew");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const std::array<CharacterId, 3> crew{core::kBones, 22, core::kDiamonds};
    for (const char* pick : kPicks) {
        const auto gang = [&] {
            return std::ranges::count_if(rig.world.entities().all(), [](const Entity& e) {
                return e.kind == EntityKind::Person && e.gang == 0;
            });
        };
        EXPECT(start(rig, pick, game_of(0)));
        const auto before = gang();
        EXPECT(start(rig, pick, game_of(core::kLucky, {}, crew)));
        EXPECT_EQ(gang(), before);
        check_leader(rig, core::kLucky);
        for (const CharacterId who : crew) {
            EXPECT_EQ(people_of(rig, who), 1);
            EXPECT_EQ(static_cast<int>(rig.world.hoods_used()[who - 1u]), 1);
            for (const Entity& e : rig.world.entities().all()) {
                if (e.kind != EntityKind::Person || &e == boss(rig.world) || !core::is_of_record(e, record(rig, who))) continue;
                EXPECT_EQ(static_cast<int>(e.gang), 0);
                EXPECT(e.wage > 0);
                Entity r;
                core::give_record_skills(r, record(rig, who));
                EXPECT(stats_of(e) == stats_of(r));
            }
        }
        rig.weeks(2);
        for (const CharacterId who : crew) EXPECT(people_of(rig, who) <= 1);
    }
}

GOC_TEST(cg16_egg_historical_rivals) {
    CustomRig rig("egg_rivals");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto capone = static_cast<CharacterId>(core::kFirstHistorical);
    std::set<std::string> across;
    for (const char* pick : {"new:20260712", "new:5", "new:77", "Scene1", "Scene4"})
        for (const CharacterId leader : {CharacterId{0}, capone}) {
            EXPECT(start(rig, pick, game_of(leader, rules_with({{Rule::HistoricalRivals, 1}}))));
            std::set<std::string> here;
            for (std::size_t g = 0; g < rig.world.gangs().size(); ++g) {
                const Identity i = identity(rig.world, g);
                here.insert(i.last);
                if (g == 0) continue;
                EXPECT(std::ranges::find(kHall, i.last) != kHall.end());
                EXPECT_EQ(rig.world.gangs()[g].name, std::string(1, i.first[0]) + ". " + i.last);
                across.insert(i.last);
            }
            EXPECT_EQ(here.size(), rig.world.gangs().size());   // nobody twice
            if (leader == capone) EXPECT(here.contains("Capone"));
            // In the book each wears what he wears in the Hall of Fame, and nobody else's picture changes.
            if (!rig.assets.heads_cat_640) continue;
            const auto& people = rig.world.entities().all();
            std::set<std::uint32_t> bosses;
            for (std::size_t g = leader == capone ? 0 : 1; g < rig.world.gangs().size(); ++g) {
                const std::uint32_t b = rig.world.designated_boss_index1(g);
                bosses.insert(b);
                const auto place = static_cast<std::size_t>(std::ranges::find(kHall, people[b - 1].name_last) - kHall.begin());
                goc::assets::Appearance want = book::person_appearance(*rig.assets.heads_cat_640, people[b - 1], 0, &rig.world);
                EXPECT_EQ(want.outfit_class, 3);
                want.seed = place == 0 ? 1u : static_cast<std::uint32_t>(place);
                book::BookState st;
                const goc::assets::Sprite* got = book::popup_portrait(st, rig.assets, people[b - 1],
                                                                      book::face_seed_bias(rig.world), &rig.world);
                const goc::assets::Sprite hall = rig.assets.heads_cat_640->compose(want, 64);
                EXPECT(got && got->pixels.size() == hall.pixels.size() &&
                       std::memcmp(got->pixels.data(), hall.pixels.data(), hall.pixels.size() * sizeof(hall.pixels[0])) == 0);
            }
            for (std::size_t i = 0; i < people.size(); ++i)
                if (!bosses.contains(static_cast<std::uint32_t>(i + 1))) EXPECT_EQ(book::hall_of_fame_seed(rig.assets, people[i]), 0u);
        }
    EXPECT(across.size() > 3);
}

GOC_TEST(cg16_egg_none_is_the_game_without) {
    CustomRig a("egg_none_a"), b("egg_none_b");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(!CustomGame{}.changed());
    EXPECT(game_of(core::kLucky)->changed() && game_of(0, {}, {core::kBones})->changed());
    for (const char* pick : kPicks) {
        // After a game with all of it, as the app starts the next: nothing is left.
        EXPECT(start(a, pick, game_of(core::kDiamonds, rules_with({{Rule::TeamNames, 1}, {Rule::HistoricalRivals, 1}}), {5, 6, 7})));
        EXPECT(start(a, pick, nullptr));
        EXPECT(start(b, pick, nullptr));
        a.weeks(2);
        b.weeks(2);
        EXPECT_EQ(replay_state_hash(a.world), replay_state_hash(b.world));
        EXPECT(goctest::differing_parts(a.world, b.world).empty());
        EXPECT_EQ(identity(a.world, 0).first, identity(b.world, 0).first);
    }
}

GOC_TEST(cg16_egg_saves) {
    CustomRig a("egg_from"), b("egg_to");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    const fs::path file = goctest::temp_fixture("cg16_egg_save");
    const std::array<CharacterId, 3> crew{4, core::kBones, 0};
    for (const CharacterId who : {core::kLucky, core::kJoker, static_cast<CharacterId>(107)})
        for (const char* pick : {"new:20260712", "Scene4"}) {
            const auto game = game_of(who, rules_with({{Rule::Money, 40000}, {Rule::TeamNames, 1}, {Rule::HistoricalRivals, 1}}), crew);
            EXPECT(start(a, pick, game));
            a.weeks(2);
            EXPECT(core::save_world_state(a.world, a.session->scene_name, file.string()));
            const auto back = b.session->start_save(file.string(), 1, 1, "");
            EXPECT(back.started);
            if (!back.started) continue;
            EXPECT_EQ(replay_state_hash(b.world), replay_state_hash(a.world));
            EXPECT(b.world.custom_game() && b.world.custom_game()->leader == who && b.world.custom_game()->crew == crew);
            check_leader(b, who);
            EXPECT_EQ(identity(b.world, 1).last, identity(a.world, 1).last);
            // Both play on alike.
            a.weeks(2);
            b.weeks(2);
            EXPECT_EQ(replay_state_hash(b.world), replay_state_hash(a.world));
            // Again, from the start: the loaded game knows who plays.
            const auto again = b.world.custom_game();
            EXPECT(again != nullptr);
            if (again) EXPECT(start(b, pick, std::make_shared<const CustomGame>(*again)));
            check_leader(b, who);
            EXPECT_EQ(people_of(b, core::kBones), 1);
        }
    // A save of a game without any, and the mark of the money cheat.
    for (const bool cheat : {false, true}) {
        EXPECT(start(a, "Scene1", nullptr));
        if (cheat) a.cmd->cheat_cash({0, 50000});
        EXPECT_EQ(a.world.cheated(), cheat);
        EXPECT(core::save_world_state(a.world, a.session->scene_name, file.string()));
        EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
        EXPECT(b.world.custom_game() == nullptr);
        EXPECT_EQ(b.world.cheated(), cheat);
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// ---- the names and lines the original never reads ----------------------------------------------------------

GOC_TEST(cg16_egg_team_names) {
    CustomRig rig("egg_teams");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto& names = rig.assets.unused.team_names;
    for (const std::string& n : names) EXPECT(!n.empty());
    EXPECT_EQ(std::set<std::string>(names.begin(), names.end()).size(), names.size());
    const auto teams = [&](std::vector<std::pair<std::string, int>>& out) {
        for (const Entity& e : rig.world.entities().all())   // a boss has the class too, and no team
            if (e.kind == EntityKind::Person && e.raw_tag == 28 && e.gang >= 0 && !e.team_name.empty())
                out.emplace_back(e.team_name, e.gang);
    };
    for (const char* pick : kPicks) {
        std::vector<std::pair<std::string, int>> off, on;
        EXPECT(start(rig, pick, game_of(0)));
        teams(off);
        EXPECT(start(rig, pick, game_of(0, rules_with({{Rule::TeamNames, 1}}))));
        teams(on);
        EXPECT_EQ(off.size(), on.size());
        EXPECT(!on.empty());
        for (const auto& [name, gang] : off) EXPECT(std::ranges::find(names, name) == names.end());
        std::set<std::pair<std::string, int>> once;
        for (const auto& t : on) {
            EXPECT(std::ranges::find(names, t.first) != names.end());
            EXPECT(once.insert(t).second);   // no two teams of a gang alike
        }
        // The best skill decides, and a name the player typed stays.
        const auto& all = rig.world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].gang == 0 && all[i].raw_tag == 28 && !all[i].team_name.empty()) {
                const auto s = all[i].hood_skills();
                const auto best = static_cast<std::size_t>(std::ranges::max_element(s) - s.begin());
                if (std::ranges::count_if(all, [](const Entity& e) { return e.gang == 0 && !e.team_name.empty(); }) == 1)
                    EXPECT_EQ(all[i].team_name, names[best]);
                EXPECT(rig.cmd->set_team_name({static_cast<std::uint32_t>(i), "The Bakers"}).ok);
                rig.weeks(1);
                EXPECT_EQ(rig.world.entities().all()[i].team_name, std::string("The Bakers"));
                break;
            }
    }
}

GOC_TEST(cg16_egg_failed_orders) {
    CustomRig rig("egg_failed");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto& lines = rig.assets.unused.failed_orders;
    int kinds = 0;
    for (const std::string& l : lines) {
        EXPECT(l != "NULL");
        kinds += l.empty() ? 0 : 1;
    }
    std::printf("  %zu rows, %d with a line\n", lines.size(), kinds);
    EXPECT(kinds > 10);
    std::vector<decltype(core::debug_save_section_hashes(rig.world))> played;
    for (const bool on : {false, true}) {
        EXPECT(start(rig, "Scene1", game_of(0, rules_with({{Rule::FailedOrders, on ? 1 : 0}, {Rule::Money, 40000}}))));
        rig.world.set_planning_enabled(false);
        core::TelegramRawEvent ev;
        for (std::size_t i = 0; i < rig.world.entities().size() && ev.reporter_index1 == 0; ++i) {
            const Entity& e = rig.world.entities().all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == 0 && e.raw_tag == 29)
                ev.reporter_index1 = static_cast<std::uint32_t>(i + 1);
        }
        ev.kind = core::TelegramKind::OrderFailed;
        for (std::size_t k = 1; k < lines.size(); ++k) {
            rig.world.telegram_feed().composed().clear();
            ev.order_kind = static_cast<decltype(ev.order_kind)>(k);
            rig.world.telegram_feed().push_raw(ev);
            rig.world.advance(rig.world.scheduler().tick_seconds());
            int told = 0;   // one message, the file's or the original's own
            for (const auto& m : rig.world.telegram_feed().composed()) {
                const bool plain = m.message.ends_with(" order failed.");
                const bool line = !lines[k].empty() && m.message == lines[k];
                if (!plain && !line) continue;
                ++told;
                EXPECT_EQ(line, on && !lines[k].empty());
            }
            EXPECT_EQ(told, 1);
        }
        played.push_back(core::debug_save_section_hashes(rig.world));
    }
    // The city plays on alike: only the words are others, and the setting itself in the save's head.
    for (std::size_t i = 0; i < played[0].size(); ++i)
        if (played[0][i] != played[1][i]) EXPECT_EQ(played[0][i].first, std::string("hdr_meta"));
}

// ---- how they are found -----------------------------------------------------------------------------------

namespace {

struct Goals {
    CustomRig rig;
    EggWatch watch;
    explicit Goals(const char* tag) : rig(tag) {}
    Discoveries now() const { return Discoveries::read(*rig.settings); }
    void look(bool match = false) { watch.look(*rig.settings, rig.world, &*rig.assets.hoods_table, match); }
    void week(bool match = false) { EggWatch::look_at_week(*rig.settings, rig.world, match); }
    bool play(const std::string& pick, const goc::game::Session::CustomGamePtr& game = nullptr) {
        watch.forget();
        return start(rig, pick, game);
    }
    void wealth(std::int64_t all) {   // cash, goods, cars and businesses together
        rig.world.debug_set_gang_cash(0, all - (rig.world.gang_wealth_rating(0) - rig.world.gangs()[0].cash));
        EXPECT_EQ(rig.world.gang_wealth_rating(0), all);
    }
};

}  // namespace

GOC_TEST(cg16_egg_million) {
    Goals g("egg_million");
    if (!g.rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto found = [&] { return g.now().has(Secret::Diamonds); };
    EXPECT(g.play("Scene1"));
    g.wealth(goc::game::kMillion - 1);
    g.week();
    EXPECT(!found());
    g.rig.world.debug_set_gang_cash(0, 1000);   // a rival's million is not the player's
    g.rig.world.debug_set_gang_cash(1, 5'000'000);
    g.week();
    EXPECT(!found());
    g.wealth(goc::game::kMillion);
    g.week(true);   // a match
    g.rig.world.set_tutorial(true);
    g.week();
    g.rig.world.set_tutorial(false);
    g.rig.world.set_cheated(true);
    g.week();
    EXPECT(!found());
    // Changed money, a mod and a starting crew do not count.
    const auto richer = rules_with({{Rule::Money, 100000}});
    const auto modded = std::make_shared<const CustomGame>(CustomGame{
        {}, {{"crime.txt", core::mod_text_clean(goc::data::read_data_file(GOC_GAME_ROOT, "Data\\crime.txt").text)}}});
    EXPECT(g.play("Scene1", game_of(0, richer)));
    g.wealth(goc::game::kMillion);
    g.week();
    EXPECT(g.play("Scene1", game_of(0, {}, {core::kBones})));
    g.wealth(goc::game::kMillion);
    g.week();
    EXPECT(!found());
    EXPECT(g.play("Scene1", modded));
    EXPECT(!goc::game::goals_count(g.rig.world, false));
    // The page's own switches, the fixes and another leader are up to the player.
    EXPECT(g.play("Scene1", game_of(core::kLucky, rules_with({{Rule::TeamNames, 1}, {Rule::FailedOrders, 1}, {Rule::FixOriginalBugs, 1}}))));
    EXPECT(goc::game::goals_count(g.rig.world, false));
    g.wealth(goc::game::kMillion);
    g.week();
    EXPECT(found());
    EXPECT_EQ(g.now().found, bit(Secret::Diamonds));
}

GOC_TEST(cg16_egg_wins) {
    Goals g("egg_wins");
    if (!g.rig.ok) { std::puts("  (skipped: no install)"); return; }
    // A short game's win, here for money, is no full game's.
    EXPECT(g.play("Scene1", game_of(0, rules_with({{Rule::Goal, 2}, {Rule::GoalWealth, 25000}}))));
    g.rig.world.debug_set_gang_cash(0, 60000);
    g.rig.weeks(1);
    EXPECT(g.rig.world.outcome() == core::Outcome::WinMoney);
    g.week();
    EXPECT_EQ(g.now().found, 0u);
    EXPECT(g.play("Scene1"));
    g.week();
    EXPECT_EQ(g.now().found, 0u);
    EXPECT_EQ(g.rig.world.gangs().size(), std::size_t{4});
    rivals_gone(g.rig.world);
    g.rig.weeks(1);
    EXPECT(g.rig.world.outcome() == core::Outcome::WinEliminate);
    g.week();
    EXPECT_EQ(g.now().found, bit(Secret::Lucky) | bit(Secret::Joker));
    // Once: the same win again gives nothing new, and a paper that was read stays read.
    goc::game::secret_was_in_the_news(*g.rig.settings, Secret::Lucky);
    g.week();
    EXPECT(goc::game::secret_in_the_news(*g.rig.settings) == Secret::Joker);
    // Kept: a new start of the program reads them.
    goc::game::Settings later(g.rig.ini);
    EXPECT(Discoveries::read(later).may_lead(core::kLucky) && Discoveries::read(later).may_lead(core::kJoker));
    EXPECT(!Discoveries::read(later).may_lead(core::kBones));
    EXPECT(goc::game::secret_in_the_news(later) == Secret::Joker);
    goc::game::secret_was_in_the_news(later, Secret::Joker);
    goc::game::Settings again(g.rig.ini);
    EXPECT(!goc::game::secret_in_the_news(again));
    EXPECT_EQ(Discoveries::read(again).found, bit(Secret::Lucky) | bit(Secret::Joker));
}

GOC_TEST(cg16_egg_fires) {
    Goals g("egg_fires");
    if (!g.rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(g.play("Scene1"));
    g.rig.world.set_career_stamp(77);
    std::size_t mine = 0, his = 0;
    for (std::size_t i = 0; i < g.rig.world.entities().size(); ++i) {
        const Entity& e = g.rig.world.entities().all()[i];
        if (e.kind == EntityKind::Person && e.raw_tag == 29 && e.gang == 0) mine = i;
        if (e.kind == EntityKind::Person && e.raw_tag == 29 && e.gang == 1) his = i;
    }
    const auto fire = [&](std::size_t who, bool done = true, core::OrderKind kind = core::OrderKind::TorchBusiness) {
        core::EndedOrder o;
        o.entity_index = static_cast<std::uint32_t>(who);
        o.kind = kind;
        o.carried_out = done;
        g.rig.world.debug_order_ended(o);
    };
    fire(mine);
    fire(mine, false);                            // it failed
    fire(his);                                    // another gang's
    fire(mine, true, core::OrderKind::BombBusiness);
    g.rig.weeks(1);
    g.look();
    EXPECT_EQ(g.now().fires, 1);
    g.look();
    EXPECT_EQ(g.now().fires, 1);
    // The same week once more, from its save: the fires of it are known.
    g.watch.forget();
    g.look();
    EXPECT_EQ(g.now().fires, 1);
    fire(mine);
    g.rig.weeks(1);
    g.rig.world.set_cheated(true);
    g.look();
    EXPECT_EQ(g.now().fires, 1);
    g.rig.world.set_cheated(false);
    for (int i = 0; i < goc::game::kFiresWanted - 2; ++i) fire(mine);
    g.rig.weeks(1);
    g.look();
    EXPECT(g.now().fires == goc::game::kFiresWanted - 1 && !g.now().has(Secret::Bones));
    fire(mine);
    g.rig.weeks(1);
    g.look();
    EXPECT_EQ(g.now().fires, goc::game::kFiresWanted);
    EXPECT_EQ(g.now().found, bit(Secret::Bones));
}

GOC_TEST(cg16_egg_register_fills_as_they_join) {
    Goals g("egg_register");
    if (!g.rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(g.play("Scene4"));
    g.look();
    const int first = g.now().hoods_met();
    const auto put_in = [&](CharacterId who, int gang) {   // somebody of the city becomes him, in that gang
        for (const Entity& e : g.rig.world.entities().all())
            if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && &e != boss(g.rig.world)) {
                Entity& m = const_cast<Entity&>(e);
                core::give_record_identity(m, record(g.rig, who));
                m.name_first.clear();
                m.name_nick.clear();
                m.name_last.clear();
                m.gang = static_cast<std::int8_t>(gang);
                return;
            }
    };
    put_in(core::kDiamonds, 1);   // he works for a rival
    g.look();
    EXPECT(!g.now().met(1));
    put_in(core::kDiamonds, 0);
    g.rig.world.set_tutorial(true);
    g.look();
    EXPECT(!g.now().met(1));
    g.rig.world.set_tutorial(false);
    g.look();
    EXPECT(g.now().met(1) && g.now().hoods_met() == first + 1);
    // He is out of the gang again, and stays in the register.
    put_in(core::kBones, 0);
    g.look();
    EXPECT(g.now().met(1) && g.now().met(core::kBones - 1u));
    EXPECT(!g.now().may_join(core::kBones) && !g.now().has(Secret::Crew));
    for (std::size_t r = 0; r < core::kTemplates; ++r) {
        put_in(core::template_id(r), 0);
        g.look(r % 2 == 0);   // matches count as well: hiring is hiring
    }
    EXPECT_EQ(g.now().hoods_met(), static_cast<int>(core::kTemplates));
    EXPECT(g.now().has(Secret::Crew) && g.now().may_join(core::kBones));
    EXPECT_EQ(g.now().all(), static_cast<int>(core::kTemplates) + 1);
}

GOC_TEST(cg16_egg_hall_and_cheat) {
    Goals g("egg_hall");
    if (!g.rig.ok) { std::puts("  (skipped: no install)"); return; }
    std::vector<goc::game::HofRecord> hall(11);
    for (auto& r : hall) {
        r.is_default = true;
        r.first = "Al";
    }
    EggWatch::look_at_hall(*g.rig.settings, hall);
    EXPECT_EQ(g.now().found, 0u);
    hall[8].is_default = false;   // the first week's place
    EggWatch::look_at_hall(*g.rig.settings, hall);
    EXPECT_EQ(g.now().found, 0u);
    hall[4].is_default = false;
    EggWatch::look_at_hall(*g.rig.settings, hall);
    EXPECT_EQ(g.now().found, bit(Secret::Historical));
    for (std::size_t i = 0; i < core::kHistorical; ++i)
        EXPECT(g.now().may_lead(static_cast<CharacterId>(core::kFirstHistorical + i)));
    EXPECT(!g.now().may_lead(core::kLucky) && g.now().may_lead(0));
    hall[8].wealth = goc::game::kMillion;   // earned before there were Easter Eggs
    EggWatch::look_at_hall(*g.rig.settings, hall);
    EXPECT_EQ(g.now().found, bit(Secret::Historical) | bit(Secret::Diamonds));
    // EGG-02: a score of a game whose goals do not count (the money cheat) earns nothing, in a later session either.
    g.rig.settings->set_str("EASTER_EGGS", "");
    hall[4].goals_count = hall[8].goals_count = false;
    for (const auto& rows : {hall, goc::game::hof_parse(goc::game::hof_serialize(hall))}) {
        EXPECT(rows.size() == hall.size() && !rows[4].goals_count && !rows[8].goals_count && rows[3].goals_count);
        EggWatch::look_at_hall(*g.rig.settings, rows);
        EXPECT_EQ(g.now().found, 0u);
    }
    EggWatch::cheat_used(*g.rig.settings);
    EXPECT(g.now().has(Secret::Hanson));
    // A line that is not one of these is an empty one.
    for (const char* line : {"", "x", "2 127 127 0 0 0 0", "1 7"}) {
        g.rig.settings->set_str("EASTER_EGGS", line);
        EXPECT_EQ(g.now().all(), 0);
    }
    g.rig.settings->set_str("EASTER_EGGS", "1 4294967295 4294967295 18446744073709551615 900 0 0");
    EXPECT_EQ(g.now().all(), goc::game::kDiscoveries);
    EXPECT_EQ(g.now().fires, goc::game::kFiresWanted);
}

// ---- the page and the papers ------------------------------------------------------------------------------

namespace {

struct EggPage : goctest::menu::PaintRig {
    goc::game::Session::CustomGamePtr game;
    explicit EggPage(const std::string& tag) : PaintRig(tag) { build(); }
    void build() {
        build_menu();
        menu->hooks.start_custom = [this](const std::string&, goc::game::Session::CustomGamePtr g) {
            game = std::move(g);
        };
        step({});
    }
    bool press(int id) {
        const MenuWidget* w = item(id);
        if (!w || !w->enabled) return false;
        click_win(static_cast<float>(w->rect.x + w->rect.w / 2), static_cast<float>(w->rect.y + w->rect.h / 2));
        settle();
        return true;
    }
    void open(int page = 0) {
        if (menu->state.page != MenuPage::CustomGame) EXPECT(press(kIdNewCustomGame));
        EXPECT(press(kIdSetupTab0 + CustomSetup::kEggs));
        EXPECT(press(kIdEggPage0 + page));
    }
    void find(std::uint32_t secrets, std::uint64_t hoods = 0) {
        Discoveries d;
        d.found = d.told = secrets;
        d.hoods = hoods;
        d.write(*settings);
        build();
    }
    CustomGame begin() {
        game = nullptr;
        EXPECT(press(kIdPagePrimary));
        settle();
        if (menu->state.page != MenuPage::CustomGame) menu->state.page = MenuPage::Main;
        step({});
        return game ? *game : CustomGame{};
    }
};

}  // namespace

GOC_TEST(rc18_bonus_unlocks_are_exclusive_and_resettable) {
    EggPage r("rc18_unlock");
    if (!r.ok) { goctest::skip("no install"); return; }
    r.settings->set_str("CUSTOM_GAME", "elite_hoods=5|");
    r.open(4);
    EXPECT(!r.press(kIdEliteHoods));
    EXPECT_EQ(r.begin().rules.elite_hoods, 0);
    for (int i = 0; i < 3; ++i) {
        const int found = i == 0 ? 1 : i == 1 ? 5 : 15;
        r.find(0, (1ull << found) - 1);
        r.open(4);
        if (i < 2) EXPECT(!r.press(kIdEliteHoods + i + 1));
        EXPECT(r.press(kIdEliteHoods + i));
        EXPECT_EQ(r.menu->setup().rules.elite_hoods, 2 * i + 1);
        EXPECT(r.press(kIdEliteHoods + i));
        EXPECT_EQ(r.menu->setup().rules.elite_hoods, 0);
    }
    EXPECT(r.press(kIdEliteHoods));
    EXPECT(r.press(kIdEliteHoods + 2));
    EXPECT_EQ(r.begin().rules.elite_hoods, 5);
    r.open(4);
    EXPECT(r.press(kIdEggReset));
    EXPECT(r.press(kIdEggReset));
    EXPECT_EQ(r.begin().rules.elite_hoods, 0);
}

GOC_TEST(rc18_diplomacy_at_begin_respects_acceptance_and_broken_pacts) {
    CustomRig rig("rc18_pacts");
    if (!rig.ok) { goctest::skip("no install"); return; }
    auto& w = rig.world;
    for (int chance : {0, 100}) {
        core::CustomRules rules;
        rules.rivals[1].stance[0] = core::kStanceWar + 1;
        rules.rivals[1].acceptance = chance;
        if (!start(rig, "new:20260712", game_of(0, rules))) { EXPECT(false); return; }
        w.set_planning_enabled(true);
        w.enter_planning();
        w.set_player_stance(0, 1, core::kStanceCeaseFire);
        EXPECT_EQ(w.gangs()[1].stance[0], core::kStanceWar);
        w.begin_working_week();
        EXPECT((w.gangs()[1].stance[0] == core::kStanceCeaseFire) == (chance == 100));
    }
    int base = 0;
    for (int anger : {0, 100}) {
        core::CustomRules rules;
        rules.rivals[1].stance[0] = core::kStanceAlliance + 1;
        rules.rivals[1].betrayal = anger;
        if (!start(rig, "new:20260712", game_of(0, rules))) { EXPECT(false); return; }
        w.set_planning_enabled(true);
        w.enter_planning();
        w.set_player_stance(0, 1, core::kStanceWar);
        w.set_player_stance(0, 1, core::kStanceAlliance);
        EXPECT_EQ(w.gangs()[1].hostility[0], 106);
        w.set_player_stance(0, 1, core::kStancePeace);
        w.begin_working_week();
        if (!anger) base = w.gangs()[1].hostility[0];
        else EXPECT(w.gangs()[1].hostility[0] > base + 50);
    }
}

GOC_TEST(rc18_five_star_recruits_survive_a_save_once) {
    CustomRig a("rc18_bonus"), b("rc18_load");
    if (!a.ok || !b.ok) { goctest::skip("no install"); return; }
    const fs::path file = goctest::temp_fixture("rc18_recruits");
    const auto count = [](const World& w) {
        int n = 0;
        for (const auto& e : w.entities().all())
            if (e.alive && e.gang == 0 && e.raw_tag == 29 && !e.crew_leader_index1 &&
                stats_of(e) == kLeaders[0].stats) ++n;
        return n;
    };
    for (const char* pick : {"new:20260712", "Scene1"}) {
        core::CustomRules rules;
        rules.elite_hoods = 5;
        rules.rivals[1].acceptance = 70;
        rules.rivals[1].betrayal = 30;
        EXPECT(core::CustomRules::parse(rules.text()) == rules);
        EXPECT(start(a, pick, game_of(0, rules)));
        EXPECT_EQ(count(a.world), 5);
        EXPECT(a.world.cheated() && !goc::game::goals_count(a.world, false));
        EXPECT(core::save_world_state(a.world, a.session->scene_name, file.string()));
        EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
        EXPECT(b.world.custom_game() && b.world.custom_game()->rules == rules);
        EXPECT_EQ(count(b.world), 5);
        EXPECT(b.world.cheated());
        EXPECT_EQ(replay_state_hash(a.world), replay_state_hash(b.world));
    }
    fs::remove(file);
}

GOC_TEST(cg16_egg_page_leaders) {
    EggPage r("egg_leaders");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    r.open();
    // Locked: all alike, and not to be had - not by a settings file that names one either.
    const goc::assets::Sprite* shadow = r.item(kIdEggTile0) ? r.item(kIdEggTile0)->picture : nullptr;
    EXPECT(shadow && shadow->w == 64);
    for (int i = 0; i < 4; ++i) {
        EXPECT(r.press(kIdEggTile0 + i));
        EXPECT(r.item(kIdEggTile0 + i)->picture == shadow && r.item(kIdEggTile0 + i)->selected);
        EXPECT(r.item(kIdEggUse) && !r.item(kIdEggUse)->enabled);
    }
    r.settings->set_str("CUSTOM_GAME", "leader=1|crew=4|crew=5|historical_rivals=1|");
    r.build();
    r.open();
    CustomGame g = r.begin();
    EXPECT_EQ(static_cast<int>(g.leader), 0);
    EXPECT(g.crew == CustomGame{}.crew);
    EXPECT(g.rules.get(Rule::HistoricalRivals) == 0);

    // One earned: his own picture, and he leads until the player takes his place again.
    r.find(bit(Secret::Diamonds));
    r.open();
    EXPECT(r.item(kIdEggTile0)->picture == r.item(kIdEggTile0 + 2)->picture);
    EXPECT(r.item(kIdEggTile0 + 1)->picture != r.item(kIdEggTile0)->picture);
    EXPECT(r.press(kIdEggTile0 + 1));
    EXPECT(r.press(kIdEggUse));
    EXPECT_EQ(r.menu->setup().changes(CustomSetup::kEggs), 1);
    EXPECT_EQ(static_cast<int>(r.begin().leader), static_cast<int>(core::kDiamonds));
    r.build();   // kept with the page's other settings
    r.open();
    EXPECT_EQ(static_cast<int>(r.begin().leader), static_cast<int>(core::kDiamonds));
    r.open();
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::You)));
    EXPECT(r.item(kIdOwnLeader) && !r.item(kIdChangeDetails));
    EXPECT(r.press(kIdOwnLeader));
    EXPECT(!r.item(kIdOwnLeader) && r.item(kIdChangeDetails));
    EXPECT_EQ(static_cast<int>(r.begin().leader), 0);
    // The men of the Hall of Fame are found together.
    r.find(bit(Secret::Historical));
    r.open(1);
    EXPECT(r.press(kIdEggTile0 + 10));
    EXPECT(r.press(kIdEggUse));
    EXPECT_EQ(static_cast<int>(r.begin().leader), core::kFirstHistorical + 10);
    r.open(1);
    EXPECT(r.press(kIdRestoreDefaults));
    EXPECT_EQ(static_cast<int>(r.begin().leader), 0);
}

GOC_TEST(cg16_egg_page_hoods_and_crew) {
    EggPage r("egg_hoods");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    r.find(bit(Secret::Lucky), 0b1011);
    r.open(2);
    const auto* shadow = r.item(kIdEggTile0 + 2)->picture;
    EXPECT(r.item(kIdEggTile0)->picture != shadow && r.item(kIdEggTile0 + 1)->picture != shadow);
    EXPECT(r.item(kIdEggTile0 + 39) && r.item(kIdEggTile0 + 39)->picture == shadow && !r.item(kIdEggTile0 + 40));
    EXPECT(!r.item(kIdEggUse));   // not before all forty are met
    r.find(bit(Secret::Lucky) | bit(Secret::Crew), (1ull << 40) - 1);
    r.open(2);
    for (const int i : {0, 7, 38}) {
        EXPECT(r.press(kIdEggTile0 + i));
        EXPECT(r.press(kIdEggUse));
    }
    EXPECT(r.press(kIdEggTile0 + 12));
    EXPECT(!r.press(kIdEggUse));   // three are enough
    EXPECT(r.begin().crew == (std::array<CharacterId, 3>{1, 8, 39}));
    r.open(2);
    EXPECT(r.press(kIdEggTile0 + 7));
    EXPECT(r.press(kIdEggUse));    // out again
    EXPECT(r.press(kIdEggPage0));
    EXPECT(r.press(kIdEggUse));    // Lucky leads, so he is no hood of his own
    const CustomGame g = r.begin();
    EXPECT_EQ(static_cast<int>(g.leader), 1);
    EXPECT(g.crew == (std::array<CharacterId, 3>{39, 0, 0}));
}

GOC_TEST(cg16_egg_page_switches_and_reset) {
    EggPage r("egg_files");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const auto live = [&](Rule id) {
        for (const auto& row : r.menu->setup().rows(CustomSetup::kEggs))
            if (row.rule == id) return row.live;
        return false;
    };
    r.open(3);
    EXPECT(live(Rule::TeamNames) && live(Rule::FailedOrders) && !live(Rule::HistoricalRivals));
    EXPECT(r.press(kIdSetupNext0));
    EXPECT(r.press(kIdSetupNext0 + 1));
    EXPECT(!r.press(kIdSetupNext0 + 2));
    CustomGame g = r.begin();
    EXPECT(g.rules.get(Rule::TeamNames) == 1 && g.rules.get(Rule::FailedOrders) == 1 && g.rules.get(Rule::HistoricalRivals) == 0);
    r.find(bit(Secret::Historical), 3);
    r.open(3);
    EXPECT(live(Rule::HistoricalRivals) && r.press(kIdSetupNext0 + 2));
    EXPECT(r.begin().rules.get(Rule::HistoricalRivals) == 1);
    // Forgetting asks once more, and anything else pressed is a no.
    r.open(4);
    EXPECT(r.press(kIdEggReset));
    EXPECT(r.press(kIdEggTile0 + 3));
    EXPECT(r.press(kIdEggReset));
    EXPECT_EQ(Discoveries::read(*r.settings).all(), 3);
    EXPECT(r.press(kIdEggReset));
    EXPECT_EQ(Discoveries::read(*r.settings).all(), 0);
    EXPECT(!r.item(kIdEggReset)->enabled);
    EXPECT(r.begin().rules.get(Rule::HistoricalRivals) == 0);
}

// Without the files that the original never reads, or the tables of its people, the page says so and works.
GOC_TEST(cg16_egg_page_without_the_files) {
    EggPage r("egg_nofiles");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    r.assets.unused = {};
    r.assets.historical.clear();
    r.assets.hoods_table.reset();
    r.assets.mg_lr1.reset();
    EXPECT(!character(r.assets, core::kLucky, true) && !character(r.assets, core::kFirstHistorical, true));
    r.find((1u << goc::game::kSecrets) - 1, (1ull << 40) - 1);
    for (int page = 0; page < 5; ++page) {
        r.open(page);
        r.paint(MenuPage::CustomGame);
        if (page < 2) EXPECT(!r.item(kIdEggUse)->enabled);
    }
    for (const auto& row : r.menu->setup().rows(CustomSetup::kEggs)) EXPECT(!row.live || row.rule == Rule::HistoricalRivals);
    EXPECT_EQ(static_cast<int>(r.begin().leader), 0);
}

// Every page at every size of window, with everything found and with nothing.
GOC_TEST(cg16_egg_page_at_all_sizes) {
    EggPage r("egg_sizes");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    for (const auto& [w, h] : {std::pair{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1920, 1080}, {3840, 2160}}) {
        r.fb.w = w;
        r.fb.h = h;
        r.fb.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), goc::assets::Rgba{0, 0, 0, 255});
        for (const bool all : {false, true}) {
            r.find(all ? (1u << goc::game::kSecrets) - 1 : 0, all ? (1ull << 40) - 1 : 0);
            for (int page = 0; page < 5; ++page) {
                r.open(page);
                r.paint(MenuPage::CustomGame);
                for (const MenuWidget& m : r.menu->items())
                    EXPECT(m.rect.x >= 0 && m.rect.y >= 0 && m.rect.x + m.rect.w <= w && m.rect.y + m.rect.h <= h);
                // Nothing of the page's own controls lies on another.
                const auto& items = r.menu->items();
                for (std::size_t a = 0; a < items.size(); ++a)
                    for (std::size_t b = a + 1; b < items.size(); ++b) {
                        const auto &p = items[a].rect, &q = items[b].rect;
                        if (items[a].id < kIdEggPage0 && items[b].id < kIdEggPage0) continue;
                        EXPECT(p.x + p.w <= q.x || q.x + q.w <= p.x || p.y + p.h <= q.y || q.y + q.h <= p.y);
                    }
            }
        }
    }
}

GOC_TEST(cg16_egg_page_not_in_a_match) {
    CustomSetup match;
    match.leader = core::kLucky;
    match.crew = {4, 5, 0};
    EXPECT_EQ(match.changes(CustomSetup::kEggs), 3);
    const std::string kept = match.memo();
    CustomSetup back;
    back.recall(kept);
    EXPECT(back.leader == core::kLucky && back.crew == match.crew);
    // Numbers that are nobody, a man twice, and the leader among his own hoods.
    back.recall("leader=77|crew=4|crew=4|crew=1000|crew=-1|crew=abc|");
    EXPECT(back.leader == 0 && back.crew == (std::array<CharacterId, 3>{4, 0, 0}));
    back.recall("leader=4|crew=4|crew=101|");
    EXPECT(back.leader == 4 && back.crew == (std::array<CharacterId, 3>{}));
}

GOC_TEST(cg16_egg_papers) {
    EggPage r("egg_papers");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    std::string shown;
    r.menu->hooks.draw_extra = [&](goc::present::Framebuffer&, Secret what) {
        shown += std::to_string(static_cast<int>(what));
    };
    Discoveries d;
    d.found = (1u << goc::game::kSecrets) - 1;
    d.write(*r.settings);
    r.menu->state.after_extra = MenuPage::HallOfFame;
    r.menu->state.page = MenuPage::Extra;
    r.step({});
    for (std::size_t i = 0; i < goc::game::kSecrets; ++i) {   // one paper each, a click turns it
        EXPECT(r.menu->state.page == MenuPage::Extra);
        r.paint(MenuPage::Extra);
        EXPECT(r.press(kIdExtra));
    }
    EXPECT(r.menu->state.page == MenuPage::HallOfFame);
    EXPECT_EQ(shown, std::string("0123456"));
    EXPECT_EQ(Discoveries::read(*r.settings).told, d.found);
}

// EGG-01: a preset file that asks for the Historical Rivals does not unlock them.
GOC_TEST(review_a_preset_does_not_unlock_the_rivals) {
    namespace fs = std::filesystem;
    EggPage r("review_rivals");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const fs::path dir = goctest::temp_fixture_dir("review_egg_presets");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    CustomSetup shared;
    shared.folder = dir;
    shared.rules.set(Rule::Police, 25);
    shared.rules.set(Rule::HistoricalRivals, 1);
    shared.history_found = true;
    shared.elite_limit = 5;
    shared.rules.elite_hoods = 3;
    EXPECT(shared.save_preset("From a friend"));
    for (const bool found : {false, true}) {
        r.find(found ? bit(Secret::Historical) : 0u, found ? 31ull : 0ull);
        r.settings->set_str("CUSTOM_GAME", "");
        r.build();
        r.menu->preset_folder = dir.string();
        EXPECT(r.press(kIdNewCustomGame));
        EXPECT(r.press(kIdSetupPresetPrev));   // the last one: ours. The Easter Eggs tab stays closed.
        EXPECT_EQ(r.menu->setup().preset_name(), std::string("From a friend"));
        EXPECT_EQ(r.menu->setup().rules.get(Rule::HistoricalRivals), found ? 1 : 0);
        const CustomGame g = r.begin();
        EXPECT_EQ(g.rules.get(Rule::Police), 25);
        EXPECT_EQ(g.rules.get(Rule::HistoricalRivals), found ? 1 : 0);
        EXPECT_EQ(g.rules.elite_hoods, found ? 3 : 0);
    }
    fs::remove_all(dir, ec);
}

// EGG-03 (1.6): what one copy of the game finds is not lost when another one, open since before, finds
// something too. Starting over still empties the list.
GOC_TEST(eggs_two_copies_of_the_game_add_up) {
    const auto path = goctest::temp_fixture_dir("goc_eggs_two.ini");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    goc::game::Settings first(path), second(path);
    Discoveries a;
    a.found = 1;
    a.hoods = 7;
    a.fires = 18;
    a.keep(first);
    Discoveries b = Discoveries::read(second);   // still as at its start: nothing
    EXPECT_EQ(b.all(), 0);
    b.hoods = 8;
    b.fires = 1;
    b.keep(second);
    const Discoveries both = Discoveries::read(goc::game::Settings(path));
    EXPECT_EQ(both.found, 1u);
    EXPECT_EQ(both.hoods, std::uint64_t{15});
    EXPECT_EQ(both.fires, 18);
    // The first finds more, and the second, which has written its list too, only changes a setting.
    a = Discoveries::read(first);
    a.found |= 2;
    a.keep(first);
    second.set_int("MIXER_SFX_VOLUME", 127);
    EXPECT_EQ(Discoveries::read(goc::game::Settings(path)).found, 3u);
    EXPECT_EQ(Discoveries::read(goc::game::Settings(path)).hoods, std::uint64_t{15});
    Discoveries{}.write(second);
    EXPECT_EQ(Discoveries::read(goc::game::Settings(path)).all(), 0);
    std::filesystem::remove(path, ec);
}
