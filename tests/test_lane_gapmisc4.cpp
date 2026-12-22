// Lane gapmisc round 4: (" round 4").
//  - 0x4F7750 files a runner-less / HQ-hosted racket with the gang's command object as the suspect.
//  - 0x4F5AE0's state-4 arm (L205 -> 0x4F6ED0) dispatches the raid for EVERY Solved F.B.I. row on
//    its cell, whatever the kind and whatever the cell holds; it never asks for a premises.
//  - The recode's fold "a Solved / InCourt crime's suspects are wanted" is retired: retail flags the
//    suspects at 0x723FC0 case 4 and the cell's tag 26..31 occupants at the raid (0x4F6ED0).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A free business master (no premises, no master link) 8..24 cells from a precinct stack (the
// squad's muster rule, test_lane_n1 / t3), so a raid on it can dispatch.
Cell* free_site(goc::core::World& w) {
    std::vector<std::pair<int, int>> stacks;
    std::vector<int> counts;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag < 17 || e.raw_tag > 20) continue;
        const std::pair<int, int> key{e.fine_col, e.fine_row};
        const auto it = std::find(stacks.begin(), stacks.end(), key);
        if (it == stacks.end()) { stacks.push_back(key); counts.push_back(1); }
        else ++counts[static_cast<std::size_t>(it - stacks.begin())];
    }
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.closed_weeks != 0) continue;
        for (std::size_t i = 0; i < stacks.size(); ++i) {
            if (counts[i] < 4) continue;
            const int d = std::max(std::abs(stacks[i].first - static_cast<int>(c.fine_col)),
                                   std::abs(stacks[i].second - static_cast<int>(c.fine_row)));
            if (d >= 8 && d <= 24) return &c;
        }
    }
    return nullptr;
}

goc::core::CrimeEvent solved_fbi_row(goc::core::World& w, int kind, int gang, const Cell& at) {
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = static_cast<std::uint8_t>(kind);
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = gang;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(at.fine_col);
    c.row = static_cast<std::uint16_t>(at.fine_row);
    return c;
}

}  // namespace

// 0x4F7750: a premises with no stationed runner is the gang command's; the row names him.
GOC_TEST(gapmisc4_a_runnerless_racket_files_with_the_gang_command_as_suspect) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    const std::uint32_t cmd1 = w->designated_boss_index1(static_cast<std::size_t>(hg));
    EXPECT(cmd1 != 0);
    Cell* host = free_site(*w);
    EXPECT(host != nullptr);
    if (!host || cmd1 == 0) return;
    EXPECT(w->install_premises(host->fine_col, host->fine_row, 12, hg, 500));
    host->premises->status = 0;
    host->runner_entity = 0;
    host->order_flags = static_cast<std::uint16_t>(host->order_flags | 0x100);
    const std::size_t before = w->justice().crimes().size();
    w->debug_report_premises_to_fbi(*host);
    EXPECT_EQ(w->justice().crimes().size(), before + 1);
    if (w->justice().crimes().size() != before + 1) return;
    const goc::core::CrimeEvent& c = w->justice().crimes().back();
    EXPECT_EQ(static_cast<int>(c.order_type), 57);
    EXPECT_EQ(c.gang, hg);
    EXPECT_EQ(c.suspects.size(), static_cast<std::size_t>(1));
    if (c.suspects.size() == 1) EXPECT_EQ(c.suspects[0], cmd1);
}

// 0x4F5AE0 L205 -> 0x4F6ED0: a Solved street row (kind 5) on a cell with no premises raids it.
GOC_TEST(gapmisc4_every_solved_fbi_row_raids_its_cell_premises_or_not) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    w->justice().crimes_mutable().push_back(solved_fbi_row(*w, 5, hg, *site));
    EXPECT_EQ(w->raid_squads().squads().size(), static_cast<std::size_t>(0));
    w->debug_run_police_raids();
    std::printf("  squads after the pass: %zu\n", w->raid_squads().squads().size());
    EXPECT_EQ(w->raid_squads().squads().size(), static_cast<std::size_t>(1));
    // A second pass finds the squad bound for the site and stacks nothing (the dedupe).
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), static_cast<std::size_t>(1));
}

// A row that is not Solved is not raided (the arm is `(+0x28 & 0x1F) == 4`).
GOC_TEST(gapmisc4_an_unsolved_fbi_row_is_not_raided) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    goc::core::CrimeEvent c = solved_fbi_row(*w, 5, human_gang(*w), *site);
    c.state = goc::core::CrimeState::Investigating;
    w->justice().crimes_mutable().push_back(c);
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), static_cast<std::size_t>(0));
}

// The retired fold: the F.B.I.'s weekly no longer turns a Solved crime's suspects wanted.
GOC_TEST(gapmisc4_the_fbi_weekly_does_not_flag_a_solved_crimes_suspects) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    std::size_t man = SIZE_MAX;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == hg &&
            all[i].raw_tag >= 28 && all[i].raw_tag <= 29 && !all[i].arrested)
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* site = free_site(*w);
    if (!site) return;
    goc::core::CrimeEvent c = solved_fbi_row(*w, 5, hg, *site);
    c.suspects.push_back(static_cast<std::uint32_t>(man) + 1);
    all[man].wanted = false;
    std::vector<goc::core::GangDef>& gangs =
        const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    w->justice().crimes_mutable().push_back(c);
    goc::core::DefaultRng rng(11);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT(!all[man].wanted);
}
