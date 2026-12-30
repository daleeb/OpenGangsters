// ..24: a custom game with more gangs than the original's four, up to eight: the city they start in, weeks of
// play, saves, orders, and the book's pages, which have four gang tabs.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/rules/custom_rules.h"
#include "core/sim/election.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "game/command_log.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/gang_tabs.h"
#include "game/ui/book_layout.h"
#include "game/ui/retail_text_break.h"
#include "present/camera/camera.h"
#include "present/views/gang_art.h"
#include "present/views/gang_text.h"
#include "present/views/poi_icons.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace poi = goc::present::poi;
namespace fs = std::filesystem;
using goc::core::CustomGame;
using goc::core::CustomRules;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::game::replay_state_hash;
using goctest::CustomRig;
using goctest::rules_with;

namespace {

constexpr std::uint32_t kSeed = 20260712;
constexpr const char* kNoGame = "  (skipped: no install)";

std::string env(const char* name) {
    char text[512] = {};
    std::size_t len = 0;
    return getenv_s(&len, text, sizeof text, name) == 0 && len != 0 ? std::string(text) : std::string();
}

std::vector<int> living_men(const goc::core::World& w) {
    std::vector<int> n(w.gangs().size(), 0);
    for (const auto& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.alive && e.gang >= 0 && static_cast<std::size_t>(e.gang) < n.size())
            ++n[static_cast<std::size_t>(e.gang)];
    return n;
}

bool same_state(const goc::core::World& a, const goc::core::World& b) {
    const std::string parts = goctest::differing_parts(a, b);
    if (!parts.empty()) std::printf("  different in:%s\n", parts.c_str());
    return parts.empty() && replay_state_hash(a) == replay_state_hash(b);
}

// A book over a new city with `gangs` gangs.
bool many_gangs(rev3::BookRig& r, int gangs) {
    if (!r.assets_ok) return false;
    const auto game = std::make_shared<const CustomGame>(CustomGame{rules_with({{Rule::Gangs, gangs}}), {}});
    if (!r.session->generate_scene(kSeed, 1, 1, "", nullptr, game)) return false;
    r.st.open = true;
    book::rebuild_roster(r.st, r.world);
    return true;
}

}  // namespace

GOC_TEST(parity17_duels_spread_gangs_and_keep_the_seed_repeatable) {
    CustomRig rig("gangs_duel");
    if (!rig.ok) { goctest::skip(kNoGame); return; }
    for (const auto seed : {kSeed, 1u, 7u, 19u, 99u, 301u}) {
        const int width = seed == 19 ? 51 : 40;
        const int height = seed == 301 ? 51 : 32;
        CustomRules rules = rules_with({{Rule::Gangs, 2}, {Rule::MapWidth, width}, {Rule::MapHeight, height}});
        const auto positions = [&]() {
            std::array<int, 4> p{};
            const bool made = rig.city(seed, &rules);
            EXPECT(made && rig.world.gangs().size() == 2);
            if (made && rig.world.gangs().size() == 2) {
                for (std::size_t i = 0; i < 2; ++i) {
                    const auto& gang = rig.world.gangs()[i];
                    EXPECT(gang.hq_col >= 0 && gang.hq_row >= 0);
                    p[2 * i] = gang.hq_col / 5;
                    p[2 * i + 1] = gang.hq_row / 5;
                }
            }
            return p;
        };
        const auto dist = [](const std::array<int, 4>& p) { return std::hypot(p[0] - p[2], p[1] - p[3]); };
        const auto automatic = positions();
        EXPECT(automatic == positions());
        rules.set(Rule::HqSpacing, 0);
        const auto classic = positions();
        std::printf("  seed %u (%dx%d): classic %.1f, auto %.1f blocks apart\n",
                    seed, width, height, dist(classic), dist(automatic));
        EXPECT(dist(automatic) >= std::hypot(width, height) * 0.44);
        EXPECT_EQ(automatic[0], classic[0]);
        EXPECT_EQ(automatic[1], classic[1]);
    }
}

GOC_TEST(cg16_gangs_each_has_its_place_in_the_city) {
    CustomRig rig("gangs_start");
    if (!rig.ok) { std::puts(kNoGame); return; }
    struct Case { int gangs, w, h; };
    for (const Case c : {Case{2, 40, 32}, {5, 40, 32}, {6, 40, 32}, {7, 40, 51}, {8, 40, 32}, {8, 51, 51}}) {
        for (const std::uint32_t seed : {kSeed, 7u, 99u}) {
            const CustomRules r = rules_with({{Rule::Gangs, c.gangs}, {Rule::MapWidth, c.w}, {Rule::MapHeight, c.h}});
            EXPECT(rig.city(seed, &r));
            const auto& w = rig.world;
            EXPECT_EQ(w.gangs().size(), static_cast<std::size_t>(c.gangs));
            EXPECT_EQ(w.gang_slots().n, std::max(goc::kGangs, c.gangs));
            std::set<int> colours;
            std::set<std::string> names;
            const std::vector<int> men = living_men(w);
            double nearest = 1e9;
            for (std::size_t g = 0; g < w.gangs().size(); ++g) {
                const auto& a = w.gangs()[g];
                EXPECT(a.active);
                EXPECT_EQ(a.human, g == 0);
                EXPECT(a.hq_col >= 0 && a.hq_col < c.w * 5 && a.hq_row >= 0 && a.hq_row < c.h * 5);
                EXPECT(!a.name.empty());
                colours.insert(a.colour_index);
                names.insert(a.name);
                EXPECT_EQ(men[g], men[0]);
                EXPECT(w.designated_boss_index1(g) != 0);
                for (std::size_t o = 0; o < g; ++o)
                    nearest = std::min(nearest, std::hypot(a.hq_col - w.gangs()[o].hq_col, a.hq_row - w.gangs()[o].hq_row));
            }
            EXPECT_EQ(colours.size(), w.gangs().size());
            EXPECT_EQ(*colours.rbegin(), c.gangs - 1);
            EXPECT_EQ(names.size(), w.gangs().size());
            EXPECT(nearest >= 10.0);   // two blocks: nobody starts next door to another gang
            std::printf("  %d gangs, %d x %d, city %u: %d men each, the nearest two offices %.0f squares apart\n", c.gangs,
                        c.w, c.h, seed, men[0], nearest);
        }
    }
}

