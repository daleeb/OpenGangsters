// Every setting at its lowest, every one at its highest, and mixes of all of them. Such a game starts, plays its
// weeks, and goes on from a save as it goes on by itself.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/rules/custom_rules.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "game/command_log.h"

namespace fs = std::filesystem;
using goc::core::CustomRules;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::core::RuleDef;
using goctest::CustomRig;

namespace {

constexpr const char* kNoGame = "  (skipped: no install)";

enum class Mix { Lowest, Highest };

CustomRules ends_of_all(Mix mix) {
    CustomRules r;
    for (const RuleDef& d : goc::core::rule_defs()) r.set(d.id, mix == Mix::Lowest ? d.lo : d.hi);
    if (mix == Mix::Highest) r.set(Rule::Attitude, 2);   // the last one is Normal again, for ready-made maps
    return r;
}

// Any value of every setting, the same for the same number.
CustomRules any_of_all(std::uint32_t number, const std::vector<std::string>& kinds) {
    std::uint32_t x = number * 2654435761u + 1;
    const auto roll = [&x](int n) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        return static_cast<int>(x % static_cast<std::uint32_t>(n));
    };
    CustomRules r;
    for (const RuleDef& d : goc::core::rule_defs()) {
        const int steps = (d.hi - d.lo) / d.step;
        // Half of them at an end of the slider, where a game breaks first.
        const int at = roll(2) == 0 ? (roll(2) == 0 ? 0 : steps) : roll(steps + 1);
        r.set(d.id, d.lo + at * d.step);
    }
    for (const std::string& k : kinds)
        if (roll(3) == 0) r.set_amount(k, roll(goc::core::kAmountMax / 25 + 1) * 25);
    return r;
}

std::vector<std::string> kinds_of_business(CustomRig& rig) {
    std::vector<std::string> out;
    for (std::size_t i = 0; rig.assets.econ && i < rig.assets.econ->size(); ++i) {
        const std::string& name = (*rig.assets.econ)[i].name;
        if ((*rig.assets.econ)[i].group == 0 && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
    return out;
}

// `weeks` short weeks, a save in the middle of the next one, and both go on alike.
void play(CustomRig& a, CustomRig& b, const char* what, std::uint32_t seed, const CustomRules& r, int weeks) {
    EXPECT(a.city(seed, &r));
    auto& w = a.world;
    const std::size_t gangs = static_cast<std::size_t>(r.get(Rule::Gangs));
    EXPECT_EQ(w.gangs().size(), gangs);
    EXPECT_EQ(static_cast<int>(w.grid()->width()), r.get(Rule::MapWidth));
    EXPECT_EQ(static_cast<int>(w.grid()->height()), r.get(Rule::MapHeight));
    const auto people = [&w] {
        std::size_t n = 0;
        for (const auto& e : w.entities().all()) n += e.kind == EntityKind::Person && e.alive;
        return n;
    };
    const std::size_t before = people();
    a.weeks(static_cast<unsigned>(weeks), 2000);
    std::size_t men = 0;
    long long cash = 0;
    int playing = 0;
    for (const auto& g : w.gangs()) {
        playing += g.active ? 1 : 0;
        cash += static_cast<long long>(g.cash);
    }
    for (const auto& e : w.entities().all()) men += e.kind == EntityKind::Person && e.alive && e.gang >= 0;
    std::printf("  %s: %d x %d, %zu gangs, %zu people at the start; after %d weeks %zu people, %d gangs with %zu men and $%lld\n",
                what, r.get(Rule::MapWidth), r.get(Rule::MapHeight), gangs, before, weeks, people(), playing, men, cash);
    EXPECT(men > 0);
    if (w.outcome() != goc::core::Outcome::None) { std::printf("  %s: the game is over\n", what); return; }

    const fs::path file = goctest::temp_fixture("cg16_extremes");
    w.debug_run_ticks(500);
    EXPECT(goc::core::save_world_state(w, a.session->scene_name, file.string()));
    const auto back = b.session->start_save(file.string(), 1, 1, "");
    EXPECT(back.started);
    if (back.started) {
        std::string parts = goctest::differing_parts(w, b.world);
        if (!parts.empty()) std::printf("  %s: loaded, different in:%s\n", what, parts.c_str());
        EXPECT(parts.empty());
        // A single-player load starts the current week's crime
        // graph counters at zero (0x6CB1A8). Verify that independently, then
        // give the reference the same starting counters before comparing
        // the next week's entire save, including all of v22 and its graph.
        if (!w.multiplayer()) {
            for (int g = 0; g < static_cast<int>(gangs); ++g) {
                EXPECT_EQ(b.world.justice().gang_crimes_week(g), 0);
                const int count = w.justice().gang_crimes_week(g);
                if (count != 0) {
                    std::printf("  %s: gang %d had %d filings before the save\n", what, g, count);
                    w.justice().set_gang_crimes_week(g, 0);
                }
            }
        }
        a.weeks(1, 2000);
        b.weeks(1, 2000);
        parts = goctest::differing_parts(w, b.world);
        if (!parts.empty()) std::printf("  %s: a week later different in:%s\n", what, parts.c_str());
        EXPECT(parts.empty());
        EXPECT_EQ(goc::game::replay_state_hash(w), goc::game::replay_state_hash(b.world));
    } else {
        std::printf("  %s: %s\n", what, back.load_fail_detail.c_str());
    }
    std::error_code ec;
    fs::remove(file, ec);
}

}  // namespace

GOC_TEST(cg16_extremes_all_lowest) {
    CustomRig a("low_a"), b("low_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    play(a, b, "lowest", 11, ends_of_all(Mix::Lowest), 3);
    // Not one shop, on top of it.
    CustomRules r = ends_of_all(Mix::Lowest);
    for (const std::string& k : kinds_of_business(a)) r.set_amount(k, 0);
    play(a, b, "lowest, no shops", 12, r, 3);
}

GOC_TEST(cg16_extremes_all_highest) {
    CustomRig a("high_a"), b("high_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    CustomRules r = ends_of_all(Mix::Highest);
    for (const std::string& k : kinds_of_business(a)) r.set_amount(k, goc::core::kAmountMax);
    play(a, b, "highest", 13, r, 2);
}

GOC_TEST(cg16_extremes_wild_mixes) {
    CustomRig a("mix_a"), b("mix_b");
    if (!a.ok || !b.ok) { std::puts(kNoGame); return; }
    const std::vector<std::string> kinds = kinds_of_business(a);
    for (std::uint32_t n = 1; n <= 6; ++n)
        play(a, b, ("mix " + std::to_string(n)).c_str(), 100 + n, any_of_all(n, kinds), 2);
}
