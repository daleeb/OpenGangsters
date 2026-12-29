// The bug review of 1.6 (2026-12-28), the findings about a running game: what a load and a restart keep, whose name
// a score goes under, and who wins a match. The others are beside the tests of their pages.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <tuple>
#include <vector>

#include "game/sound_events.h"
#include "core/map/territory_planes.h"
#include "core/sim/gang.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "game/hof.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::CustomRules;
using goc::core::Outcome;
using goc::core::Rule;
using goctest::CustomRig;

constexpr const char* kSkip = "  (skipped: no install)";

using Leader = goc::core::CityGenParams::LeaderIdentity;

Leader leader(const char* first, const char* nick, const char* last, bool female, int ethnic, std::uint32_t face) {
    Leader id;
    id.first = first;
    id.nick = nick;
    id.last = last;
    id.female = female;
    id.ethnic = ethnic;
    id.face = face;
    return id;
}

// What Game Options and the New Game page hold.
void menu(CustomRig& r, int type, int money, int hoods, int shops, int wealth) {
    for (const auto& [key, v] : {std::pair{"DEFAULT_GAMETYPE", type}, {"DEFAULT_MONEY", money}, {"DEFAULT_HOODS", hoods},
                                 {"DEFAULT_TERRITORY", shops}, {"DEFAULT_SGWEALTH", wealth}})
        r.settings->set_int(key, v);
}

auto rules_of(const goc::core::World& w) {
    const auto& v = w.victory();
    return std::tuple{v.type, v.target_blocks, v.target_assets, v.target_weeks, v.economy_strength, v.starting_cash,
                      v.starting_hoods, v.starting_blocks, w.opponents_ai(), w.economy_strength(), w.fix_original_bugs()};
}

// `n` more blocks of turf for gang g, the way an extortion claims one.
void claim_blocks(goc::core::World& w, int g, int n) {
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    const int all = static_cast<int>(grid.claimed_blocks(g)) + n;
    for (std::uint32_t by = 0; by < grid.height(); ++by)
        for (std::uint32_t bx = 0; bx < grid.width(); ++bx) {
            if (grid.claimed_blocks(g) >= all) return;
            if (auto* c = grid.block_claims_mutable(bx, by)) (*c)[static_cast<std::size_t>(g)] = 1;
        }
}

// City 11 with three people and a computer gang, and one short week.
struct Match {
    CustomRig rig;
    explicit Match(const char* tag) : rig(tag) {
        if (!rig.ok) return;
        EXPECT(rig.city(11));
        EXPECT(rig.world.set_human_gangs(0b0111) && rig.world.multiplayer());
        for (int g = 0; g < 4; ++g) rig.world.debug_set_gang_cash(static_cast<std::size_t>(g), 20000);
    }
    void goal(int type, int blocks, std::int64_t money, int week = 0) {
        goc::core::VictoryInfo v = rig.world.victory();
        v.type = type;
        v.target_blocks = blocks;
        v.target_assets = money;
        v.target_weeks = week;
        rig.world.set_victory(v);
    }
    void week() { rig.weeks(1, 24); }
    Outcome of(int g) const { return rig.world.outcome_for(g); }
};

}  // namespace