// What the city thinks of a gang decides whether its men are paid and whom it can win: the last four start as the others do.
GOC_TEST(cg16_gangs_the_city_feels_alike_about_all) {
    CustomRig rig("gangs_feel");
    if (!rig.ok) { std::puts(kNoGame); return; }
    const CustomRules r = rules_with({{Rule::Gangs, 8}});
    EXPECT(rig.city(kSeed, &r));
    const auto& w = rig.world;
    // Per gang: the shopkeepers' and the free men's dislike and fear, and the shops that would pay a man of middling skill.
    std::array<std::array<long long, 5>, 8> sum{};
    long long shops = 0, men = 0;
    for (const auto& c : w.grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.occupied || c.runner_gang >= 0) continue;
        ++shops;
        for (std::size_t g = 0; g < 8; ++g) {
            sum[g][0] += c.occ_hostility[g];
            sum[g][1] += c.occ_fear[g];
            sum[g][4] += (static_cast<int>(c.occ_hostility[g]) - c.occ_fear[g] + 256) / 2 < 50 + 108;
        }
    }
    for (const auto& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || (e.raw_tag != 26 && e.raw_tag != 27 && e.raw_tag != 29)) continue;
        ++men;
        for (std::size_t g = 0; g < 8; ++g) {
            sum[g][2] += e.attitude_hostility[g];
            sum[g][3] += e.attitude_fear[g];
        }
    }
    EXPECT(shops > 100 && men > 10);
    if (shops == 0 || men == 0) return;
    std::array<long long, 5> first{}, last{};
    for (std::size_t g = 0; g < 8; ++g) {
        std::printf("  gang %zu: %lld shops dislike %lld fear %lld, %lld would pay; %lld free men dislike %lld fear %lld\n", g, shops,
                    sum[g][0] / shops, sum[g][1] / shops, sum[g][4], men, sum[g][2] / men, sum[g][3] / men);
        for (std::size_t k = 0; k < 5; ++k) (g < 4 ? first : last)[k] += sum[g][k];
    }
    for (std::size_t k = 0; k < 5; ++k) {   // within a fifth of each other
        EXPECT(last[k] * 5 > first[k] * 4);
        EXPECT(last[k] * 4 < first[k] * 5);
    }
}

// Everybody gets his turn in the street: with orders in hand, men of every computer gang leave the office.
GOC_TEST(cg16_gangs_men_of_all_gangs_go_out) {
    CustomRig rig("gangs_out");
    if (!rig.ok) { std::puts(kNoGame); return; }
    const CustomRules r = rules_with({{Rule::Gangs, 8}, {Rule::Attitude, 2}});
    EXPECT(rig.city(kSeed, &r));
    auto& w = rig.world;
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    const auto start = w.entities().all();
    std::array<int, 8> out{};
    while (w.week_progress_ticks() < 6000 && w.week() < 2) {
        for (int k = 0; k < 100; ++k) w.advance(0.03);
        for (std::size_t i = 0; i < start.size(); ++i) {
            const auto& e = w.entities().all()[i];
            if (e.kind != EntityKind::Person || e.gang < 1 || e.gang >= 8) continue;
            const int d = std::max(std::abs(e.fine_col - start[i].fine_col), std::abs(e.fine_row - start[i].fine_row));
            out[static_cast<std::size_t>(e.gang)] = std::max(out[static_cast<std::size_t>(e.gang)], d);
        }
    }
    for (std::size_t g = 1; g < 8; ++g) {
        std::printf("  gang %zu: a man %d squares from the start\n", g, out[g]);
        EXPECT(out[g] > 5);
    }
}

