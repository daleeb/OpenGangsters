// (2026-11-19): movement leftovers - the flee's speed class, a
// riding Kill target's cell, the chase's door anchor and the
// in-cell lane chain.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool m1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> m1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& m1_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

}  // namespace

// The flee goal 5 that 0x5DBF30 pushes steps 4 px a person update
// (0x5D2740 case 5: 0x60AC10 / 0x60AC50 with a2 = 4, no tickSpeed factor, no
// jitter draw) and plays action 3 (0x5D7110 case 5). The recode walked it at the Walk row's
// stride bytes (2 px) as a Walk.
GOC_TEST(m1_flee_runs_at_speed_class_4) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_people_bank(*w);
    auto& all = m1_people(*w);
    std::size_t civ = SIZE_MAX, thr = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        if (civ == SIZE_MAX && w->orders().queue(i)) civ = i;
        else if (thr == SIZE_MAX) thr = i;
        if (civ != SIZE_MAX && thr != SIZE_MAX) break;
    }
    EXPECT(civ != SIZE_MAX && thr != SIZE_MAX);
    if (civ == SIZE_MAX || thr == SIZE_MAX) return;
    all[thr].fine_col = all[civ].fine_col;
    all[thr].fine_row = static_cast<std::uint16_t>(all[civ].fine_row + 1);
    w->reanchor_systems();
    auto& orders = const_cast<goc::core::OrderSystem&>(w->orders());
    EXPECT(orders.start_flee(civ, thr, const_cast<goc::core::EntityStore&>(w->entities()),
                             w->movement()));
    const auto wx = [](const Entity& e) { return 96 * static_cast<int>(e.fine_col) + e.sub_x; };
    const auto wy = [](const Entity& e) { return 96 * static_cast<int>(e.fine_row) + e.sub_y; };
    constexpr int kFleeStep = 4;   // 0x60AC10 / 0x60AC50 with a2 = 4
    int moves = 0, fours = 0, over = 0, flee_act = 0, other_act = 0, longest = 0;
    for (int t = 0; t < 400 && all[civ].flee_from1 != 0; ++t) {
        const int x0 = wx(all[civ]), y0 = wy(all[civ]);
        w->debug_run_ticks(1);
        if (all[civ].flee_from1 == 0) break;
        // Re-pin (gapmisc round 12): the step is measured as its Euclidean length,
        // not |dx| + |dy|. The idle arm's draws moved the fleeing man's route onto diagonal legs, whose
        // 4 px step reads 5-6 in the Manhattan metric (52 of 200 "over 4" with no step above 4 px); the
        // rule pinned, speed class 4 = a 4 px step, is unchanged.
        const double fx = wx(all[civ]) - x0, fy = wy(all[civ]) - y0;
        const int d = static_cast<int>(std::lround(std::sqrt(fx * fx + fy * fy)));
        if (d == 0) continue;
        ++moves;
        fours += d == kFleeStep;
        over += d > kFleeStep;
        longest = std::max(longest, d);
        if (all[civ].action == static_cast<std::uint8_t>(goc::data::PersonAction::Flee))
            ++flee_act;
        else
            ++other_act;
    }
    std::printf("  flee moves %d: 4 px %d, over 4 %d; action Flee %d, other %d\n", moves, fours,
                over, flee_act, other_act);
    EXPECT(moves >= 10);
    // Re-pin (gapmisc round 12): the rule is the step size, 4 px, reached and never exceeded; the old
    // "half the steps are full" measured the route's turns, which the idle arm's draws changed.
    EXPECT_EQ(longest, kFleeStep);
    EXPECT_EQ(over, 0);
    EXPECT_EQ(other_act, 0);
}

