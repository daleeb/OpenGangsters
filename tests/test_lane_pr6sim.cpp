// PR6SIM (player report 6, 2026-12-06, on 1.3).
// A. "A stationary PC outside of my base ... he always seems to have the same name, even if I roll
//    a new city ... After he died there was another identical person in his place." He was a
//    tag-36 HQ-patrol spy. The generated city's keeper 0x6633F0 spawns three through 0x663480; the
//    slot setter 0x630C50 opens with the civilian init 0x5D1FB0 (Mobile_init2 0x5A2CD0's id,
//    gender, ethnic group, names and face; the look pick; the home pick 0x606FF0(9) and the
//    position pick 0x606DC0). The recode ran none of it: every spy kept name indices 0 and was
//    stood on his first waypoint, a gang's HQ front (stacked when the fronts permuted alike).
// B. "Giving an order to a specific mobster from a lieutenant's group but leaving all others
//    without orders leads to those without orders leaving the HQ at the beginning of the week."
//    Retail's week-start meeting is the team record's own (0x4C3DD0 -> 0x4DC340 over the record
//    and its +0x114 men); a man with no order is in no group. The recode summoned the whole crew.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

struct Pr6Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit Pr6Rig(const char* tag) {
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

std::string full_name(const Pr6Rig& r, const Entity& e) {
    goc::core::PersonName pn;
    if (r.assets.names_dat && goc::core::person_name_parts(&*r.assets.names_dat, e, pn))
        return pn.first + " " + pn.sur;
    return {};
}

}  // namespace

// A: the three spies a new city spawns carry a rolled identity (names from their own group),
// a home and the 0x606DC0 pick. Fronts and repeated cells are both legal.
GOC_TEST(pr6_spawned_spies_roll_their_identity_and_take_the_606DC0_pick) {
    std::vector<std::set<std::string>> names_by_seed;
    for (const std::uint32_t seed : {7u, 1234u}) {
        Pr6Rig r("goc_pr6_spies");
        if (!r.ok || !r.assets.names_dat) {
            std::printf("  (no install - skip)\n");
            return;
        }
        // 0x630C50 L15 -> 0x5D1FB0. Replay the land-value pick (0x606DC0)
        // from its own input stream, before any waypoint or later grid changes.
        std::vector<std::pair<int, int>> picks;
        r.world.debug_before_spy_pick = [&](const goc::core::IRng& stream,
                                            const goc::core::CivilianDirector& director,
                                            const goc::core::MovementSystem& movement) {
            std::uint64_t state = 0;
            EXPECT(stream.capture_state(state));
            goc::core::Msvc1998Rng replay;
            EXPECT(replay.restore_state(state));
            int x = -1, y = -1;
            EXPECT(director.pick_redistribute(movement, replay, x, y));
            picks.emplace_back(x, y);
        };
        EXPECT(r.session->generate_scene(seed, 1, 1, "L. Test"));
        r.world.debug_before_spy_pick = {};
        const auto& all = r.world.entities().all();
        std::set<std::string> names;
        int spies = 0, homed = 0, zero_names = 0;
        for (const Entity& e : all) {
            if (e.kind != EntityKind::Person || e.raw_tag != 36 || !e.alive) continue;
            const auto slot = static_cast<std::size_t>(spies++);
            if (slot < picks.size()) {
                EXPECT_EQ(e.fine_col, picks[slot].first);
                EXPECT_EQ(e.fine_row, picks[slot].second);
                EXPECT_EQ(e.sub_x, 48);
                EXPECT_EQ(e.sub_y, 48);
            }
            const std::string n = full_name(r, e);
            std::printf("  seed %u spy '%s' ethnic %u at %d,%d home %d\n", seed, n.c_str(),
                        e.ethnic, e.fine_col, e.fine_row, e.has_home ? 1 : 0);
            names.insert(n);
            if (e.has_home) ++homed;
            if (e.first_name == 0 && e.second_name == 0 && e.ethnic == 0) ++zero_names;
        }
        EXPECT_EQ(spies, 3);
        EXPECT_EQ(static_cast<int>(names.size()), spies);    // three rolled names
        EXPECT_EQ(picks.size(), static_cast<std::size_t>(spies));
        EXPECT_EQ(homed, spies);
        EXPECT_EQ(zero_names, 0);
        // The HQ front's host (0x6566A0): his vt+0xC identity, male, names re-rolled.
        int hosts = 0, host_rolled = 0;
        for (const Entity& e : all) {
            if (e.kind != EntityKind::Person || e.raw_tag != 28 || e.source_section != 15) continue;
            ++hosts;
            const std::string n = full_name(r, e);
            std::printf("  seed %u host gang %d '%s' ethnic %u gender %u\n", seed, e.gang,
                        n.c_str(), e.ethnic, e.gender);
            if (!(e.first_name == 0 && e.second_name == 0 && e.ethnic == 0) && e.gender == 1)
                ++host_rolled;
            names.insert("host:" + n);
        }
        EXPECT(hosts >= 4);
        EXPECT_EQ(host_rolled, hosts);
        names_by_seed.push_back(names);
    }
    // Each city rolls its own: no name is shared between the two cities.
    EXPECT(names_by_seed.size() == 2);
    if (names_by_seed.size() == 2)
        for (const std::string& n : names_by_seed[0]) EXPECT(names_by_seed[1].count(n) == 0);
}

