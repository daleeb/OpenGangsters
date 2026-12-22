// Lane gapmisc round 5: -FLAGTIME (" round 5").
//  - 0x4F6ED0 draws the raid from the F.B.I. agent pool (+0xD8): empty pool = nothing at all; else a
//    lead agent (rand 0x159) and up to seven more (rand 0x15A) leave the pool into a raid detail on
//    the +0xB8 list; they go back at the pool tail when it disbands (0x580360).
//  - The cell's tag 26..31 occupants are flagged wanted at the dispatch, not at the raid's work.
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
#include "core/sim/save_state.h"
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

// 0x4F6ED0 @0x4F6EE2: an empty pool returns first: no detail, no squad, nothing flagged.
GOC_TEST(gapmisc5_an_empty_agent_pool_dispatches_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    w->justice().fbi().pool.clear();
    w->justice().crimes_mutable().push_back(solved_fbi_row(*w, 5, human_gang(*w), *site));
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{0});
    EXPECT_EQ(w->justice().fbi().details.size(), std::size_t{0});
}

// The dispatch drafts the lead and seven more (a pool of 100 -> 92), a raid detail on the +0xB8
// list; its agents go back at the pool tail at its disband.
GOC_TEST(gapmisc5_a_raid_drafts_eight_agents_and_returns_them_at_the_disband) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    auto& f = w->justice().fbi();
    const std::size_t n0 = f.pool.size();
    EXPECT(n0 >= 10);
    const std::size_t d0 = f.details.size();
    w->justice().crimes_mutable().push_back(solved_fbi_row(*w, 5, human_gang(*w), *site));
    w->debug_run_police_raids();
    EXPECT_EQ(f.pool.size(), n0 - 8);
    EXPECT_EQ(f.details.size(), d0 + 1);
    if (f.details.size() != d0 + 1) return;
    EXPECT(f.details.back().raid);
    EXPECT_EQ(f.details.back().men.size(), std::size_t{7});
    // The disband: no squad out (the squad is cleared), so the next F.B.I. weekly gives them back.
    const_cast<goc::core::PoliceRaidSquads&>(w->raid_squads()).squads_mutable().clear();
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    std::vector<goc::core::GangDef>& gangs =
        const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng(5);
    w->justice().weekly_tick(ents, &gangs, rng);
    bool any_raid = false;
    for (const auto& d : f.details) any_raid = any_raid || d.raid;
    EXPECT(!any_raid);
    EXPECT_EQ(f.pool.size(), n0);
}

// 0x4F6ED0 @0x4F72E4-@0x4F7330: the cell's tag 26..31 occupant is flagged at the dispatch, before
// any squad has reached the site.
GOC_TEST(gapmisc5_the_cells_occupants_are_flagged_at_the_dispatch) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == hg &&
            all[i].raw_tag >= 28 && all[i].raw_tag <= 29 && !all[i].arrested && all[i].on_map())
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    all[man].fine_col = static_cast<std::uint16_t>(site->fine_col);
    all[man].fine_row = static_cast<std::uint16_t>(site->fine_row);
    all[man].wanted = false;
    w->justice().crimes_mutable().push_back(solved_fbi_row(*w, 5, hg, *site));
    w->debug_run_police_raids();
    EXPECT(all[man].wanted);
    // The squad is still on its way (it has not worked the site).
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});
}

// GOCS v282: the raid flag and the men round-trip.
GOC_TEST(gapmisc5_a_raid_detail_round_trips_through_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    auto w2 = world_of("Scene1");
    EXPECT(w.has_value() && w2.has_value());
    if (!w || !w2) return;
    auto& f = w->justice().fbi();
    goc::core::FbiDetailRec d;
    d.id = 0x80000009u;
    d.crime_serial = 77;
    d.raid = true;
    d.agent = f.pool[0];
    d.men.push_back(f.pool[1]);
    d.men.push_back(f.pool[2]);
    f.pool.erase(f.pool.begin(), f.pool.begin() + 3);
    f.details.push_back(d);
    const fs::path tmp = fs::temp_directory_path() / "goc_gapmisc5_raid.sav";
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp.string()));
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp.string()));
    const auto& g = w2->justice().fbi();
    EXPECT_EQ(g.details.size(), f.details.size());
    if (g.details.empty()) return;
    EXPECT(g.details.back().raid);
    EXPECT_EQ(g.details.back().men.size(), std::size_t{2});
    EXPECT_EQ(g.details.back().crime_serial, 77u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The details' captive delivery (0x580360) sits inside the F.B.I. weekly (0x4F4340):
// after the police weekly, before the details' own weeklies, once per pass.
GOC_TEST(gapmisc5_the_captive_delivery_runs_before_the_fbi_details_weeklies) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& f = w->justice().fbi();
    goc::core::FbiDetailRec d;
    d.id = 0x80000011u;
    d.crime_serial = 12345;
    d.raid = true;
    d.agent = f.pool[0];
    f.pool.erase(f.pool.begin());
    f.details.push_back(d);
    int agent_weeklies = 0, seen_at_delivery = -1, deliveries = 0;
    w->justice().set_fbi_agent_weekly([&](goc::core::FbiAgent&, goc::core::IRng&) { ++agent_weeklies; });
    w->justice().set_fbi_detail_delivery([&] { ++deliveries; seen_at_delivery = agent_weeklies; });
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    std::vector<goc::core::GangDef>& gangs =
        const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng(3);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(deliveries, 1);
    EXPECT_EQ(seen_at_delivery, 0);
    EXPECT(agent_weeklies > 0);
}
