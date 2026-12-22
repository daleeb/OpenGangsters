// Lane gapai (2026-12-07): OpenGOC-sort gaps in AI, orders/combat, police/courts (tiers B / E).
// Retail-rule pins, each with its address:
//  - 0x413810 / 0x413430 / 0x4139A0: the territory distance 0x6D5D70 divides the perceived power by;
//  - 0x6D8360 / 0x48D1A0 / 0x48D0B0: the card execution's loyalty, fear and hostility arms;
//  - 0x6C6C60: the Launch campaign job card's quote.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/map/ring_walk.h"
#include "core/sim/command_tabs.h"
#include "core/sim/election.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::BitGridView;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool gapai_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> gapai_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

std::vector<std::uint8_t> cells(int w, int h, std::initializer_list<std::pair<int, int>> set) {
    std::vector<std::uint8_t> b(static_cast<std::size_t>(w * h), 0);
    for (const auto& [x, y] : set) b[static_cast<std::size_t>(y * w + x)] = 1;
    return b;
}

int clamp_add(int v, int d) { return v + d < 0 ? 0 : v + d > 255 ? 255 : v + d; }

}  // namespace

// 0x413430: a set cell whose 3 x 3 neighbourhood is all set and inside the grid is interior and
// cleared; the edge of a filled 5 x 5 square stays (16 cells), the centre 3 x 3 goes.
GOC_TEST(gapai_bitgrid_outline_clears_the_interior_413430) {
    std::vector<std::uint8_t> b(25, 1);
    const BitGridView v{5, 5, &b};
    const std::vector<std::uint8_t> o = goc::core::bitgrid_outline_413430(v);
    int n = 0;
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 5; ++x) {
            const bool edge = x == 0 || y == 0 || x == 4 || y == 4;
            EXPECT_EQ(o[static_cast<std::size_t>(y * 5 + x)] != 0, edge);
            n += o[static_cast<std::size_t>(y * 5 + x)] != 0;
        }
    EXPECT_EQ(n, 16);
}

// 0x413810: 0 when the territories share a block (0x412640), -1 when one is empty, else the
// Chebyshev distance between the outlines as the 0x60AD60 walk from B's centre finds it, with
// the visitor 0x4139A0's stop (dx > best and dy > best) taken where it falls: for A's second
// cell (8, 8) the walk stops at once at the centre (4, 4), so B's (7, 7), one away, is never
// seen and the answer stays 2 (from (1, 4) to (3, 4)).
GOC_TEST(gapai_territory_distance_is_retails_ring_walk_413810) {
    const auto a1 = cells(9, 9, {{1, 4}});
    const auto b1 = cells(9, 9, {{1, 4}, {6, 6}});
    EXPECT_EQ(goc::core::territory_distance_413810({9, 9, &a1}, {9, 9, &b1}), 0);
    const auto none = cells(9, 9, {});
    EXPECT_EQ(goc::core::territory_distance_413810({9, 9, &a1}, {9, 9, &none}), -1);
    EXPECT_EQ(goc::core::territory_distance_413810({9, 9, &none}, {9, 9, &a1}), -1);
    const auto b2 = cells(9, 9, {{4, 7}});
    EXPECT_EQ(goc::core::territory_distance_413810({9, 9, &a1}, {9, 9, &b2}), 3);
    const auto a3 = cells(9, 9, {{1, 4}, {8, 8}});
    const auto b3 = cells(9, 9, {{3, 4}, {7, 7}});
    EXPECT_EQ(goc::core::territory_distance_413810({9, 9, &a3}, {9, 9, &b3}), 2);
}