// (teamsched r24; this REVERSES, whose test this was): goal
// 10 (0x460AE0) and the car's setPos 0x615E80 move the car alone, but the rider's own update
// copies the car's Pos onto his in phase 2 (0x4C3DD0 case 2, 0x4BF5D0,
// 0x75E0E0, 0x743CE0). So a Kill's hunter works from the car's cell.
GOC_TEST(m1_a_riding_person_follows_the_car_a1) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto& all = w->entities().all();
    std::size_t person = SIZE_MAX;
    int gang = -1, best_fetch = 1 << 20;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        for (const Entity& v : all) {
            if (v.kind != EntityKind::Vehicle || v.raw_tag != 13) continue;
            if (v.gang != e.gang || v.driver_index1 != 0) continue;
            const int fetch = std::max(std::abs(static_cast<int>(v.fine_col) - e.fine_col),
                                       std::abs(static_cast<int>(v.fine_row) - e.fine_row));
            if (fetch < best_fetch) {
                best_fetch = fetch;
                person = i;
                gang = e.gang;
            }
        }
    }
    EXPECT(person != SIZE_MAX);
    if (person == SIZE_MAX) return;
    // KIT1 (GOCS v109): a crew drives only the cars on its lieutenant's list (0x4C5810 boards
    // the man's own +0x154, which 0x49C530 deals from the team's +0x220; the garage +0x19C
    // is nobody's). The set-up gives the chosen man his gang's cars, the old garage pick.
    for (Entity& v : w->entities_mutable().all_mutable())
        if (v.kind == EntityKind::Vehicle && v.gang == gang)
            v.car_holder1 = static_cast<std::uint32_t>(person) + 1;
    {   // Re-stage: 0x4C5810 boards only his +0x154, a class 28 / 31 field 0x49C530
        // deals: he is made a class-28 head holding the nearest of his cars.
        auto& mall = w->entities_mutable().all_mutable();
        Entity& pm = mall[person];
        if (pm.raw_tag == 29) {
            pm.raw_tag = 28;
            pm.type_index = 28;
        }
        int best = 1 << 20;
        for (std::size_t i = 0; i < mall.size(); ++i) {
            const Entity& v = mall[i];
            if (v.kind != EntityKind::Vehicle || !v.alive || v.gang != gang ||
                v.driver_index1 != 0)
                continue;
            const int d = std::max(std::abs(static_cast<int>(v.fine_col) - pm.fine_col),
                                   std::abs(static_cast<int>(v.fine_row) - pm.fine_row));
            if (d < best) {
                best = d;
                pm.car_slot1 = static_cast<std::uint32_t>(i) + 1;
            }
        }
    }
    // gaptraffic r20 re-stage (as the driving tests in r19): since r19 the car drives on the
    // mover, which steps a gang car only from a list 0x6D7AD0 walks (the accountant's
    // and lawyer's slots, the garage +0x19C, each +0xFC / +0x11C man's +0x220). The test's man (a
    // hood made class 28) heads no list, so his cars go back on the garage; he still boards his
    // +0x154 (car_slot1, 0x4C5810).  Was: car_holder1 = him, a list no walk reaches (the car never moved).
    for (Entity& v : w->entities_mutable().all_mutable())
        if (v.kind == EntityKind::Vehicle && v.gang == gang) v.car_holder1 = 0;
    int dest_c = -1, dest_r = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = std::max(std::abs(gd.hq_col - all[person].fine_col),
                               std::abs(gd.hq_row - all[person].fine_row));
        if (d >= 40 && d <= 120) { dest_c = gd.hq_col; dest_r = gd.hq_row; break; }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    goc::core::Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(person, o);
    int board_c = -1, board_r = -1, aboard_ticks = 0, off_board = 0, car_away = 0, with_car = 0;
    bool alighted = false;
    for (int t = 0; t < 12000; ++t) {
        w->debug_run_ticks(1);
        const Entity& p = all[person];
        if (p.aboard && p.vehicle_index1 != 0) {
            if (board_c < 0) { board_c = p.fine_col; board_r = p.fine_row; }
            ++aboard_ticks;
            off_board += (p.fine_col != board_c || p.fine_row != board_r) ? 1 : 0;
            const Entity& car = all[p.vehicle_index1 - 1];
            car_away += std::max(std::abs(static_cast<int>(car.fine_col) - board_c),
                                 std::abs(static_cast<int>(car.fine_row) - board_r)) >= 5
                            ? 1 : 0;
            if (std::max(std::abs(static_cast<int>(car.fine_col) - board_c),
                         std::abs(static_cast<int>(car.fine_row) - board_r)) >= 5 &&
                p.fine_col == car.fine_col && p.fine_row == car.fine_row)
                ++with_car;
        }
        if (board_c >= 0 && !p.aboard) { alighted = true; break; }
    }
    std::printf("  boarded at (%d,%d): aboard %d ticks, off that cell %d, car 5+ cells away %d,"
                " alighted %d at (%u,%u)\n", board_c, board_r, aboard_ticks, off_board, car_away,
                alighted ? 1 : 0, static_cast<unsigned>(all[person].fine_col),
                static_cast<unsigned>(all[person].fine_row));
    EXPECT(aboard_ticks > 0);
    EXPECT(car_away > 0);          // the car drove off with him
    EXPECT(off_board > 0);         // his Pos left the boarding cell
    EXPECT(with_car > 0);          // ...with the car (Pos := car Pos, phase 2)
    EXPECT(alighted);
    EXPECT(std::max(std::abs(static_cast<int>(all[person].fine_col) - dest_c),
                    std::abs(static_cast<int>(all[person].fine_row) - dest_r)) <
           std::max(std::abs(board_c - dest_c), std::abs(board_r - dest_r)));   // set at the car
}

namespace {

// A live class-28 man of an AI gang standing on the map, and his gang.
std::size_t m1_ai_lieutenant(World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (!w.orders().queue(i)) continue;
        return i;
    }
    return SIZE_MAX;
}

}  // namespace

// SetTarget 0x4A91C0 sets +0x84 0x800000 only on a
// class 27..31 man of an AI gang other than the local one; 0x4A8C90 clears it on a gang
// person; the weekly reset 0x460300 (L49) clears it.
GOC_TEST(m1_watch_scatter_bit_gates) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = m1_people(*w);
    const std::size_t lt = m1_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    std::size_t human = SIZE_MAX, civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (human == SIZE_MAX && e.raw_tag >= 27 && e.raw_tag <= 31 && e.gang >= 0 &&
            w->gangs()[static_cast<std::size_t>(e.gang)].human)
            human = i;
        if (civ == SIZE_MAX && e.raw_tag == 16) civ = i;
    }
    EXPECT(human != SIZE_MAX && civ != SIZE_MAX);
    EXPECT(!all[lt].watch_scatter);
    EXPECT(w->set_watch_scatter(lt, true));
    EXPECT(all[lt].watch_scatter);
    EXPECT(!w->set_watch_scatter(lt, true));      // already set
    if (human != SIZE_MAX) EXPECT(!w->set_watch_scatter(human, true));   // the local gang
    if (civ != SIZE_MAX) EXPECT(!w->set_watch_scatter(civ, true));       // class 16
    EXPECT(w->set_watch_scatter(lt, false));
    EXPECT(!all[lt].watch_scatter);
    EXPECT(w->set_watch_scatter(lt, true));
    w->debug_set_reset_reach(lt, 1);   // The gang weekly's walk reached him
    w->debug_run_weekly_person_upkeep();
    EXPECT(!all[lt].watch_scatter);               // 0x460300 step 1
}