GOC_TEST(cg16_gangs_eight_play_for_weeks) {
    CustomRig rig("gangs_weeks");
    if (!rig.ok) { std::puts(kNoGame); return; }
    CustomRules r = rules_with({{Rule::Gangs, 8}, {Rule::Attitude, 2}});
    // CG16_BLOCKS=<number>: in a city that is so many blocks wide and high.
    if (const std::string n = env("CG16_BLOCKS"); !n.empty()) {
        r.set(Rule::MapWidth, std::clamp(std::atoi(n.c_str()), 40, 51));
        r.set(Rule::MapHeight, std::clamp(std::atoi(n.c_str()), 32, 51));
    }
    EXPECT(rig.city(kSeed, &r));
    auto& w = rig.world;
    // Nobody gives the player's gang orders, so a longer game would soon be lost: the computer plays that one too.
    if (!env("CG16_WEEKS").empty()) const_cast<std::vector<goc::core::GangDef>&>(w.gangs())[0].human = false;
    std::vector<long long> cash;
    for (const auto& g : w.gangs()) cash.push_back(g.cash);
    // CG16_WEEKS=<number>: a longer game, to see how the gangs fare.
    int weeks = 4;
    if (std::string n = env("CG16_WEEKS"); !n.empty()) weeks = std::clamp(std::atoi(n.c_str()), 1, 200);
    for (int k = 0; k < weeks && w.outcome() == goc::core::Outcome::None; ++k) {
        rig.weeks(1, static_cast<int>(w.ticks_per_week()));
        if (weeks == 4 || w.history().empty()) continue;
        const std::vector<int> now = living_men(w);
        std::printf("  week %u, men/blocks/power:", w.week());
        for (std::size_t g = 0; g < 8; ++g)
            std::printf(" %d/%d/%lld%s", now[g], w.history().back().gang_territory[g],
                        static_cast<long long>(w.history().back().gang_power[g]), w.gangs()[g].active ? "" : "x");
        const auto& t = w.tick_profile();
        const double ms = 1000.0 / static_cast<double>(std::max<std::uint64_t>(1, t.ticks));
        std::printf("\n    ms a step: traffic %.2f, start %.2f, people %.2f, rest %.2f\n", t.traffic * ms, t.civilians * ms,
                    t.orders * ms, t.alerts * ms);
        std::printf("    %d policemen on the beat, %d in reserve\n", w.police_roster_counts().patrol, w.police_roster_counts().backup);
        w.reset_tick_profile();
        std::fflush(stdout);
    }
    EXPECT_EQ(w.gangs().size(), 8u);
    EXPECT(!w.history().empty());
    const auto& s = w.history().back();
    const std::vector<int> men = living_men(w);
    int first_busy = 0, last_busy = 0;   // more men or more than the block of its office
    for (std::size_t g = 0; g < 8; ++g) {
        std::string stance;
        for (std::size_t o = 0; o < 8; ++o) stance += o == g ? '-' : static_cast<char>('0' + w.gangs()[g].stance[o]);
        std::printf("  gang %zu %-22s %s: %d men, $%lld (%+lld), %d blocks, %d crimes, power %lld%%, to the others %s\n", g,
                    w.gangs()[g].name.c_str(), w.gangs()[g].active ? "plays" : "beaten", men[g],
                    static_cast<long long>(w.gangs()[g].cash), static_cast<long long>(w.gangs()[g].cash) - cash[g],
                    s.gang_territory[g], s.gang_crimes[g], s.gang_power[g], stance.c_str());
        if (!w.gangs()[g].active) continue;
        EXPECT(men[g] > 0);
        if (g != 0) (g < 4 ? first_busy : last_busy) += men[g] > 7 || s.gang_territory[g] > 1;
    }
    if (weeks == 4) {   // in a longer game some of them are beaten
        EXPECT(first_busy >= 2);
        EXPECT(last_busy >= 2);   // the last four play like the first
    }
    long long power = 0;
    for (const long long p : s.gang_power) power += p;
    EXPECT_EQ(power, 100);
    // CG16_SHOTS=<folder>: the game stays there, for pictures of it (--load).
    if (const std::string dir = env("CG16_SHOTS"); !dir.empty())
        EXPECT(goc::core::save_world_state(w, rig.session->scene_name, (fs::path(dir) / "eight_weeks.gsv").string()));
}