// 0x6D8360 via the card execution (0x67C7B0 / 0x680810): killing a man of a lieutenant's team
// (0x48D1A0) gives the lieutenant hostility(g) += 16 and fear(g) += 16, his other men fear(g) +=
// 16 (0x48D0B0), and every man on the gang's lists loyalty -10 (0x6D40A0). Killing a +0xFC
// lieutenant (0x48D170) frightens his own team and every other +0xFC lieutenant (+16 each).
GOC_TEST(gapai_card_kill_runs_gang_kill_member_hits_6d8360) {
    if (!gapai_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gapai_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    const auto ghg = static_cast<std::size_t>(hg);
    auto& all = w->entities_mutable().all_mutable();
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, hg);
    std::vector<std::size_t> lts;
    for (const std::size_t i : tabs)
        if (all[i].alive && all[i].raw_tag == 28 && all[i].type_index == 31 &&
            !all[i].second_list)
            lts.push_back(i);
    EXPECT(lts.size() >= 2);
    if (lts.size() < 2) return;
    const std::size_t lt = lts[0], lt2 = lts[1];
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.gang == hg && p.raw_tag == 29 &&
            !p.parked && !p.held_list && i != lt && i != lt2)
            men.push_back(i);
    }
    EXPECT_EQ(men.size(), std::size_t{2});
    if (men.size() != 2) return;
    for (const std::size_t m : men) {
        all[m].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
        all[m].head_index1 = 0;
        all[m].attitude_fear[ghg] = 100;
    }
    all[lt].attitude_fear[ghg] = 100;
    all[lt].attitude_hostility[ghg] = 100;
    all[lt2].attitude_fear[ghg] = 100;
    const bool listed1 = goc::core::on_gang_lists(all[men[1]], hg);
    const int loy1 = all[men[1]].loyalty;
    EXPECT(w->card_kill(men[0]));
    EXPECT_EQ(static_cast<int>(all[lt].attitude_hostility[ghg]), 116);
    EXPECT_EQ(static_cast<int>(all[lt].attitude_fear[ghg]), 116);
    EXPECT_EQ(static_cast<int>(all[men[1]].attitude_fear[ghg]), 116);
    EXPECT_EQ(static_cast<int>(all[lt2].attitude_fear[ghg]), 100);   // not his team
    EXPECT_EQ(static_cast<int>(all[men[1]].loyalty), listed1 ? clamp_add(loy1, -10) : loy1);
    // The lieutenant himself: his team (0x48D0B0 inside 0x48D170) and the other +0xFC lieutenant.
    EXPECT(w->card_kill(lt));
    EXPECT_EQ(static_cast<int>(all[men[1]].attitude_fear[ghg]), 132);
    EXPECT_EQ(static_cast<int>(all[lt2].attitude_fear[ghg]), 116);
}

// 0x6C6C60: the Launch campaign card's "Cost $%i" is the LV sum over the human gang's blocks
// >> 2, a fixed 4 whatever the Constants divisor (dword_902814) says.
GOC_TEST(gapai_campaign_card_cost_is_lv_sum_shr2_6c6c60) {
    if (!gapai_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gapai_scene1();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        const long long sum = goc::core::election::territory_lv_sum(*w->grid(), g);
        EXPECT_EQ(goc::core::election::campaign_card_cost(*w->grid(), g),
                  static_cast<int>(sum) >> 2);
        if (g == 0) EXPECT(sum > 0);
    }
}