// A watched AI lieutenant's ReturnToBase (0x4CED60 L74) walks to a cell
// 0x60B040(25) picked round his home: a building cell (type 1..11, its master) within 25 cells
// on each axis (the first 50 tries' radius) other than home, kept on the order (phase 1). An
// unwatched one walks home.
GOC_TEST(m1_watched_return_to_base_scatters_its_target) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int watched = 0; watched < 2; ++watched) {
        auto w = m1_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        auto& all = m1_people(*w);
        const std::size_t lt = m1_ai_lieutenant(*w);
        EXPECT(lt != SIZE_MAX);
        if (lt == SIZE_MAX) return;
        if (watched) EXPECT(w->set_watch_scatter(lt, true));
        // Home: the man's own cell at load (his spawn anchor; Scene1 sets him down there).
        const int hc = all[lt].fine_col, hr = all[lt].fine_row;
        goc::core::Order o;
        o.kind = OrderKind::ReturnToBase;
        o.dest_col = static_cast<std::uint16_t>(hc);
        o.dest_row = static_cast<std::uint16_t>(hr);
        w->orders().assign(lt, o);
        w->debug_tick_orders();
        const goc::core::Order* cur = w->orders().queue(lt)->current();
        EXPECT(cur != nullptr);
        if (!cur) return;
        std::printf("  watched %d: home (%d,%d), order dest (%u,%u) phase %u\n", watched, hc, hr,
                    static_cast<unsigned>(cur->dest_col), static_cast<unsigned>(cur->dest_row),
                    static_cast<unsigned>(cur->phase()));
        if (!watched) {
            EXPECT_EQ(static_cast<int>(cur->phase()), 0);
            continue;
        }
        EXPECT_EQ(static_cast<int>(cur->phase()), 1);
        EXPECT(cur->dest_col != hc || cur->dest_row != hr);
        EXPECT(std::abs(static_cast<int>(cur->dest_col) - hc) <= 25 + 4);   // + a master shift
        EXPECT(std::abs(static_cast<int>(cur->dest_row) - hr) <= 25 + 4);
        const goc::core::Cell* c = w->grid()->at(cur->dest_col, cur->dest_row);
        EXPECT(c && c->type >= 1 && c->type <= 11);
        EXPECT(c && c->master_col == 0xFFFF && c->master_row == 0xFFFF);
    }
}

// GOCS v81: the bit round-trips; a v79 image (the v81 tail cut, the stamp
// set back) loads with nobody holding it.
GOC_TEST(savestate_v81_lane_m1_watch_scatter_ladder) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t lt = m1_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    EXPECT(w->set_watch_scatter(lt, true));
    const std::string path = goctest::temp_fixture("goc_savestate_v81_m1");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    {
        auto w2 = m1_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        EXPECT(w2->entities().all()[lt].watch_scatter);
    }
    std::size_t img = 0, e79 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img))
        if (name == "v79") e79 = end;
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    // The ruler's offsets count from the image end (debug_save_section_ends).
    EXPECT(e79 > 0 && img >= e79 && b.size() >= img - e79);
    if (e79 == 0 || img < e79 || b.size() < img - e79) return;
    b.resize(b.size() - (img - e79));
    EXPECT(goctest::downgrade_gocs_image(b, 79));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    auto w3 = m1_scene1();
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    EXPECT(!w3->entities().all()[lt].watch_scatter);
    std::filesystem::remove(path);
}