// SAVE-04: 0x657D90 L4218 puts a loaded game's 40 bytes of settings in the place of the menu's, and 0x7047D0 /
// 0x7045F0 start again from those.
GOC_TEST(review_a_restart_keeps_the_games_own_settings) {
    CustomRig r("review_restart");
    if (!r.ok) { std::puts(kSkip); return; }
    auto& s = *r.session;
    const std::string file = goctest::temp_fixture("review_restart");
    const CustomRules stock;
    for (const int kind : {0, 1, 2}) {   // a short game, a full one, and New Custom Game with nothing changed
        menu(r, kind == 0 ? 2 : 0, 9000, 9, 4, 300000);
        r.settings->set_int("SP_FIX_ORIGINAL_BUGS", kind == 1 ? 1 : 0);
        s.set_leader_blob(leader("Ada", "Flint", "Stone", true, 3, 0x8123));
        auto custom = kind == 2 ? std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{stock, {}}) : nullptr;
        EXPECT(s.start_pick("new:11", 2, 2, "A. Stone", custom).started);
        const auto mine = rules_of(r.world);
        const std::string gang = r.world.gangs()[0].name;
        EXPECT_EQ(r.world.victory().type, kind == 0 ? 2 : 0);
        EXPECT(goc::core::save_world_state(r.world, s.scene_name, file));
        // Another day: the menu holds the opposite of everything.
        menu(r, kind == 0 ? 0 : 2, 4000, 6, 1, 100000);
        r.settings->set_int("SP_FIX_ORIGINAL_BUGS", kind == 1 ? 0 : 1);
        s.set_leader_blob(leader("Bob", "Pike", "Marsh", false, 1, 0x8001));
        const auto back = s.start_save(file, 0, 0, "B. Marsh");
        EXPECT(back.started && rules_of(r.world) == mine);
        EXPECT(s.start_pick(back.restart_pick, 0, 0, "B. Marsh", s.custom_game(), true).started);
        EXPECT(rules_of(r.world) == mine);
        EXPECT(r.world.gangs()[0].name == gang);
        EXPECT(s.start_pick("new:12", 0, 0, "B. Marsh", s.custom_game(), true).started);   // Start a New City
        EXPECT(rules_of(r.world) == mine);
        // A start from the menu takes the menu's again.
        s.set_leader_blob(leader("Bob", "Pike", "Marsh", false, 1, 0x8001));
        EXPECT(s.start_pick("new:11", 0, 0, "B. Marsh").started);
        EXPECT(rules_of(r.world) != mine && r.world.victory().type == (kind == 0 ? 0 : 2));
        EXPECT(r.world.gangs()[0].name != gang);
    }
    fs::remove(file);
}

// SAVE-03: 0x5C3C80 runs after every load. The planes were those of the scene's first day.
GOC_TEST(review_a_reload_draws_the_saved_territory) {
    CustomRig r("review_planes");
    if (!r.ok) { std::puts(kSkip); return; }
    auto& s = *r.session;
    const std::string file = goctest::temp_fixture("review_planes");
    for (const bool generated : {false, true}) {
        EXPECT(generated ? s.start_pick("new:11", 1, 1, "L. Test").started : s.load_scene("Scene1"));
        const auto first_day = r.world.grid()->territory_planes_mutable();
        const int me = goc::game::human_gang_idx(r.world);
        // The gang loses the first block it shows a border around.
        auto& city = const_cast<goc::core::CityGrid&>(*r.world.grid());
        const auto& mine = first_day[static_cast<std::size_t>(me)];
        for (std::size_t i = 0; i < mine.size(); ++i)
            if (mine[i] != 0) {
                const auto bx = static_cast<std::uint32_t>(i % city.width()), by = static_cast<std::uint32_t>(i / city.width());
                (*city.block_claims_mutable(bx, by))[static_cast<std::size_t>(me)] = 0;
                break;
            }
        EXPECT(goc::core::save_world_state(r.world, s.scene_name, file));
        goc::core::SaveView view;
        EXPECT(s.reload_from_save(file, view));
        const auto shown = r.world.grid()->territory_planes_mutable();
        goc::core::rebuild_territory_planes(*r.world.grid(), me);
        const auto& right = r.world.grid()->territory_planes_mutable();
        int differ = 0, changed = 0;
        for (std::size_t g = 0; g < 4; ++g) {
            EXPECT_EQ(shown[g].size(), right[g].size());
            for (std::size_t i = 0; i < right[g].size() && i < shown[g].size(); ++i) {
                differ += shown[g][i] != right[g][i];
                changed += i < first_day[g].size() && first_day[g][i] != right[g][i];
            }
        }
        std::printf("  %s: %d border marks changed since the first day, %d wrong\n", s.scene_name.c_str(), changed, differ);
        EXPECT_EQ(differ, 0);
        EXPECT(changed > 0);
    }
    fs::remove(file);
}

