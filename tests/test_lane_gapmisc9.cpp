// Lane gapmisc round 9: (" round 9").
//  (a) the visible raid squad is the detail's own agents (street bodies: the lead tag 20, the men tag
//      19), not police officers; the disband retires the bodies and dissolves the squad;
//  (b) 0x580360 @L455: a raid detail's goal is not the investigation's (33), so it disbands at EVERY F.B.I.
//      weekly, its raid out or not (round 5's "waits / mismatch arm drops the crime" read was wrong);
//  (c) the occupants' surrender test reads the detail's men (+0xA0), not the squad's member count.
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


namespace {

// Solve one F.B.I. row at `site` and dispatch the raid (the planner's state-4 arm).
bool dispatch_raid(goc::core::World& w, const Cell& site, std::uint32_t* serial = nullptr) {
    auto c = solved_fbi_row(w, 5, human_gang(w), site);
    if (serial) *serial = c.serial;
    w.justice().crimes_mutable().push_back(c);
    w.debug_run_police_raids();
    return !w.justice().fbi().details.empty() && w.justice().fbi().details.back().raid;
}

void drop_crime(goc::core::World& w, std::uint32_t serial) {
    auto& cs = w.justice().crimes_mutable();
    cs.erase(std::remove_if(cs.begin(), cs.end(),
                            [&](const goc::core::CrimeEvent& c) { return c.serial == serial; }),
             cs.end());
}

}  // namespace

// (a) The squad that rides to the site is the detail's agents: the lead the detail (tag 20), the
// seven men tag 19, each with the pool record's own identity; no police officer is in it.
GOC_TEST(gapmisc9_the_raid_squad_is_the_details_own_agents) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    w->debug_clear_police_stations();   // 0x4F6ED0 uses its own +0x158
    EXPECT(dispatch_raid(*w, *site));
    const auto& d = w->justice().fbi().details.back();
    EXPECT_EQ(d.bodies.size(), std::size_t{8});
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});
    if (w->raid_squads().squads().size() != 1 || d.bodies.size() != 8) return;
    const auto& sq = w->raid_squads().squads().front();
    EXPECT_EQ(sq.members.size(), std::size_t{8});
    EXPECT_EQ(sq.case_serial, d.crime_serial);
    int col = -1, row = -1;
    EXPECT(w->debug_fbi_dept_pos6(col, row));
    EXPECT_EQ(static_cast<int>(sq.station_col), col);
    EXPECT_EQ(static_cast<int>(sq.station_row), row);
    const auto& all = w->entities().all();
    // 0x4F6ED0 0x582290 L58/121: own van on all eight goals.
    EXPECT(d.car_index1 && d.car_index1 <= all.size());
    EXPECT_EQ(sq.car_index1, d.car_index1);
    if (!d.car_index1 || d.car_index1 > all.size()) return;
    const Entity& van = all[d.car_index1 - 1];
    EXPECT_EQ(static_cast<int>(van.raw_tag), 12);
    EXPECT_EQ(static_cast<int>(van.sprite_row), 17);
    EXPECT(goc::core::TrafficSystem::fbi_car_slot(van));
    bool listed = false;
    for (std::size_t k = 0; k < w->traffic().vehicle_count(); ++k) {
        if (w->traffic().car_entity(k) + 1 != d.car_index1) continue;
        listed = w->traffic().car_is_police(k);
        EXPECT_EQ(w->traffic().car_mover(k).flags54 & 0x7Cu, 4u | van.ctor_gap54);
    }
    EXPECT(listed);
    for (std::size_t k = 0; k < sq.members.size() && k < d.bodies.size(); ++k) {
        EXPECT_EQ(sq.members[k].index1, d.bodies[k]);
        const Entity& e = all[d.bodies[k] - 1];
        if (sq.riding) EXPECT_EQ(e.vehicle_index1, d.car_index1);
        EXPECT_EQ(static_cast<int>(e.raw_tag), k == 0 ? 20 : 19);
        EXPECT(!e.detached);
        EXPECT(e.alive);
        const goc::core::FbiAgent& rec = k == 0 ? d.agent : d.men[k - 1];
        EXPECT_EQ(static_cast<int>(e.first_name), static_cast<int>(rec.first_name));
        EXPECT_EQ(static_cast<int>(e.second_name), static_cast<int>(rec.second_name));
        EXPECT_EQ(e.face_bits, rec.face_bits);
        EXPECT_EQ(static_cast<int>(e.police_stats[0]), static_cast<int>(rec.quartet[0]));
    }
}