// The GoTo exec 0x4CB870 converts a built destination in place
// with 0x607530 (CivilianDirector::gang_door) before 0x4C5810, which decides the car against
// that point and walks to it; the point is kept on the order (GOCS v83) through the car's fetch
// and the ride, and the man ends his walk on it. New fields: this does not build at base.
GOC_TEST(m1_goto_walks_and_drives_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto& all = w->entities().all();
    std::size_t person = SIZE_MAX;
    int gang = -1, best_fetch = 1 << 20;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        for (const Entity& v : all) {
            if (v.kind != EntityKind::Vehicle || v.raw_tag != 13) continue;
            if (v.gang != e.gang || v.driver_index1 != 0) continue;
            const int fetch = std::max(std::abs(static_cast<int>(v.fine_col) - e.fine_col),
                                       std::abs(static_cast<int>(v.fine_row) - e.fine_row));
            if (fetch < best_fetch) {
                best_fetch = fetch;
                person = i;
                gang = e.gang;
            }
        }
    }
    EXPECT(person != SIZE_MAX);
    if (person == SIZE_MAX) return;
    // KIT1 (GOCS v109): a crew drives only the cars on its lieutenant's list (0x4C5810 boards
    // the man's own +0x154, which 0x49C530 deals from the team's +0x220; the garage +0x19C
    // is nobody's). The set-up gives the chosen man his gang's cars, the old garage pick.
    for (Entity& v : w->entities_mutable().all_mutable())
        if (v.kind == EntityKind::Vehicle && v.gang == gang)
            v.car_holder1 = static_cast<std::uint32_t>(person) + 1;
    {   // Re-stage: 0x4C5810 boards only his +0x154, a class 28 / 31 field 0x49C530
        // deals: he is made a class-28 head holding the nearest of his cars.
        auto& mall = w->entities_mutable().all_mutable();
        Entity& pm = mall[person];
        if (pm.raw_tag == 29) {
            pm.raw_tag = 28;
            pm.type_index = 28;
        }
        int best = 1 << 20;
        for (std::size_t i = 0; i < mall.size(); ++i) {
            const Entity& v = mall[i];
            if (v.kind != EntityKind::Vehicle || !v.alive || v.gang != gang ||
                v.driver_index1 != 0)
                continue;
            const int d = std::max(std::abs(static_cast<int>(v.fine_col) - pm.fine_col),
                                   std::abs(static_cast<int>(v.fine_row) - pm.fine_row));
            if (d < best) {
                best = d;
                pm.car_slot1 = static_cast<std::uint32_t>(i) + 1;
            }
        }
    }
    // gaptraffic r20 re-stage (as the driving tests in r19): since r19 the car drives on the
    // mover, which steps a gang car only from a list 0x6D7AD0 walks (the accountant's
    // and lawyer's slots, the garage +0x19C, each +0xFC / +0x11C man's +0x220). The test's man (a
    // hood made class 28) heads no list, so his cars go back on the garage; he still boards his
    // +0x154 (car_slot1, 0x4C5810).  Was: car_holder1 = him, a list no walk reaches (the car never moved).
    for (Entity& v : w->entities_mutable().all_mutable())
        if (v.kind == EntityKind::Vehicle && v.gang == gang) v.car_holder1 = 0;
    int dest_c = -1, dest_r = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = std::max(std::abs(gd.hq_col - all[person].fine_col),
                               std::abs(gd.hq_row - all[person].fine_row));
        if (d >= 40 && d <= 120) { dest_c = gd.hq_col; dest_r = gd.hq_row; break; }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    const goc::core::Cell* hq = w->grid()->at(static_cast<std::uint32_t>(dest_c),
                                              static_cast<std::uint32_t>(dest_r));
    EXPECT(hq && hq->type >= 1 && hq->type <= 11);
    goc::core::Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(person, o);
    int door_c = -1, door_r = -1, changed = 0, rode = 0, after_ride_dest_ok = 0, after_ride = 0;
    bool done = false;
    for (int t = 0; t < 16000; ++t) {
        w->debug_run_ticks(1);
        const goc::core::OrderQueue* q = w->orders().queue(person);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (!cur || cur->kind != OrderKind::GoTo) { done = true; break; }
        if (cur->door_col < 0xFFFE) {
            if (door_c < 0) { door_c = cur->door_col; door_r = cur->door_row; }
            changed += (cur->door_col != door_c || cur->door_row != door_r) ? 1 : 0;
        }
        if (all[person].aboard) rode = 1;
        if (rode && !all[person].aboard) {
            const auto pr = w->movement().walk_probe(person);
            if (pr.has_agent && pr.directed && !pr.done) {
                ++after_ride;
                after_ride_dest_ok += (pr.dest_col == door_c && pr.dest_row == door_r) ? 1 : 0;
            }
        }
    }
    std::printf("  HQ (%d,%d): door point (%d,%d), changed %d, rode %d, walked after the ride %d"
                " (to the door %d), done %d at (%u,%u)\n", dest_c, dest_r, door_c, door_r,
                changed, rode, after_ride, after_ride_dest_ok, done ? 1 : 0,
                static_cast<unsigned>(all[person].fine_col),
                static_cast<unsigned>(all[person].fine_row));
    EXPECT(door_c >= 0);
    EXPECT(w->movement().walkable(door_c, door_r));
    EXPECT_EQ(changed, 0);
    EXPECT_EQ(rode, 1);
    EXPECT(after_ride > 0);
    EXPECT_EQ(after_ride_dest_ok, after_ride);
    EXPECT(done);
    EXPECT_EQ(static_cast<int>(all[person].fine_col), door_c);
    EXPECT_EQ(static_cast<int>(all[person].fine_row), door_r);
}

// GOCS v83: a GoTo's converted point round-trips with the order book; a v81
// image (the v83 tail cut) loads with none (0xFFFF).
GOC_TEST(savestate_v83_lane_m1_goto_door_point_ladder) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t lt = m1_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = 10;
    o.dest_row = 10;
    o.door_col = 11;
    o.door_row = 12;
    o.door_sx = 30;
    o.door_sy = 60;
    w->orders().assign(lt, o);
    const std::string path = goctest::temp_fixture("goc_savestate_v83_m1");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    {
        auto w2 = m1_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        const goc::core::Order* cur = w2->orders().queue(lt)->current();
        EXPECT(cur != nullptr);
        if (cur) {
            EXPECT_EQ(static_cast<int>(cur->door_col), 11);
            EXPECT_EQ(static_cast<int>(cur->door_row), 12);
            EXPECT_EQ(static_cast<int>(cur->door_sx), 30);
            EXPECT_EQ(static_cast<int>(cur->door_sy), 60);
        }
    }
    std::size_t img = 0, e81 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img))
        if (name == "v81") e81 = end;
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(e81 > 0 && img >= e81 && b.size() >= img - e81);
    if (e81 == 0 || img < e81 || b.size() < img - e81) return;
    b.resize(b.size() - (img - e81));
    EXPECT(goctest::downgrade_gocs_image(b, 81));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    auto w3 = m1_scene1();
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    const goc::core::Order* cur = w3->orders().queue(lt)->current();
    EXPECT(cur != nullptr);
    if (cur) EXPECT_EQ(static_cast<int>(cur->door_col), 0xFFFF);
    std::filesystem::remove(path);
}