// B: one hood of a lieutenant's team booked, the others not: at Begin the booked hood takes his
// order and goes; his team mates and the lieutenant keep no order, enter no meeting and stay
// where they stood (the HQ) through the first part of the week.
GOC_TEST(pr6_unordered_team_mates_stay_at_the_hq_and_the_booked_man_goes) {
    Pr6Rig r("goc_pr6_squad");
    if (!r.ok || !r.assets.names_dat) {
        std::printf("  (no install - skip)\n");
        return;
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));
    World& w = r.world;
    const int h = goc::game::human_gang_idx(w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const auto& all = w.entities().all();
    // A new city's lieutenant has one hood; the player gives him two more from the pool.
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang == h && all[i].raw_tag == 28 &&
            all[i].source_section != 15)
            lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    for (std::size_t j = 0; j < all.size(); ++j)
        if (all[j].kind == EntityKind::Person && all[j].alive && all[j].gang == h &&
            all[j].raw_tag == 29 && all[j].crew_leader_index1 == 0)
            (void)r.cmd->assign_team({static_cast<std::uint32_t>(j), static_cast<std::uint32_t>(lt)});
    std::vector<std::size_t> men;
    for (std::size_t j = 0; j < all.size(); ++j)
        if (all[j].kind == EntityKind::Person && all[j].alive && all[j].raw_tag == 29 &&
            all[j].crew_leader_index1 == lt + 1)
            men.push_back(j);
    EXPECT(men.size() >= 3);
    if (men.size() < 2) return;
    w.set_planning_enabled(true);
    w.enter_planning();
    const std::size_t booked = men[0];
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(all[booked].fine_col + 12);
    o.dest_row = all[booked].fine_row;
    EXPECT(r.cmd->issue_order({static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(booked), o})
               .ok);
    std::vector<std::size_t> idle(men.begin() + 1, men.end());
    idle.push_back(lt);
    std::vector<std::pair<int, int>> at0;
    for (const std::size_t i : idle) at0.push_back({all[i].fine_col, all[i].fine_row});
    w.begin_working_week();
    const goc::core::OrderQueue* bq = w.orders().queue(booked);
    EXPECT(bq && bq->has_current());   // handed at once, no rendezvous first
    if (bq && bq->has_current()) EXPECT(bq->current()->kind == goc::core::OrderKind::GoTo);
    for (const auto& m : w.meetings().meetings()) EXPECT(m.gang != h);
    const int bc0 = all[booked].fine_col;
    w.debug_run_ticks(1200);
    int moved = 0, ordered = 0;
    for (std::size_t k = 0; k < idle.size(); ++k) {
        const Entity& e = w.entities().all()[idle[k]];
        const goc::core::OrderQueue* q = w.orders().queue(idle[k]);
        if (e.fine_col != at0[k].first || e.fine_row != at0[k].second) ++moved;
        if (e.week_order_mode != 0) ++moved;
        // gapai re-pin (0x49C1A0 @0x49C2FA, the turn-end meeting call 0x6D6390): the lieutenant with
        // no order is given a kind-4 one with the head Stop; his +0x1A0 team men get nothing.
        if (idle[k] == lt) {
            EXPECT(q && q->has_current() && q->current()->kind == goc::core::OrderKind::Stand);
            continue;
        }
        if (q && q->has_current()) ++ordered;
    }
    std::printf("  team of #%zu: booked #%zu col %d -> %d, %zu idle men: moved %d, ordered %d\n", lt,
                booked, bc0, w.entities().all()[booked].fine_col, idle.size(), moved, ordered);
    EXPECT_EQ(moved, 0);
    EXPECT_EQ(ordered, 0);
    EXPECT(w.entities().all()[booked].fine_col != bc0);
}