GOC_TEST(cg16_gangs_save_and_go_on) {
    CustomRig a("gangs_save_a"), b("gangs_save_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    const fs::path file = goctest::temp_fixture("cg16_gangs_save");
    for (const int gangs : {5, 8}) {
        const CustomRules r = rules_with({{Rule::Gangs, gangs}});
        EXPECT(a.city(kSeed + 3, &r));
        a.weeks(2, 3000);
        a.world.debug_run_ticks(700);   // in the middle of the third
        EXPECT(goc::core::save_world_state(a.world, a.session->scene_name, file.string()));
        const auto back = b.session->start_save(file.string(), 1, 1, "");
        EXPECT(back.started);
        if (!back.started) { std::printf("  %d gangs: %s\n", gangs, back.load_fail_detail.c_str()); continue; }
        EXPECT_EQ(b.world.gangs().size(), static_cast<std::size_t>(gangs));
        EXPECT_EQ(b.world.gang_slots().n, gangs);
        EXPECT(same_state(a.world, b.world));
        a.world.debug_run_ticks(600);
        b.world.debug_run_ticks(600);
        EXPECT(same_state(a.world, b.world));
        a.weeks(1, 3000);
        b.weeks(1, 3000);
        EXPECT(same_state(a.world, b.world));
        // The wealth of all in one walk over the city is what each comes to alone.
        const std::vector<std::int64_t> wealth = a.world.gang_wealth_ratings();
        EXPECT_EQ(wealth.size(), a.world.gangs().size());
        for (std::size_t g = 0; g < wealth.size(); ++g) EXPECT_EQ(wealth[g], a.world.gang_wealth_rating(g));
    }
    // After it a normal game has the original's four again.
    EXPECT(b.city(kSeed));
    EXPECT_EQ(b.world.gang_slots().n, goc::kGangs);
    EXPECT_EQ(b.world.gangs().size(), 4u);
    std::error_code ec;
    fs::remove(file, ec);
}

// Many men see a lot of each other in a long week. The list of it has no bound, in a save neither.
GOC_TEST(cg16_gangs_a_save_keeps_every_sighting) {
    CustomRig a("gangs_seen_a"), b("gangs_seen_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    EXPECT(a.city(kSeed + 3, nullptr));
    const auto& all = a.world.entities().all();
    std::uint32_t mine = 0, theirs = 0;
    for (std::uint32_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive) (all[i].gang == 0 ? mine : theirs) = i + 1;
    EXPECT(mine != 0 && theirs != 0);
    for (int i = 0; i < 9000; ++i)
        a.world.orders().book_seen_rival(mine, theirs, static_cast<std::uint16_t>(i % 200), static_cast<std::uint16_t>(i / 200));
    const fs::path file = goctest::temp_fixture("cg16_gangs_seen");
    EXPECT(goc::core::save_world_state(a.world, a.session->scene_name, file.string()));
    const auto back = b.session->start_save(file.string(), 1, 1, "");
    EXPECT(back.started);
    if (back.started) {
        EXPECT(b.world.orders().seen_rival_log().size() >= 9000u);
        EXPECT(same_state(a.world, b.world));
    } else {
        std::printf("  %s\n", back.load_fail_detail.c_str());
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// The race for mayor has a place for each gang: the last of eight to stand leads the poll when the city is with it, and
// takes City Hall. Its mayor and the jurors it has bribed are in the save.
GOC_TEST(cg16_gangs_all_can_be_mayor) {
    CustomRig a("gangs_mayor_a"), b("gangs_mayor_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    const CustomRules r = rules_with({{Rule::Gangs, 8}, {Rule::Goal, goc::core::kGoalNone}});
    EXPECT(a.city(kSeed + 3, &r));
    auto& w = a.world;
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (std::uint32_t y = 0; y < grid.height(); ++y)
        for (std::uint32_t x = 0; x < grid.width(); ++x) (*grid.block_claims_mutable(x, y))[7] = 1;
    for (auto& c : grid.cells_mutable()) {
        c.occ_hostility[7] = 0;
        c.occ_fear[7] = 255;
    }
    auto& p = w.politics();
    p.principal_a_index1 = w.debug_mint_official(false);
    p.principal_b_index1 = w.debug_mint_official(false);
    p.principal_a_is_mayor = false;
    p.race_extras.fill(-1);
    for (int g = 0; g < 8; ++g) EXPECT(goc::core::election::add_participant(p, g));
    std::int32_t lead = 0;
    EXPECT_EQ(w.election_poll(&lead), goc::core::election::kSlots);
    EXPECT(lead > 0);
    EXPECT_EQ(w.election_slot_gang(goc::core::election::kSlots), 7);
    p.race_phase = 6;
    w.debug_election_resolve();
    EXPECT_EQ(p.mayor_gang, 7);
    EXPECT(p.has_mayor(7));
    std::vector<std::size_t> jurors;
    for (std::size_t i = 0; i < grid.cells().size() && jurors.size() < 3; ++i)
        if (grid.cells()[i].occupied) {
            jurors.push_back(i);
            grid.cells_mutable()[i].occ_juror_mark = static_cast<std::uint8_t>(5 + jurors.size());   // gangs 6 to 8
        }
    EXPECT_EQ(jurors.size(), 3u);
    const fs::path file = goctest::temp_fixture("cg16_gangs_mayor");
    EXPECT(goc::core::save_world_state(w, a.session->scene_name, file.string()));
    const auto back = b.session->start_save(file.string(), 1, 1, "");
    EXPECT(back.started);
    if (!back.started) std::printf("  %s\n", back.load_fail_detail.c_str());
    if (back.started) {
        EXPECT(same_state(w, b.world));
        EXPECT(b.world.politics().has_mayor(7));
        for (std::size_t k = 0; k < jurors.size(); ++k)
            EXPECT_EQ(static_cast<int>(b.world.grid()->cells()[jurors[k]].occ_juror_mark), static_cast<int>(6 + k));
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// The weekly round of the police (0x577450) takes the gangs in turn: in a region that only the seventh gang holds, the
// officers on the beat stand in the order of what they think of that gang.
GOC_TEST(cg16_gangs_police_know_all_of_them) {
    CustomRig rig("gangs_beats");
    if (!rig.ok) { std::puts(kNoGame); return; }
    const CustomRules r = rules_with({{Rule::Gangs, 8}});
    EXPECT(rig.city(kSeed + 3, &r));
    auto& w = rig.world;
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    const auto beats = [&w] {   // region -> its officers, in the order of its list
        std::map<int, std::map<int, std::uint32_t>> out;
        for (const auto& q : w.police_squads().squads(goc::core::SquadList::Patrol))
            if (q.rec_col & 0x8000) out[q.rec_row][q.rec_col & 0x7FFF] = q.head_index1;
        return out;
    };
    int region = -1;
    std::map<int, std::uint32_t> before;
    for (const auto& [k, list] : beats())
        if (list.size() > before.size()) {
            region = k;
            before = list;
        }
    std::printf("  region %d has %zu officers on the beat\n", region, before.size());
    EXPECT(before.size() >= 2);
    if (before.size() < 2) return;
    // Fix both components of demand so the sort does not depend on a
    // random extra officer from the weekly remainder after city generation.
    for (std::uint32_t y = 0; y < grid.height(); ++y)
        for (std::uint32_t x = 0; x < grid.width(); ++x) {
            grid.block_claims_mutable(x, y)->fill(0);
            grid.block_events_mutable(y * grid.width() + x)->heat = 0;
            grid.at_mutable(x * 5, y * 5)->land_value = 0;
        }
    const int rh = static_cast<int>(grid.height()) / 4, x0 = region / rh * 4, y0 = region % rh * 4;
    for (int k = 0; k < 16; ++k) {
        const int x = x0 + k % 4, y = y0 + k / 4;
        (*grid.block_claims_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)))[6] = 1;
        grid.block_events_mutable(static_cast<std::uint32_t>(y) * grid.width() + x)->heat = 255;
        grid.at_mutable(static_cast<std::uint32_t>(x * 5), static_cast<std::uint32_t>(y * 5))->land_value = 255;
    }
    // The first on the list likes the gang least.
    auto& all = w.entities_mutable().all_mutable();
    int feeling = 250;
    for (const auto& [place, man] : before) {
        all[man - 1].attitude_hostility[6] = static_cast<std::uint8_t>(feeling);
        all[man - 1].attitude_fear[6] = 0;
        feeling -= 20;
    }
    w.debug_run_police_upkeep();
    EXPECT_EQ(static_cast<int>(w.debug_last_beat_regions()[static_cast<std::size_t>(region)].flags), 1 << 6);
    const int share = w.debug_last_beat_regions()[static_cast<std::size_t>(region)].share;
    std::printf("  district allocated %d officers\n", share);
    EXPECT(share >= 2);
    std::vector<int> stayed;   // the old places of those who are still there, in the new order
    const auto lists = beats();
    if (const auto it = lists.find(region); it != lists.end())
        for (const auto& [place, man] : it->second)
            for (const auto& [old, who] : before)
                if (who == man) stayed.push_back(old);
    std::printf("  %zu of them stayed\n", stayed.size());
    EXPECT(stayed.size() >= 2);
    EXPECT(std::is_sorted(stayed.rbegin(), stayed.rend()));
}

// The weekly round gives a part of the city its policemen, and takes them away again when a second gang does
// business there. Not so with the switch on, nor with more than four gangs.
GOC_TEST(fixes_shared_district_keeps_its_policemen) {
    CustomRig rig("shared_beats");
    if (!rig.ok) { std::puts(kNoGame); return; }
    const auto left = [&](int gangs, bool fixes, int sharing) {
        const CustomRules r = rules_with({{Rule::Gangs, gangs}});
        EXPECT(gangs > goc::kGangs ? rig.city(kSeed + 3, &r) : rig.city(kSeed + 3));
        auto& w = rig.world;
        EXPECT_EQ(w.gang_slots().n, gangs);
        w.set_fix_original_bugs(fixes);
        auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
        const int rh = static_cast<int>(grid.height()) / 4, region = 3 * rh + 2;
        for (std::uint32_t y = 0; y < grid.height(); ++y)
            for (std::uint32_t x = 0; x < grid.width(); ++x) {
                grid.block_claims_mutable(x, y)->fill(0);
                // Trouble and dear land bring policemen. There are fewer of them than parts of the city.
                const bool here = static_cast<int>(x / 4) == 3 && y / 4 == 2;
                const auto much = static_cast<std::uint8_t>(here ? 255 : 0);
                grid.block_events_mutable(y * grid.width() + x)->heat = much;
                grid.at_mutable(x * 5, y * 5)->land_value = much;
                if (!here) continue;
                for (int g = 0; g < sharing; ++g) (*grid.block_claims_mutable(x, y))[static_cast<std::size_t>(g)] = 1;
            }
        w.debug_run_police_upkeep();
        const auto& note = w.debug_last_beat_regions()[static_cast<std::size_t>(region)];
        EXPECT_EQ(static_cast<int>(note.flags), (1 << sharing) - 1);
        EXPECT(note.share > 0);
        int men = 0;
        for (const auto& q : w.police_squads().squads(goc::core::SquadList::Patrol))
            men += (q.rec_col & 0x8000) != 0 && q.rec_row == region;
        std::printf("  %d gangs, fixes %d, %d of them share the district: %d of %d policemen\n", gangs, fixes, sharing,
                    men, note.share);
        return men == note.share ? 1 : men == 0 ? 0 : -1;
    };
    EXPECT_EQ(left(4, false, 1), 1);
    EXPECT_EQ(left(4, false, 2), 0);
    EXPECT_EQ(left(4, true, 2), 1);
    EXPECT_EQ(left(8, false, 3), 1);
}

// The original's people have an opinion of four gangs. The later ones find everybody neutral in a scenario.
GOC_TEST(cg16_gangs_a_scenario_has_four) {
    CustomRig rig("gangs_scenario");
    if (!rig.ok) { std::puts(kNoGame); return; }
    EXPECT(rig.session->load_scene("Scene1"));
    const auto& w = rig.world;
    EXPECT_EQ(w.gang_slots().n, goc::kGangs);
    int keepers = 0, others = 0;
    const goc::core::Cell plain;
    for (const auto& c : w.grid()->cells()) {
        keepers += c.occupied != 0;
        for (std::size_t g = goc::kGangs; g < goc::kMaxGangs; ++g)
            others += c.occ_hostility[g] != plain.occ_hostility[g] || c.occ_fear[g] != plain.occ_fear[g] || c.occ_crime[g] != 0;
    }
    EXPECT(keepers > 0);
    EXPECT_EQ(others, 0);
    EXPECT(!w.newspaper_orgs().empty());
    const goc::core::NewspaperOrg fresh;
    for (const auto& o : w.newspaper_orgs())
        for (std::size_t g = goc::kGangs; g < goc::kMaxGangs; ++g) {
            EXPECT_EQ(static_cast<int>(o.hostility[g]), static_cast<int>(fresh.hostility[g]));
            EXPECT_EQ(static_cast<int>(o.fear[g]), static_cast<int>(fresh.fear[g]));
            EXPECT_EQ(static_cast<int>(o.crime[g]), static_cast<int>(fresh.crime[g]));
        }
}

GOC_TEST(cg16_gangs_orders_name_all_of_them) {
    // A snitch's offer has a bit for each gang and one for the hoods: nine with eight gangs.
    goc::game::SnitchBuyCmd c;
    c.gang = 0;
    c.spy_entity = 12;
    c.price = 500;
    for (const int mask : {0x1F, 0x1A5}) {
        c.mask = static_cast<std::uint16_t>(mask);
        const auto bytes = goc::game::encode_command(goc::game::CmdId::SnitchBuy, c);
        goc::game::CmdId id{};
        goc::game::CmdPayload p;
        EXPECT(goc::game::decode_command(bytes, id, p));
        const auto* back = std::get_if<goc::game::SnitchBuyCmd>(&p);
        EXPECT(back != nullptr);
        if (back) EXPECT_EQ(static_cast<int>(back->mask), mask);
    }
    CustomRig rig("gangs_mutes");
    if (!rig.ok) { std::puts(kNoGame); return; }
    // The message window: four colours, the police and the F.B.I., then the other colours.
    using Feed = goc::core::TelegramFeed;
    EXPECT_EQ(Feed::mute_slot(3), 3);
    EXPECT_EQ(Feed::mute_slot(4), 6);
    EXPECT_EQ(Feed::mute_slot(7), 9);
    EXPECT(rig.city(kSeed));
    EXPECT(rig.world.toggle_gen_mute(5));
    EXPECT(!rig.world.toggle_gen_mute(6));
    const CustomRules r = rules_with({{Rule::Gangs, 8}});
    EXPECT(rig.city(kSeed, &r));
    EXPECT(rig.world.toggle_gen_mute(9));
    EXPECT(!rig.world.toggle_gen_mute(10));
}

GOC_TEST(cg16_gangs_have_colours_and_pictures) {
    std::set<std::vector<int>> texts, maps;
    for (int row = 0; row < goc::kMaxGangs; ++row) {
        const auto t = goc::present::gang_text_colour_row(row), m = goc::present::gang_map_colour_row(row);
        texts.insert({t.r, t.g, t.b});
        maps.insert({m.r, m.g, m.b});
        EXPECT_EQ(poi::row_of(poi::kIdentityRows, row), row);
    }
    EXPECT_EQ(texts.size(), 8u);
    EXPECT_EQ(maps.size(), 8u);
    for (const auto c : {goc::present::gang_text_colour_row(6), goc::present::gang_map_colour_row(6)})
        EXPECT(std::max({c.r, c.g, c.b}) < 64);
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    if (!assets.load(vfs)) { std::puts(kNoGame); return; }
    EXPECT(assets.dots_bank && assets.hq_bank && assets.winicons_bank);
    if (!assets.dots_bank || !assets.hq_bank || !assets.winicons_bank) return;
    EXPECT_EQ(assets.dots_bank->size(), static_cast<std::size_t>(poi::kDotsFrames + 4));
    EXPECT_EQ(assets.hq_bank->size(), static_cast<std::size_t>(poi::kHqFrames + 16));
    EXPECT_EQ(assets.winicons_bank->size(), static_cast<std::size_t>(poi::kWindowIcons + 8));
    // Each new picture is the red gang's with other coloured parts, and no two are alike.
    const auto check = [](const goc::assets::SpriteBank& bank, auto frame_of, const char* what) {
        const auto& red = bank[static_cast<std::size_t>(frame_of(0))];
        std::set<std::vector<int>> seen;
        for (int row = goc::kGangs; row < goc::kMaxGangs; ++row) {
            const auto& s = bank[static_cast<std::size_t>(frame_of(row))];
            EXPECT_EQ(s.w, red.w);
            EXPECT_EQ(s.h, red.h);
            int changed = 0;
            std::vector<int> px;
            for (std::size_t i = 0; i < s.pixels.size() && i < red.pixels.size(); ++i) {
                const auto &p = s.pixels[i], &q = red.pixels[i];
                EXPECT_EQ(static_cast<int>(p.a), static_cast<int>(q.a));
                changed += p.r != q.r || p.g != q.g || p.b != q.b;
                px.insert(px.end(), {p.r, p.g, p.b});
            }
            if (changed == 0) std::printf("  %s: row %d looks like the red one\n", what, row);
            EXPECT(changed > 0);
            seen.insert(px);
        }
        EXPECT_EQ(seen.size(), 4u);
    };
    check(*assets.dots_bank, [](int row) { return poi::dots_ring_row(row); }, "map dot");
    check(*assets.hq_bank, [](int row) { return poi::hq_circle_row(row); }, "office circle");
    check(*assets.hq_bank, [](int row) { return poi::hq_circle_row(row, true); }, "city map circle");
    check(*assets.hq_bank, [](int row) { return poi::gang_star_row(row); }, "star");
    check(*assets.hq_bank, [](int row) { return poi::gang_star_row(row, true); }, "city map star");
}

GOC_TEST(cg16_gangs_book_reports_open_for_all) {
    rev3::BookRig r("gangs_reports");
    if (!many_gangs(r, 8)) { std::puts(kNoGame); return; }
    const int g = r.world.gang_of_colour_row(6);
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < r.world.entities().all().size() && man == SIZE_MAX; ++i)
        if (const auto& e = r.world.entities().all()[i]; e.kind == EntityKind::Person && e.alive && e.gang == g) man = i;
    EXPECT(g >= 0 && man != SIZE_MAX);
    if (g < 0 || man == SIZE_MAX) return;
    // Only the seventh gang has been seen, and only it has a dead man: both reports can be opened.
    const auto i1 = static_cast<std::uint32_t>(man) + 1;
    EXPECT(!book::gang_report_enabled(r.bx(), nullptr, 2));
    EXPECT(!book::gang_report_enabled(r.bx(), nullptr, 3));
    r.world.orders().book_seen_rival(1, i1, 3, 4);
    EXPECT(book::gang_report_enabled(r.bx(), nullptr, 3));
    r.world.orders().log_dead(r.ent(man), i1, false);
    EXPECT(book::gang_report_enabled(r.bx(), nullptr, 2));
}

// A snitch who is asked about everybody has seven gangs and the hoods to answer for, in the original's seven rows.
GOC_TEST(cg16_gangs_a_snitch_answers_for_all) {
    rev3::BookRig r("gangs_snitch");
    if (!many_gangs(r, 8) || !r.assets.ui_font) { std::puts(kNoGame); return; }
    book::snitch_fill_tabs(r.st, r.world);
    r.st.dip_snitch = 0;
    int own = 0;
    while (own < 8 && r.world.gang_of_colour_row(own) != 0) ++own;
    EXPECT(r.st.dip_tab_spy[0] != 0);
    const auto shown = [&](int width, bool large) {
        const auto& small = *r.assets.ui_font;
        std::string all;
        int rows = 0;
        for (const std::string& line : book::snitch_lines(goc::game::ui::PageMeasure{small, large, 1.0f, large ? 1.25f : 1.0f}, r.st.dip_text, width)) {
            all += line;
            rows += !line.empty();
        }
        std::printf("  %d rows of %d: %s\n", rows, width, r.st.dip_text.c_str());
        return all == r.st.dip_text;
    };
    r.st.dip_toggle.fill(true);
    r.st.dip_toggle[book::BookState::dip_toggle_of(own)] = false;   // nobody asks about his own gang
    book::snitch_text(r.st, r.world, r.assets);
    EXPECT(shown(194, false) && shown(237, true));
    EXPECT(r.st.dip_text.find("hoods and ") != std::string::npos && r.st.dip_text.find("available hood") != std::string::npos);
    r.st.dip_toggle[book::BookState::kHoodsToggle] = false;
    book::snitch_text(r.st, r.world, r.assets);
    EXPECT(shown(194, false) && r.st.dip_text.ends_with(" hoods."));
    // Three gangs and the hoods: the original's words.
    r.st.dip_toggle.fill(false);
    for (int row = 0, asked = 0; row < 8 && asked < 3; ++row)
        if (row != own) { r.st.dip_toggle[book::BookState::dip_toggle_of(row)] = true; ++asked; }
    r.st.dip_toggle[book::BookState::kHoodsToggle] = true;
    book::snitch_text(r.st, r.world, r.assets);
    std::size_t hoods = 0;
    for (std::size_t at = 0; (at = r.st.dip_text.find("'s hoods", at)) != std::string::npos; ++at) ++hoods;
    EXPECT_EQ(hoods, 3u);
    EXPECT(shown(194, false) && shown(237, true));
}

GOC_TEST(cg16_gangs_diplomacy_bookmark) {
    rev3::BookRig r("gangs_bookmark");
    if (!r.load()) { std::puts(kNoGame); return; }
    book::DiplomacyPage page(r.bx());
    rev3::WidgetList wl;
    page.layout(goc::game::ui::page_space(640, 480), wl);
    EXPECT(!rev3::find_widget(wl, book::kGangSwitchId));

    for (int gangs : {5, 8}) {
        EXPECT(many_gangs(r, gangs));
        r.st.left_mode = decltype(r.st.left_mode)::Diplomacy;
        r.st.right_mode = decltype(r.st.right_mode)::Diplomacy;
        r.st.second_gangs = false;
        for (int width : {640, 800, 1024, 1600}) {
            goc::present::Framebuffer fb;
            fb.w = width;
            fb.h = width * 3 / 4;
            fb.px.resize(static_cast<std::size_t>(width) * fb.h);
            goc::present::Camera cam;
            goc::game::Selection sel;
            goc::game::FrameContext frame{fb, cam, 1, sel};
            const auto ps = goc::game::ui::page_space(fb.w, fb.h);
            std::set<std::array<int, 3>> colours;
            for (int side = 0; side < 2; ++side) {
                wl.clear();
                page.layout(ps, wl);
                const auto* arrow = rev3::find_widget(wl, book::kGangSwitchId);
                const auto* free = rev3::find_widget(wl, book::kDiploTabId0 + 4);
                const auto* snitch = rev3::find_widget(wl, book::kDiploSnitchTabId0);
                EXPECT(arrow && free && snitch);
                if (!arrow || !free || !snitch) return;
                const auto a = arrow->rect;
                EXPECT(a.x == free->rect.x && a.w == free->rect.w);
                EXPECT_EQ(free->rect.y + free->rect.h, a.y);
                EXPECT_EQ(a.y + a.h, snitch->rect.y);
                EXPECT(wl.at(a.x + a.w / 2, a.y - 1) == free);
                EXPECT(wl.at(a.x + a.w / 2, a.y + a.h) == snitch);
                r.screen->draw(frame);
                for (int i = 0; i < 4; ++i) {
                    const int row = 4 * side + i;
                    const auto* tab = rev3::find_widget(wl, book::kDiploTabId0 + i);
                    EXPECT((tab != nullptr) == (row < gangs));
                    if (!tab) continue;
                    const int mid = tab->rect.y + tab->rect.h / 2;
                    const auto& c = fb.px[static_cast<std::size_t>(mid) * width + ps.X(19)];
                    EXPECT(colours.insert({c.r, c.g, c.b}).second);
                    const float x = static_cast<float>(tab->rect.x + tab->rect.w / 2);
                    const float y = static_cast<float>(tab->rect.y + tab->rect.h / 2);
                    EXPECT(r.screen->click(frame, x, y));
                    EXPECT_EQ(r.st.dip_gang, r.world.gang_of_colour_row(row));
                }
                const int selected = r.st.dip_gang;
                EXPECT(r.screen->click(frame, static_cast<float>(a.x + a.w / 2), static_cast<float>(a.y + a.h / 2)));
                EXPECT_EQ(r.st.second_gangs, side == 0);
                EXPECT_EQ(r.st.dip_gang, selected);
            }
            EXPECT_EQ(static_cast<int>(colours.size()), gangs);
        }
    }

    // The same arrow pages the questions while keeping the selected informant.
    book::snitch_fill_tabs(r.st, r.world);
    r.st.dip_toggle.fill(false);
    const auto ps = goc::game::ui::page_space(800, 600);
    const auto press = [&](int id) {
        wl.clear();
        page.layout(ps, wl);
        const auto* item = rev3::find_widget(wl, id);
        if (!item || !item->on_click) return false;
        item->on_click();
        return true;
    };
    EXPECT(press(book::kDiploSnitchTabId0));
    EXPECT_EQ(r.st.dip_snitch, 0);
    int slot = 0;
    while (slot < 4 && (r.world.gang_of_colour_row(slot) == static_cast<int>(r.human()) ||
                        r.world.gang_of_colour_row(slot + 4) == static_cast<int>(r.human()))) ++slot;
    EXPECT(slot < 4);
    if (slot == 4) return;
    const auto first = book::BookState::dip_toggle_of(slot);
    const auto second = book::BookState::dip_toggle_of(slot + 4);
    EXPECT(press(book::kDiploStanceId0 + slot));
    EXPECT(r.st.dip_toggle[first] && !r.st.dip_toggle[second]);
    EXPECT(press(book::kGangSwitchId));
    EXPECT_EQ(r.st.dip_snitch, 0);
    EXPECT(press(book::kDiploStanceId0 + slot));
    EXPECT(r.st.dip_toggle[first] && r.st.dip_toggle[second]);
    EXPECT(press(book::kGangSwitchId));
    EXPECT_EQ(r.st.dip_snitch, 0);
    EXPECT(press(book::kDiploStanceId0 + slot));
    EXPECT(!r.st.dip_toggle[first] && r.st.dip_toggle[second]);
}

GOC_TEST(cg16_gangs_book_tabs_turn_to_the_others) {
    rev3::BookRig four("gangs_four"), r("gangs_eight");
    if (!four.load() || !many_gangs(r, 8)) { std::puts(kNoGame); return; }
    // The original's four gangs: no switch, the tabs are the four colours.
    EXPECT(!book::more_gangs(four.bx()));
    EXPECT(book::more_gangs(r.bx()));
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(1024, 768);
    for (rev3::BookRig* b : {&four, &r}) {
        book::clipboard_open(b->bx());
        b->st.cb.mode = 0;
        b->st.cb.cat = 3;
        b->st.cb.sub = 0;
    }
    const auto sw = [&](rev3::BookRig& b) {
        rev3::WidgetList wl;
        book::clipboard_layout(b.bx(), ps, wl);
        const auto* w = rev3::find_widget(wl, book::kGangSwitchId);
        if (w && w->on_click) w->on_click();
        return w != nullptr;
    };
    EXPECT(!sw(four));
    EXPECT_EQ(book::gang_tab_row(four.bx(), 2), 2);
    EXPECT_EQ(book::gang_tab_row(r.bx(), 2), 2);
    EXPECT(sw(r));
    EXPECT_EQ(book::gang_tab_row(r.bx(), 2), 6);
    // The known men of the seventh gang are on its list, by the tab and by the colour.
    const int g = r.world.gang_of_colour_row(6);
    EXPECT(g >= 0);
    int known = 0;
    for (std::size_t i = 0; i < r.world.entities().all().size(); ++i) {
        auto& e = r.ent(i);
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
        e.identity_known_mask |= 1u << static_cast<unsigned>(r.human());
        ++known;
    }
    const auto on_tab = book::clipboard_people(r.bx(), 13 + 2), by_colour = book::clipboard_people(r.bx(), book::kClipColourList0 + 6);
    std::printf("  %d men of %s, %zu on the list\n", known, r.world.gangs()[static_cast<std::size_t>(g)].name.c_str(), on_tab.size());
    EXPECT(known > 0);
    EXPECT(!on_tab.empty());
    EXPECT_EQ(on_tab.size(), by_colour.size());
    for (const auto& row : on_tab) {
        EXPECT(row.ent != SIZE_MAX && r.world.entities().all()[row.ent].gang == g);
        EXPECT_EQ(static_cast<int>(row.ink), static_cast<int>(goc::kGangInk[6]));
    }
    EXPECT(sw(r));   // and back
    EXPECT_EQ(book::gang_tab_row(r.bx(), 2), 2);
    for (const auto& row : book::clipboard_people(r.bx(), 13 + 2))
        EXPECT(row.ent != SIZE_MAX && r.world.entities().all()[row.ent].gang == r.world.gang_of_colour_row(2));
}