// Round 2. 0x761CC0's tail 0x406EA6 = 0x439560 books an event-book node of type 16 (the gang
// byte) at the Go Straight exec; the paper 0x596640 reads the class-16 nodes (0x59AFD0) between
// the class-15 and class-17 ones: the lead "\"I'M GOING STRAIGHT!\"" with "<NAME> DECALRES
// INTENT AT PRESS CONFERENCE" (retail's spelling) when no earlier generator took the slot.
GOC_TEST(gapai_go_straight_books_node16_and_the_lead_439560_59afd0) {
    if (!gapai_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gapai_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    w->begin_working_week();
    w->politics().straight[static_cast<std::size_t>(hg)] = true;   // the order exec's write
    w->debug_go_straight_effects(static_cast<std::size_t>(hg));   // the rest of 0x761CC0
    bool booked = false;
    for (const auto& ev : w->orders().news_events())
        if (ev.type == 16 && ev.gang == hg) booked = true;
    EXPECT(booked);
    goc::core::NewsDigest d{};
    const World::NewsLead lead = w->compose_front_page(d);
    if (lead.headline.find("STRAIGHT") != std::string::npos) {
        EXPECT_EQ(lead.headline, std::string("\"I'M GOING STRAIGHT!\""));
        EXPECT(lead.subline.find(" DECALRES INTENT AT PRESS CONFERENCE") != std::string::npos);
    } else {
        std::printf("  (an earlier generator holds the lead: %s)\n", lead.headline.c_str());
    }
    // A class-15 (enters) node goes before it: the campaign lead wins the slot.
    d.camp_in = static_cast<std::uint8_t>(1u << hg);
    const World::NewsLead lead2 = w->compose_front_page(d);
    EXPECT(lead2.headline != std::string("\"I'M GOING STRAIGHT!\""));
}

// 0x6D6390 / 0x49C1A0 / 0x49CA80 at the end of every gang's turn: per lieutenant (its own place,
// slot from 0), his +0x114 men and he take the Stop 0x565C30(0, slot), slot += 16, then each
// +0x1C0 head's men and the head take the next slot (+16 each head). A computer gang's heads and
// their men are set down together first (0x49CA80: the head's +0x114 on the head's point).
GOC_TEST(gapai_turn_meeting_stops_and_set_down_6d6390) {
    if (!gapai_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gapai_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->begin_working_week();
    // The first rollover parks the sim in the planning window; Begin runs the turns.
    for (int k = 0; k < 400000 && w->week() < 1; ++k) w->advance(0.05);
    w->begin_working_week();
    const auto& all = w->entities().all();
    int checked_heads = 0;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (!w->gangs()[g].active) continue;
        for (const std::size_t lt : goc::core::command_tabs(*w, static_cast<int>(g), SIZE_MAX)) {
            if (all[lt].second_list) continue;
            const auto lt1 = static_cast<std::uint32_t>(lt + 1);
            // Lieutenants alone at their cell: slot 0 for him and his men.
            bool alone = true;
            for (const std::size_t o : goc::core::command_tabs(*w, static_cast<int>(g), SIZE_MAX))
                if (o != lt && !all[o].second_list && all[o].fine_col == all[lt].fine_col &&
                    all[o].fine_row == all[lt].fine_row)
                    alone = false;
            if (!alone || !w->gangs()[g].human) continue;   // a set-down moves the places
            EXPECT_EQ(static_cast<int>(w->orders().lead_stop(lt)), 0);
            int k = 0;
            for (std::size_t h = 0; h < all.size(); ++h) {
                const Entity& e = all[h];
                if (h == lt || e.kind != EntityKind::Person || e.gang != static_cast<int>(g) ||
                    e.raw_tag != 28 || e.type_index == 31 || e.crew_leader_index1 != lt1)
                    continue;
                ++k;
                EXPECT_EQ(static_cast<int>(w->orders().lead_stop(h)), 16 * k);
                for (const std::uint32_t m1 : e.squad)
                    EXPECT_EQ(static_cast<int>(w->orders().lead_stop(m1 - 1)), 16 * k);
                ++checked_heads;
            }
        }
    }
    // The computer gangs: every head's live +0x114 man stands on his head's cell.
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (w->gangs()[g].human || !w->gangs()[g].active) continue;
        for (std::size_t h = 0; h < all.size(); ++h) {
            const Entity& e = all[h];
            if (e.kind != EntityKind::Person || e.gang != static_cast<int>(g) || e.raw_tag != 28 ||
                !e.alive)
                continue;
            if (w->orders().lead_stop(h) == 0 && e.squad.empty()) continue;
            for (const std::uint32_t m1 : e.squad) {
                const Entity& m = all[m1 - 1];
                if (!m.alive || m.custody || m.arrested || m.aboard) continue;
                EXPECT(m.fine_col == e.fine_col && m.fine_row == e.fine_row);
            }
        }
    }
    int stopped = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (w->orders().lead_stop(i) > 0) ++stopped;
    EXPECT(stopped > 0);
    std::printf("  heads checked on the human gang: %d, men under a head Stop: %d\n",
                checked_heads, stopped);
}