namespace {

// The business execs: run `kind` (with `flags`) by an AI gang man on a business
// 6..25 cells away whose door the scan finds. Returns the order's converted point and the
// man's cell on the last tick before the exec left its approach (phase 0 ended or the order
// completed).
struct M1BizRun {
    bool ran = false;
    int door_c = -1, door_r = -1, at_c = -1, at_r = -1, dest_c = -1, dest_r = -1;
    int end_c = -1, end_r = -1;   // his cell once the approach ended
    bool order_done = false;      // the order left his queue
};

// edge: a site on a block edge (x % 5 == 0 / 4, else y % 5 == 0 / 4), as 0x60B5C0 needs;
// officer: a police head (tag 18 / 20) stood on the site first.
M1BizRun m1_business_run(OrderKind kind, std::uint16_t flags, bool bomb, bool edge = false,
                         bool officer = false) {
    M1BizRun r;
    auto w = m1_scene1();
    if (!w) return r;
    wire_app_combat_tables(*w);
    w->reanchor_systems();   // the moved World's system contexts (the door finder's grid)
    const std::size_t lt = m1_ai_lieutenant(*w);
    if (lt == SIZE_MAX) return r;
    EXPECT(goctest::link_test_man(*w, lt));
    const auto& all = w->entities().all();
    const Entity& me = all[lt];
    const auto& grid = *w->grid();
    int best = 1 << 20;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const goc::core::Cell* c = grid.at(col, row);
            if (!c || !c->is_business()) continue;
            const bool part = (c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
                              (c->master_col != col || c->master_row != row);
            if (part && !edge) continue;   // the building's master cell (a part for `edge`)
            const int mc = part ? c->master_col : static_cast<int>(col);
            const int mr = part ? c->master_row : static_cast<int>(row);
            if (c->runner_gang == me.gang) continue;
            const int d = std::max(std::abs(static_cast<int>(col) - me.fine_col),
                                   std::abs(static_cast<int>(row) - me.fine_row));
            if (d < 6 || d > 25 || d >= best) continue;
            if (edge && col % 5 != 0 && col % 5 != 4 && row % 5 != 0 && row % 5 != 4) continue;
            if (!w->civilians().has_door(mc, mr, w->movement())) continue;
            best = d;
            r.dest_c = static_cast<int>(col);
            r.dest_r = static_cast<int>(row);
        }
    if (r.dest_c < 0) return r;
    if (bomb) w->debug_set_armory(static_cast<std::size_t>(me.gang), goc::core::kOrderBombSlot, 5);
    std::size_t cop = SIZE_MAX;
    if (officer) {
        auto& pall = m1_people(*w);
        for (std::size_t k = 0; k < pall.size() && cop == SIZE_MAX; ++k) {
            const Entity& c = pall[k];
            if (c.kind == EntityKind::Person && c.alive && !c.aboard &&
                (c.raw_tag == 18 || c.raw_tag == 20))
                cop = k;
        }
    }
    const auto place_cop = [&]() {   // he stands on the site for the whole run
        if (cop == SIZE_MAX) return;
        Entity& c = m1_people(*w)[cop];
        c.fine_col = static_cast<std::uint16_t>(r.dest_c);
        c.fine_row = static_cast<std::uint16_t>(r.dest_r);
    };
    place_cop();
    goc::core::Order o;
    o.kind = kind;
    o.flags = flags;
    o.dest_col = static_cast<std::uint16_t>(r.dest_c);
    o.dest_row = static_cast<std::uint16_t>(r.dest_r);
    w->orders().assign(lt, o);
    int pc = me.fine_col, pr = me.fine_row;
    for (int t = 0; t < 6000; ++t) {
        w->debug_run_ticks(1);
        place_cop();
        const goc::core::OrderQueue* q = w->orders().queue(lt);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        const bool live = cur && cur->kind == kind && cur->phase() == 0;
        if (cur && cur->kind == kind && cur->door_col < 0xFFFE) {
            r.door_c = cur->door_col;
            r.door_r = cur->door_row;
        }
        if (!live) {
            r.ran = true;
            r.order_done = !(cur && cur->kind == kind);
            r.end_c = all[lt].fine_col;
            r.end_r = all[lt].fine_row;
            break;
        }
        pc = all[lt].fine_col;
        pr = all[lt].fine_row;
    }
    r.at_c = pc;
    r.at_r = pr;
    return r;
}

void m1_expect_door_run(const M1BizRun& r, const char* what) {
    std::printf("  %s: site (%d,%d), door point (%d,%d), last approach cell (%d,%d), ran %d\n",
                what, r.dest_c, r.dest_r, r.door_c, r.door_r, r.at_c, r.at_r, r.ran ? 1 : 0);
    EXPECT(r.dest_c >= 0);
    EXPECT(r.ran);
    EXPECT(r.door_c >= 0);
    EXPECT_EQ(r.at_c, r.door_c);
    EXPECT_EQ(r.at_r, r.door_r);
}

}  // namespace