// HOF-01: 0x667DA0 copies the names, sex, group and face of the gang's command, not the menu's.
GOC_TEST(review_a_score_goes_to_the_games_own_leader) {
    CustomRig r("review_hof");
    if (!r.ok) { std::puts(kSkip); return; }
    auto& s = *r.session;
    const std::string file = goctest::temp_fixture("review_hof");
    s.set_leader_blob(leader("Ada", "Flint", "Stone", true, 3, 0x9A43));
    EXPECT(s.start_pick("new:11", 1, 1, "A. Stone").started);
    r.world.set_career_stamp(77);
    goc::game::HofRecord first;
    goc::game::hof_fill_leader(first, r.world, 0, s.start_leader(0));
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, file));
    s.set_leader_blob(leader("Bob", "Pike", "Marsh", false, 1, 0x8001));   // the menu names another
    EXPECT(s.start_save(file, 1, 1, "B. Marsh").started);
    EXPECT(s.start_leader(0).last == "Stone" && s.start_leader(0).female);
    goc::game::HofRecord row;
    goc::game::hof_fill_leader(row, r.world, 0, s.start_leader(0));
    for (const auto* n : {&first, &row}) {
        EXPECT(n->first == "Ada" && n->nick == "Flint" && n->last == "Stone");
        EXPECT_EQ(static_cast<int>(n->gender), 0x81);
        EXPECT_EQ(static_cast<int>(n->ethnic), 3);
        EXPECT_EQ(n->face_bits, 0x9A43u);
        EXPECT(!n->is_default && n->occupation == 30);
    }
    // One row for the career, however often it scores.
    std::vector<goc::game::HofRecord> hall(goc::game::kHofRecords);
    for (auto& d : hall) d.is_default = true;
    first.career = row.career = 77;
    first.score = 10;
    row.score = 20;
    EXPECT_EQ(goc::game::hof_insert(hall, first), 0);
    EXPECT_EQ(goc::game::hof_insert(hall, row), 0);
    EXPECT(hall[0].last == "Stone" && hall[0].score == 20 && hall[1].is_default);
    // Without a command (no such gang) the session's leader.
    goc::game::HofRecord none;
    goc::game::hof_fill_leader(none, goc::core::World{}, 0, s.start_leader(0));
    EXPECT(none.first == "Ada" && none.last == "Stone");
    fs::remove(file);
}

// MP-02: only what the others really won is a win for them.
GOC_TEST(review_a_win_of_one_player_is_a_defeat_of_the_others) {
    Match m("review_match_wins");
    if (!m.rig.ok) { std::puts(kSkip); return; }
    // Seat 0 has been straight for three weeks.
    m.goal(0, 0, 0);
    m.rig.world.politics().straight[0] = true;
    m.rig.world.debug_set_straight_weeks(3, 0);
    m.week();
    std::printf("  straight: %d %d %d\n", static_cast<int>(m.of(0)), static_cast<int>(m.of(1)), static_cast<int>(m.of(2)));
    EXPECT(m.of(0) == Outcome::WinStraight && m.of(1) == Outcome::LoseStraight && m.of(2) == Outcome::LoseStraight);
    EXPECT(goc::core::outcome_is_lose(Outcome::LoseStraight) && !goc::core::outcome_is_win(Outcome::LoseStraight));
    EXPECT_EQ(goc::game::hof_outcome_bonus(static_cast<int>(Outcome::LoseStraight), 0), -5);
    // Every seat as mayor, once with a seat the original's own scan would not find him from (0x666F40).
    for (int mayor = 0; mayor < 3; ++mayor) {
        Match e("review_match_mayor");
        e.goal(0, 0, 0);
        e.rig.world.politics().elect_gang(mayor);
        e.week();
        for (int g = 0; g < 3; ++g) EXPECT(e.of(g) == (g == mayor ? Outcome::WinMayor : Outcome::LoseElection));
    }
    Match last("review_match_mayor4");
    EXPECT(last.rig.world.set_human_gangs(0b1111));
    last.goal(0, 0, 0);
    last.rig.world.politics().elect_gang(0);
    last.week();
    EXPECT(last.of(0) == Outcome::WinMayor && last.of(3) == Outcome::LoseElection);
}