// (a, b) The F.B.I. weekly disbands the raid detail whether or not its raid is out (0x580360 @L455:
// the goal is not 33): the squad is dissolved, the bodies retired, all eight records back at the pool
// tail, and the crime is not dropped.
GOC_TEST(gapmisc9_the_weekly_disbands_a_raid_that_is_still_out) {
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
    std::uint32_t serial = 0;
    EXPECT(dispatch_raid(*w, *site, &serial));
    EXPECT_EQ(f.pool.size(), n0 - 8);
    const std::vector<std::uint32_t> bodies = f.details.back().bodies;
    const auto car1 = f.details.back().car_index1;
    EXPECT(car1 != 0);
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});   // the raid is out
    // The crime leaves state 4 so the same weekly's planner does not raid it again.
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == serial) c.state = goc::core::CrimeState::InCourt;
    w->debug_run_justice_weekly();
    bool any_raid = false;
    for (const auto& d : f.details) any_raid = any_raid || d.raid;
    EXPECT(!any_raid);
    EXPECT_EQ(f.pool.size(), n0);
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{0});
    if (car1 && car1 <= w->entities().size()) {
        EXPECT(w->entities().all()[car1 - 1].kind == EntityKind::Unknown);
        for (std::size_t k = 0; k < w->traffic().vehicle_count(); ++k)
            EXPECT(w->traffic().car_entity(k) + 1 != car1);
    }
    for (const std::uint32_t b : bodies) {
        const Entity& e = w->entities().all()[b - 1];
        EXPECT(e.detached);
        EXPECT(!e.on_map());
    }
}

// A retired body is taken again by the next raid, so the entity count does not grow with the raids.
GOC_TEST(gapmisc9_a_second_raid_takes_the_retired_bodies_again) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    std::uint32_t s1 = 0, s2 = 0;
    EXPECT(dispatch_raid(*w, *site, &s1));
    const std::size_t n1 = w->entities().size();
    drop_crime(*w, s1);
    w->debug_run_justice_weekly();
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{0});
    EXPECT(dispatch_raid(*w, *site, &s2));
    EXPECT_EQ(w->entities().size(), n1);
    EXPECT_EQ(w->justice().fbi().details.back().bodies.size(), std::size_t{8});
    for (const std::uint32_t b : w->justice().fbi().details.back().bodies)
        EXPECT(!w->entities().all()[b - 1].detached);
}

// (c) 0x4D9FB0 / 0x49A530 case 0x14: v4 = the detail's +0xA0 + 1: the men, the lead being the detail.
// A full detail reads 7, a detail drafted from a pool of three reads 2; a squad no detail answers
// (a planted one) has its lead as the detail and the rest as its men.
GOC_TEST(gapmisc9_the_surrender_test_reads_the_details_men) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    auto& f = w->justice().fbi();
    EXPECT(dispatch_raid(*w, *site));
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});
    if (w->raid_squads().squads().size() != 1) return;
    EXPECT_EQ(w->debug_raid_detail_agents(w->raid_squads().squads().front()), 7);
    // A planted squad: no case.
    goc::core::RaidSquad planted = w->raid_squads().squads().front();
    planted.case_serial = 0;
    EXPECT_EQ(w->debug_raid_detail_agents(planted), 7);   // 8 live members, the lead is the detail
    // A short pool: lead + 2.
    const_cast<goc::core::PoliceRaidSquads&>(w->raid_squads()).squads_mutable().clear();
    f.details.clear();
    f.pool.resize(3);
    Cell* site2 = nullptr;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    for (Cell& c : grid.cells_mutable())
        if (&c != site && c.is_business() && !c.premises && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.closed_weeks == 0 &&
            std::max(std::abs(static_cast<int>(c.fine_col) - site->fine_col),
                     std::abs(static_cast<int>(c.fine_row) - site->fine_row)) > 10) {
            site2 = &c;
            break;
        }
    EXPECT(site2 != nullptr);
    if (!site2) return;
    EXPECT(dispatch_raid(*w, *site2));
    EXPECT_EQ(f.details.back().men.size(), std::size_t{2});
    if (w->raid_squads().squads().empty()) return;
    EXPECT_EQ(w->debug_raid_detail_agents(w->raid_squads().squads().back()), 2);
}

// GOCS v284: the bodies round-trip.
GOC_TEST(gapmisc9_a_raid_details_bodies_round_trip_through_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* site = free_site(*w);
    EXPECT(site != nullptr);
    if (!site) return;
    w->debug_run_ticks(2);
    EXPECT(dispatch_raid(*w, *site));
    const fs::path tmp = fs::temp_directory_path() / "goc_gapmisc9_raid.sav";
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp.string()));
    // The bodies are entities the scene did not have, so the file loads back into the same world.
    const std::vector<std::uint32_t> before = w->justice().fbi().details.back().bodies;
    EXPECT_EQ(before.size(), std::size_t{8});
    const auto car1 = w->justice().fbi().details.back().car_index1;
    EXPECT(car1 != 0);
    w->justice().fbi().details.back().car_index1 = 0;
    w->justice().fbi().details.back().bodies.clear();
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp.string()));
    const auto& b = w->justice().fbi().details.back();
    EXPECT(b.raid);
    EXPECT(b.bodies == before);
    EXPECT_EQ(b.car_index1, car1);
    bool listed = false;
    for (std::size_t k = 0; k < w->traffic().vehicle_count(); ++k)
        if (w->traffic().car_entity(k) + 1 == car1) listed = w->traffic().car_is_police(k);
    EXPECT(listed);
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});
    if (!b.bodies.empty() && b.bodies[0] <= w->entities().size())
        EXPECT_EQ(static_cast<int>(w->entities().all()[b.bodies[0] - 1].raw_tag), 20);
    std::error_code ec;
    fs::remove(tmp, ec);
}