// The raid 0x4D2250 walks to 0x607530's point and acts once its
// walk is spent and 0x609F40 && 0x4DD1B0 pass. The recode stopped within one cell of
// the site's ring anchor (chase_target). New fields: this does not build at base.
GOC_TEST(m1_raid_walks_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    m1_expect_door_run(m1_business_run(OrderKind::Raid, 0, false), "raid");
}

// The smash's walk-in arm (flags bit2, 0x4D3290) likewise.
GOC_TEST(m1_smash_walk_in_walks_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    m1_expect_door_run(m1_business_run(OrderKind::SmashUpBusiness, goc::core::kOrderAreaSmall,
                                       false),
                       "smash walk-in");
}

// The torch's plant arm (flags bit2, 0x4D3AB0) likewise.
GOC_TEST(m1_torch_plant_walks_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    m1_expect_door_run(m1_business_run(OrderKind::TorchBusiness, goc::core::kOrderAreaSmall,
                                       false),
                       "torch plant");
}

// The bomb's walk-in arm (flags bit2, 0x4D2950) likewise.
GOC_TEST(m1_bomb_plant_walks_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    m1_expect_door_run(m1_business_run(OrderKind::BombBusiness, goc::core::kOrderAreaSmall, true),
                       "bomb plant");
}

namespace {

struct M1ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return i < v.size() ? v[i++] : 0u; }
    void seed(std::uint32_t) override {}
};

}  // namespace

// C13 s3's member 6531, set down at (68,63) in his post cell, his
// head at (62,47) walking to (82,49). The head's goals are 0x565120's [y -> (62,49), x ->
// (82,49)] (|dy| 2 <= |dx| 20: y first). The man's copy is 0x565E40's prefix [x -> 62, y -> 49]
// then the head's two, each rolled by 0x562990. With the rolls 0, -8, -16, 0 the chain merges the
// two y goals (0x5633F0) and cuts both corners (0x563670): (68,63) -> (62,57) diagonal ->
// (62,41) -> (70,33) diagonal -> (82,33). C13 sampled him at (62,41), then (82,33).
GOC_TEST(m1_lane_chain_reproduces_c13_member_6531) {
    using G = goc::core::MovementSystem::LaneGoal;
    const std::vector<G> head = goc::core::MovementSystem::lane_route(62, 47, 82, 49);
    EXPECT_EQ(head.size(), 2u);
    if (head.size() != 2) return;
    EXPECT(head[0].sx == 62 && head[0].sy == 49 && head[0].gx == 0 && head[0].gy == 1);
    EXPECT(head[1].sx == 82 && head[1].sy == 49 && head[1].gx == 1 && head[1].gy == 0);
    M1ScriptRng rng;
    rng.v = {1, 0, 0, 1, 0, 2, 1, 0};   // per goal: the sign draw, then rand % 4
    const auto always = [](int, int) { return true; };
    const std::vector<G> man = goc::core::MovementSystem::lane_copy(68, 63, head, rng, always);
    for (const G& g : man)
        std::printf("  goal (%d,%d) signs (%d,%d)%s\n", g.sx, g.sy, g.gx, g.gy, g.cut ? " cut" : "");
    EXPECT_EQ(rng.i, 8u);
    EXPECT_EQ(man.size(), 4u);
    if (man.size() != 4) return;
    EXPECT(man[0].sx == 62 && man[0].sy == 57 && man[0].gx == -1 && man[0].gy == -1);
    EXPECT(man[1].sx == 62 && man[1].sy == 41 && man[1].gx == 0 && man[1].gy == -1);
    EXPECT(man[2].sx == 70 && man[2].sy == 33 && man[2].gx == 1 && man[2].gy == -1);
    EXPECT(man[3].sx == 82 && man[3].sy == 33 && man[3].gx == 1 && man[3].gy == 0);
}

// The end points C13 s3 read for the other members fit the chain's rule, each axis
// a multiple of 8 within 24 of the head's ((8,24) / (8,48), (89,56) / (81,48), (85,44) / (85,44)),
// and every chain the rolls can make ends on such a point.
GOC_TEST(m1_lane_chain_end_offsets_follow_the_rolls) {
    using G = goc::core::MovementSystem::LaneGoal;
    const int rows[3][4] = {{8, 24, 8, 48}, {89, 56, 81, 48}, {85, 44, 85, 44}};
    for (const auto& r : rows) {
        EXPECT((r[0] - r[2]) % 8 == 0 && std::abs(r[0] - r[2]) <= 24);
        EXPECT((r[1] - r[3]) % 8 == 0 && std::abs(r[1] - r[3]) <= 24);
    }
    const std::vector<G> head = goc::core::MovementSystem::lane_route(62, 47, 82, 49);
    const auto always = [](int, int) { return true; };
    for (std::uint32_t seed = 0; seed < 64; ++seed) {
        M1ScriptRng rng;
        for (int k = 0; k < 8; ++k) rng.v.push_back((seed >> (k % 6)) & 3u);
        const std::vector<G> man = goc::core::MovementSystem::lane_copy(68, 63, head, rng, always);
        EXPECT(!man.empty());
        if (man.empty()) continue;
        const int ex = man.back().sx - 82, ey = man.back().sy - 49;
        EXPECT(ex % 8 == 0 && std::abs(ex) <= 24);
        EXPECT(ey % 8 == 0 && std::abs(ey) <= 24);
    }
}