// MP-03: a player who is out is nobody's rival, whatever his gang still owns.
GOC_TEST(review_a_beaten_player_does_not_win_the_goal) {
    enum class Rich { quitter, computer };
    for (const Rich who : {Rich::quitter, Rich::computer})
        for (const int type : {1, 2, 3}) {
            Match m("review_match_goal");
            if (!m.rig.ok) { std::puts(kSkip); return; }
            auto& w = m.rig.world;
            const int rich = who == Rich::quitter ? 1 : 3;
            w.debug_set_gang_cash(static_cast<std::size_t>(rich), 200000);
            w.debug_set_gang_cash(2, 40000);   // the better one of the two who still play
            claim_blocks(w, rich, 120);        // his alone reach the number
            EXPECT(w.concede(1) && w.seat_out(1));
            m.goal(type, 100, 100000, static_cast<int>(w.week()) + 1);
            m.week();
            std::printf("  goal %d, %s: %d %d %d (blocks %lld)\n", type, rich == 1 ? "quitter" : "computer",
                        static_cast<int>(m.of(0)), static_cast<int>(m.of(1)), static_cast<int>(m.of(2)),
                        static_cast<long long>(w.grid()->claimed_blocks(rich)));
            EXPECT(m.of(1) == Outcome::LoseGaveUp);
            const Outcome lost = type == 1 ? Outcome::LoseTerritory : type == 2 ? Outcome::LoseMoney : Outcome::LosePower;
            if (rich == 3) {
                EXPECT(m.of(0) == lost && m.of(2) == lost);
            } else {
                // By power the week decides: the strongest of those who play. The other goals are still open.
                EXPECT(m.of(2) == (type == 3 ? Outcome::WinPower : Outcome::None));
                EXPECT(m.of(0) == (type == 3 ? lost : Outcome::None));
            }
        }
}

// B134: 0x6A5E40 asks the leader's own record for his voice. The menu may name somebody else by now.
GOC_TEST(b134_the_leader_speaks_with_his_own_voice) {
    CustomRig r("b134");
    if (!r.ok) { std::puts(kSkip); return; }
    auto& s = *r.session;
    const std::string file = goctest::temp_fixture("b134");
    const auto voice = [&r] {   // 1 a woman's, 0 a man's
        const auto boss = r.world.designated_boss_index1(0);
        const auto& all = r.world.entities().all();
        return boss == 0 || boss > all.size() ? -1 : goc::game::person_female(all[boss - 1]) ? 1 : 0;
    };
    for (const bool woman : {true, false}) {
        menu(r, 0, 9000, 9, 4, 300000);
        s.set_leader_blob(leader("Ada", "Flint", "Stone", woman, 3, 0x8123));
        EXPECT(s.start_pick("new:11", 1, 1, "A. Stone").started);
        EXPECT_EQ(voice(), woman ? 1 : 0);
        EXPECT(goc::core::save_world_state(r.world, s.scene_name, file));
        s.set_leader_blob(leader("Bob", "Pike", "Marsh", !woman, 1, 0x8001));   // other details in the menu
        const auto back = s.start_save(file, 0, 0, "B. Marsh");
        EXPECT(back.started);
        EXPECT_EQ(voice(), woman ? 1 : 0);
        EXPECT(s.start_pick(back.restart_pick, 0, 0, "B. Marsh", s.custom_game(), true).started);
        EXPECT_EQ(voice(), woman ? 1 : 0);
    }
    fs::remove(file);
}