// GOCS v82: a walker's in-cell goals round-trip; a v81 image (the v82 / v83 tails
// cut) loads with none.
GOC_TEST(savestate_v82_lane_m1_lane_chain_ladder) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t lt = m1_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& mv = w->movement();
    mv.ensure_agent(lt);
    const auto& me = w->entities().all()[lt];
    EXPECT(mv.order_goto(lt, me.fine_col, me.fine_row));
    const std::vector<goc::core::MovementSystem::LaneGoal> lane =
        goc::core::MovementSystem::lane_route(10, 20, 70, 80);
    mv.set_lane(lt, lane);
    const std::string path = goctest::temp_fixture("goc_savestate_v82_m1");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    std::size_t img = 0, e81 = 0, e82 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
        if (name == "v81") e81 = end;
        if (name == "v82") e82 = end;
    }
    EXPECT(e82 > e81 + 4);   // the tail holds the goals
    {
        auto w2 = m1_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        std::size_t img2 = 0, f81 = 0, f82 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w2, &img2)) {
            if (name == "v81") f81 = end;
            if (name == "v82") f82 = end;
        }
        EXPECT_EQ(f82 - f81, e82 - e81);   // the same goals saved again
    }
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(img >= e81 && b.size() >= img - e81);
    if (img < e81 || b.size() < img - e81) return;
    b.resize(b.size() - (img - e81));
    EXPECT(goctest::downgrade_gocs_image(b, 81));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    auto w3 = m1_scene1();
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    std::size_t img3 = 0, g81 = 0, g82 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(*w3, &img3)) {
        if (name == "v81") g81 = end;
        if (name == "v82") g82 = end;
    }
    EXPECT_EQ(g82 - g81, 4u);   // an empty tail: no walker holds goals
    std::filesystem::remove(path);
}

// The torch's throw arm (flags bit2 clear, 0x4D3AB0) converts the
// dest with 0x402333 = 0x60B5C0, which moves a block-edge dest (x or y % 5 of 0 / 4) to the
// street across it; an interior dest (Scene1's businesses stand inside their blocks) returns the
// door scan 0x4065F0 = 0x6071E0, which leaves the point on the building's door point (gaps1to1
// r4 re-pin: the point was the dest itself, and 0x564060's arm would now walk him inside), and
// 0x4C5810 walks there. The recode stood off within three cells of the site (chase_target).
GOC_TEST(m1_torch_throw_walks_to_the_buildings_door) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const M1BizRun r = m1_business_run(OrderKind::TorchBusiness, 0, false);
    std::printf("  torch throw: site (%d,%d), point (%d,%d), last approach cell (%d,%d)\n",
                r.dest_c, r.dest_r, r.door_c, r.door_r, r.at_c, r.at_r);
    EXPECT(r.dest_c >= 0);
    EXPECT(r.ran);
    // 0x60B5C0's second 0x6071E0 moved the interior dest to its door point (gaps1to1 r4: was
    // EXPECT_EQ(point, dest)); the walk ends there.
    EXPECT(r.door_c != r.dest_c || r.door_r != r.dest_r);
    EXPECT_EQ(r.at_c, r.door_c);
    EXPECT_EQ(r.at_r, r.door_r);
    EXPECT(r.dest_c % 5 != 0 && r.dest_c % 5 != 4 && r.dest_r % 5 != 0 && r.dest_r % 5 != 4);
    // The walk ended on the building's door point (0x564060), beside it.
    EXPECT(std::max(std::abs(r.at_c - r.dest_c), std::abs(r.at_r - r.dest_r)) <= 2);
}

// !0x403F44 (= 0x4C6A10, police at the site) in the torch plant arm's arrival
// (0x4D3AB0 L89): with a police head stood on the site the arrival fails and the order ends
// without the man stepping in; without one he steps in (phase 3). The recode never tested it.
GOC_TEST(m1_torch_plant_fails_with_police_at_the_site) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const M1BizRun clear = m1_business_run(OrderKind::TorchBusiness, goc::core::kOrderAreaSmall,
                                           false, false, false);
    const M1BizRun watched = m1_business_run(OrderKind::TorchBusiness, goc::core::kOrderAreaSmall,
                                             false, false, true);
    std::printf("  clear: done %d end (%d,%d); watched: done %d end (%d,%d); site (%d,%d)\n",
                clear.order_done ? 1 : 0, clear.end_c, clear.end_r, watched.order_done ? 1 : 0,
                watched.end_c, watched.end_r, watched.dest_c, watched.dest_r);
    EXPECT(clear.ran && watched.ran);
    EXPECT(!clear.order_done);                         // went on to phase 3
    EXPECT_EQ(clear.end_c, clear.dest_c);              // stepped in
    EXPECT(watched.order_done);                        // failed and ended
    EXPECT(watched.end_c != watched.dest_c || watched.end_r != watched.dest_r);
}

// The intimidate exec's site arm (0x4D1200) walks to 0x607530's point
// and arrives by 0x609F40 && 0x4DD1B0 && !0x403F44. The recode stood within two cells.
GOC_TEST(m1_intimidate_site_walks_to_its_0x607530_door_point) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    m1_expect_door_run(m1_business_run(OrderKind::IntimidatePerson, 0, false), "intimidate site");
}

// 0x5D25A0 L48 and the pursuit heads call 0x563670 without 0x562990. The
// diagonal spans two cell boundaries. No copy or end-byte roll is involved.
GOC_TEST(ext_e_corner_cut_preserves_the_door_and_signed_diagonal) {
    using Mv = goc::core::MovementSystem;
    const auto k = Mv::cut_corners(72, 92, {{98, 92, 1, 0}, {98, 124, 0, 1}});
    EXPECT_EQ(k.size(), 3u);
    if (k.size() != 3) return;
    EXPECT(k[0].x == 90 && k[0].y == 92 && !k[0].cut);
    EXPECT(k[1].x == 98 && k[1].y == 100 && k[1].cut && k[1].gx == 1 && k[1].gy == 1);
    EXPECT(k[2].x == 98 && k[2].y == 124 && !k[2].cut);
    EXPECT_EQ(Mv::cut_corners(72, 92, k).size(), 3u);
}

GOC_TEST(ext_e_long_lane_preserves_goals_beyond_the_old_byte) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto i = m1_ai_lieutenant(*w);
    EXPECT(i != SIZE_MAX);
    if (i == SIZE_MAX) return;
    auto& mv = w->movement();
    mv.ensure_agent(i);
    const auto& me = w->entities().all()[i];
    EXPECT(mv.order_goto(i, me.fine_col, me.fine_row));
    std::vector<goc::core::MovementSystem::LaneGoal> lane(302);
    lane.back().cut = true;
    lane.back().sx = 65;
    lane.back().sy = 30;
    lane.back().gx = 1;
    lane.back().gy = -1;
    mv.set_lane(i, lane);
    const auto path = goctest::temp_fixture("goc_ext_e_long_lane");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto other = m1_scene1();
    EXPECT(other.has_value());
    if (!other) return;
    EXPECT(goc::core::load_world_state(*other, "Scene1", path));
    const auto saved = other->movement().lane_of(i);
    EXPECT_EQ(saved.size(), lane.size());
    if (!saved.empty()) EXPECT(saved.back().cut && saved.back().sx == 65 &&
                               saved.back().sy == 30 && saved.back().gy == -1);
    std::filesystem::remove(path);
}

GOC_TEST(ext_e_goalstep_snaps_once_and_pops_on_its_own_update) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto i = m1_ai_lieutenant(*w);
    EXPECT(i != SIZE_MAX);
    if (i == SIZE_MAX) return;
    auto& store = w->entities_mutable();
    auto& me = store.all_mutable()[i];
    auto& mv = w->movement();
    mv.ensure_agent(i);
    me.sub_x = 48;
    me.sub_y = 21;
    EXPECT(mv.order_goto(i, me.fine_col, me.fine_row));
    mv.set_lane(i, {{49, 37, 1, 0}, {49, 38, 0, 1}});
    mv.set_vt80_order_gate([](std::size_t) { return false; });
    M1ScriptRng rng;
    rng.v.assign(16, 1u);
    const auto step = [&] { EXPECT(mv.step_person(i, store, rng, 1)); };
    step();
    EXPECT(me.sub_x == 49 && me.sub_y == 37);   // zero sign snapped, no extra leg
    EXPECT_EQ(rng.i, 1u);   // stride only
    step();
    EXPECT(me.sub_x == 49 && me.sub_y == 37);   // pop first Walk, no stride
    EXPECT_EQ(rng.i, 2u);   // vt+0x80, another goal
    step();
    EXPECT_EQ(me.sub_y, 38);
    EXPECT_EQ(rng.i, 3u);
    EXPECT(!mv.goto_done(i));
    step();
    EXPECT(mv.goto_arrived(i));
    EXPECT_EQ(rng.i, 3u);   // 0x6F65C0: no goal left
}

GOC_TEST(ext_e_pos6_noncentral_hq_and_order_survive_a_save) {
    if (!m1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = m1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    const auto i = m1_ai_lieutenant(*w);
    EXPECT(i != SIZE_MAX);
    if (i == SIZE_MAX) return;
    auto& me = m1_people(*w)[i];
    auto& hq = const_cast<goc::core::GangDef&>(w->gangs()[static_cast<std::size_t>(me.gang)]);
    hq.hq_sub_x = 17;
    hq.hq_sub_y = 68;
    me.fine_col = static_cast<std::uint16_t>(hq.hq_col);
    me.fine_row = static_cast<std::uint16_t>(hq.hq_row);
    me.sub_x = 17;
    me.sub_y = 68;
    goc::core::Order point;
    int col = -1, row = -1;
    EXPECT(w->orders().gang_base_of(me, col, row, &point));
    EXPECT_EQ(col, hq.hq_col);
    EXPECT_EQ(row, hq.hq_row);
    EXPECT_EQ(point.dest_sub_x, 17);
    EXPECT_EQ(point.dest_sub_y, 68);
    point.kind = OrderKind::ReturnToBase;
    point.dest_col = me.fine_col;
    point.dest_row = me.fine_row;
    w->orders().clear(i);
    w->orders().assign(i, point);
    const auto path = goctest::temp_fixture("goc_ext_e_hq");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto other = m1_scene1();
    EXPECT(other.has_value());
    if (!other) return;
    EXPECT(goc::core::load_world_state(*other, "Scene1", path));
    const auto& got = other->gangs()[static_cast<std::size_t>(me.gang)];
    EXPECT_EQ(got.hq_sub_x, 17);
    EXPECT_EQ(got.hq_sub_y, 68);
    const auto* q = other->orders().queue(i);
    EXPECT(q && q->current() && q->current()->dest_sub_x == 17 && q->current()->dest_sub_y == 68);
    std::filesystem::remove(path);
}
