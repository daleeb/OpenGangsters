// (2026-11-21): the AI's recruiting - the specialist hire off +0x27C only
// and g2's week-1 list against capture C29.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool z2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> z2_scene1() {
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

int z2_env_int(const char* name, int def) {
#ifdef _MSC_VER
    char buf[16];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
    return def;
#else
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
#endif
}

// Q1's idle set-up (test_lane_q1.cpp q1_idle): the app's tables, week 24000, scenario byte
// 0, speed 4, the people bank.
std::optional<World> z2_idle_scene1(int burn) {
    auto w = z2_scene1();
    if (!w || !w->grid()) return std::nullopt;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    return w;
}

}  // namespace

// Probe (GOC_Z2_PROBE=1; GOC_Z2_BURN, default 0; GOC_Z2_WEEKS, default 3): C29's Scene1
// readings like for like. Each rival's +0x27C as it grows inside the week
// (the week tick, against C29's t / 30), then at each rollover its members and list. With
// GOC_SIM_LOG_FILE set the Recruit exec logs each listing ("recruit: gN listed").
GOC_TEST(z2_probe_recruit_lists_by_counter) {
    if (z2_env_int("GOC_Z2_PROBE", 0) == 0) { std::printf("  (skipped: GOC_Z2_PROBE unset)\n"); return; }
    if (!z2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = z2_idle_scene1(z2_env_int("GOC_Z2_BURN", 0));
    EXPECT(w.has_value());
    if (!w) return;
    const int weeks = z2_env_int("GOC_Z2_WEEKS", 3);
    int guard = 0;
    for (int wk = 0; wk <= weeks; ++wk) {
        std::array<std::size_t, 4> seen{};
        while (w->week() < static_cast<std::uint32_t>(wk) && ++guard < 400000) {
            w->advance(0.25);
            for (std::size_t g = 1; g <= 3; ++g) {
                const std::size_t n = w->recruit_list(g).size();
                if (n > seen[g] && w->week() + 1 == static_cast<std::uint32_t>(wk))
                    std::printf("  [wk %u t %llu/%u] g%zu list %zu\n", w->week(),
                                static_cast<unsigned long long>(w->week_progress_ticks()),
                                w->ticks_per_week(), g, n);
                seen[g] = n;
            }
        }
        const auto& all = w->entities().all();
        std::printf("  wk %u:", w->week());
        for (int g = 1; g <= 3; ++g) {
            int members = 0;
            for (const Entity& e : all)
                if (e.kind == EntityKind::Person && e.alive && e.gang == g) ++members;
            std::printf(" g%d mem %d strength %d list %zu;", g, members,
                        w->gang_list_strength(static_cast<std::size_t>(g)),
                        w->recruit_list(static_cast<std::size_t>(g)).size());
        }
        std::printf("\n");
    }
}

// Ext6C.07, 0x564850 at t30, solo_m.log L2226/2231. The two Recruit
// walks after the door scans. Each replay starts at the recorded draw
// state, independently of the generator used by an imported save.
GOC_TEST(z2_recruit_walk_pavement_and_draws) {
    if (!z2_install_present()) { std::printf("  (skipped: no install)\\n"); return; }
    auto w = z2_scene1();
    EXPECT(w && w->grid());
    if (!w || !w->grid()) return;
    const auto check = [&](int x, int y, int sx, int sy, int tx, int ty, int tsx, int tsy,
                           std::uint32_t seed, std::uint32_t end, std::size_t count,
                           int turn_x, int turn_y) {
        goc::core::Msvc1998Rng rng(seed);
        std::vector<goc::core::MovementSystem::WorldGoal> out;
        EXPECT(w->movement().route_goals(0, x, y, sx, sy, tx, ty, tsx, tsy, 0, out,
                                         nullptr, &rng, true));
        EXPECT_EQ(out.size(), count);
        if (out.size() < 2) return;
        EXPECT_EQ(out[1].x, turn_x);
        EXPECT_EQ(out[1].y, turn_y);
        EXPECT_EQ(out.back().x, tx * 96 + tsx);
        EXPECT_EQ(out.back().y, ty * 96 + tsy);
        std::uint64_t state = 0;
        EXPECT(rng.capture_state(state));
        EXPECT_EQ(state, static_cast<std::uint64_t>(end));
    };
    check(144, 82, 14, 58, 120, 107, 83, 25, 2441526292u, 3644359536u, 7,
          144 * 96 + 26, 80 * 96 + 74);
    check(80, 67, 90, 38, 112, 94, 25, 13, 3493225229u, 3236288661u, 4,
          80 * 96 + 69, 94 * 96 + 13);
}

// Two recordings of Ext6C from the same slot, at 0x46EE80. Both
// directions of the market move occurred with the same starting cash.
static void z2_first_market(const World& w, const Cell& front) {
    const auto* data = w.econ_state();
    EXPECT(data && front.biz_kind == 96 && data->records.size() > 96);
    if (!data || data->records.size() <= 96) return;
    EXPECT_EQ(data->records[96].city_capacity, 471);
    const auto& all = w.entities().all();
    EXPECT(front.runner_entity && front.runner_entity <= all.size());
    if (!front.runner_entity || front.runner_entity > all.size()) return;
    const auto& runner = all[front.runner_entity - 1];
    goc::core::BusinessContext c;
    c.kind = front.biz_kind;
    c.land_value = front.land_value;
    c.owner_slot = runner.gang;
    c.scale = front.biz_size;
    c.manager_pct = 80 + 20 * (int(runner.organisation) + runner.business) / 126;
    c.economy_strength = w.economy_strength();
    const auto check = [&](std::uint32_t in, std::uint32_t out, int capacity, int trend,
                           int delta, int net, int cash) {
        auto state = *data;
        goc::core::Msvc1998Rng rng(in);
        goc::core::weekly_capacity_drift(state, rng);
        std::uint64_t end = 0;
        EXPECT(rng.capture_state(end));
        EXPECT_EQ(end, out);
        const auto& r = state.records[96];
        EXPECT_EQ(r.city_capacity, capacity);
        EXPECT_EQ(int(r.cc_trend_state), trend);
        EXPECT_EQ(int(r.cc_last_delta), delta);
        const auto result = goc::core::Economy(state).evaluate(c);
        EXPECT_EQ(result.profit, net);
        EXPECT_EQ(w.gangs()[0].cash + result.profit - 130 - 3138, cash);
    };
    check(3166257871u, 1438737863u, 465, 9, 39, 840, 27572);
    check(3420471311u, 1409579783u, 477, 7, -26, 870, 27602);
}

// Ext6C, first two passes of the tram list between the police and the
// first van. All 64 trams enter the next cell on the second update.
static void z2_first_trams(World& w) {
    auto rail = w.rail();
    auto store = w.entities();
    EXPECT_EQ(rail.tram_count(), 64u);
    const auto run = [&](std::uint32_t in, std::uint32_t out, bool second) {
        goc::core::Msvc1998Rng rng(in);
        rail.step_trams(store, *w.grid(), 10, &rng);
        std::uint64_t end = 0;
        EXPECT(rng.capture_state(end));
        EXPECT_EQ(end, out);
        for (std::size_t k = 0; k < rail.tram_count(); ++k) {
            std::uint32_t idx = 0;
            bool vertical = false;
            int fixed = 0, lane = 0;
            const bool valid = rail.debug_tram_run(k, idx, vertical, fixed, lane);
            EXPECT(valid && idx < store.size());
            if (!valid || idx >= store.size()) continue;
            const auto along = [vertical](const Entity& e) {
                return vertical ? 96 * e.fine_row + e.sub_y : 96 * e.fine_col + e.sub_x;
            };
            const int dist = along(store.all()[idx]) - along(w.entities().all()[idx]);
            const bool extra = k == 17 || k == 19 || k == 24 || k == 44;
            EXPECT_EQ(std::abs(dist), second ? 60 + int(extra) : 30);
        }
    };
    run(1417945690u, 2415728282u, false);
    run(482682132u, 2419519892u, true);
}

// GOC_CAP6=3. Replay both Ext6C walks against the same moving fleet.
// Start each of the first four vehicle passes at the recorded state
// and use a second, uninterrupted city for the live crossing claims.
// Each recruiter takes his recorded 0x4CF0A0 entry states
// for the two pushes. The separate week replay uses no injected states.
static void z2_replay_recruit_dispatches(World& w, World& city_replay) {
    auto fleet = w.entities();
    std::vector<std::array<int, 2>> parked;
    auto traffic = w.traffic();
    auto rail = w.rail();
    goc::core::Msvc1998Rng city(357477698u);
    std::vector<std::uint32_t> garage_list;
    int vans = 0, cars = 0, garage = 0, active = 0;
    for (std::size_t k = 0; k < traffic.vehicle_count(); ++k) {
        if (traffic.car_is_gang(k)) {
            ++garage;
            garage_list.push_back(traffic.car_entity(k));
            const auto& car = fleet.all()[garage_list.back()];
            parked.push_back({car.fine_col, car.fine_row});
            active += traffic.car_mover(k).errand_present;
            continue;
        }
        if (traffic.car_is_police(k)) continue;
        const auto& e = fleet.all()[traffic.car_entity(k)];
        EXPECT_EQ(int(e.source_section), 14);
        if (e.raw_tag == 12) ++vans;
        if (e.raw_tag == 13) ++cars;
    }
    traffic.set_gang_step_order(garage_list);
    // 27 on the garages and the car saved on lieutenant 2619.
    EXPECT_EQ(garage, 28);
    EXPECT_EQ(active, 24);
    EXPECT_EQ(vans, 59);
    EXPECT_EQ(cars, 52);
    // Let the ordinary planner hand out the orders.
    for (int n = 0; n < 8 && w.week_progress_ticks() < 30; ++n) w.advance(0.03);
    EXPECT_EQ(w.week_progress_ticks(), 30u);
    auto& store = w.entities_mutable();
    auto& move = w.movement();
    auto& orders = w.orders();
    std::vector<std::size_t> walkers;
    for (std::size_t i = 0; i < store.size(); ++i) {
        const auto& m = store.all()[i];
        if (m.kind == EntityKind::Person && (m.id == 16230 || m.id == 16275)) walkers.push_back(i);
    }
    EXPECT_EQ(walkers.size(), 2u);
    std::array<int, 2> phases{};
    goc::core::Msvc1998Rng left(2337434321u), right(496354158u);
    // Keep the controlled route pushes, but take the crossing claims from
    // the live city. A free-running copy of the cars alone omits the draws
    // between traffic passes and leaves the lieutenant's car in its garage.
    move.set_traffic(&city_replay.traffic_mutable());
    orders.set_person_update(true);
    for (int t = 10; t <= 6100; t += 10) {
        if (t == 20) city.seed(1955743036u);
        if (t == 30) city.seed(2250135250u);
        if (t == 40) city.seed(963406355u);
        for (int n = 0; n < 8 && city_replay.week_progress_ticks() < static_cast<unsigned>(t); ++n)
            city_replay.advance(0.03);
        EXPECT_EQ(city_replay.week_progress_ticks(), static_cast<unsigned>(t));
        if (t <= 40) {
            traffic.tick(fleet, city, 10, &rail);
            // At the end of the car list, before the birds and people.
            constexpr std::uint32_t after[] = {3608311544u, 3355046999u, 377559825u, 897034079u};
            std::uint64_t state = 0;
            EXPECT(city.capture_state(state));
            EXPECT_EQ(state, after[t / 10 - 1]);
        }
        if (t == 10) {
            for (std::size_t k = 0; k < garage_list.size(); ++k) {
                const auto& car = fleet.all()[garage_list[k]];
                EXPECT_EQ(car.fine_col, parked[k][0]);
                EXPECT_EQ(car.fine_row, parked[k][1]);
            }
        }
        if (t < 40 || t % 20) continue;
        move.walk_pass_begin(store);
        for (const std::size_t i : walkers) {
            const auto& m = store.all()[i];
            const bool first = m.id == 16230;
            int& phase = phases[first ? 0 : 1];
            if (phase == 4) continue;
            auto& rng = first ? left : right;
            const int door = first ? 5300 : 5880;
            if (phase == 1 && move.goto_done(i)) rng.seed(first ? 919408344u : 1507201938u);
            orders.step_person(i, move, store, rng);
            const auto* q = orders.queue(i);
            const auto* job = q ? q->current() : nullptr;
            EXPECT(job && job->kind == goc::core::OrderKind::Recruit);
            if (!job) continue;
            const int next = job->phase();
            if (next == phase) move.step_person(i, store, rng, 10);
            EXPECT(!move.crossing_held(i));
            const int expected = t < door ? 1 : t < door + 200 ? 2 : t < door + 220 ? 3 : 4;
            EXPECT_EQ(next, expected);

            if (next != phase && next <= 2) {
                std::uint64_t end = 0;
                EXPECT(rng.capture_state(end));
                const auto out = next == 1 ? (first ? 28759155u : 1421584644u)
                                           : (first ? 3056751388u : 3838636534u);
                EXPECT_EQ(end, out);
            }
            phase = next;
            if (t == 240) {
                EXPECT_EQ(int(m.sub_x), first ? 14 : 90);
                EXPECT_EQ(int(m.sub_y), first ? 58 : 38);
            }
            if (t == door || t == door + 20) {
                EXPECT_EQ(int(m.fine_col), first ? 120 : 112);
                EXPECT_EQ(int(m.fine_row), first ? 107 : 94);
                EXPECT_EQ(int(m.sub_x), first ? (t == door ? 83 : 90) : 25);
                EXPECT_EQ(int(m.sub_y), first ? 25 : (t == door ? 13 : 7));
            }
            if (t == door + 200) {
                EXPECT_EQ(m.fine_col, job->dest_col);
                EXPECT_EQ(m.fine_row, job->dest_row);
                EXPECT_EQ(int(m.sub_x), 48);
                EXPECT_EQ(int(m.sub_y), 48);
            }
        }
        move.walk_pass_end();
    }
    move.set_traffic(&w.traffic_mutable());
    EXPECT_EQ(phases[0], 4);
    EXPECT_EQ(phases[1], 4);
}

// R5 CAP B. Replay the actual captured autosave. The seed by itself does
// not identify the layout or the four fronts. This is an opt-in diagnostic,
// independent of the installed save slots and of the Z2 scene probes.
GOC_TEST(ext5_captured_idle_city) {
    char path[2048]{};
#ifdef _MSC_VER
    std::size_t len = 0;
    if (getenv_s(&len, path, sizeof(path), "GOC_CAP_SAVE") != 0 || len == 0) return;
#else
    const auto* value = std::getenv("GOC_CAP_SAVE");
    if (!value) return;
    std::snprintf(path, sizeof(path), "%s", value);
#endif
    std::ifstream in(path, std::ios::binary);
    EXPECT(in.good());
    if (!in) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto data = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(data, secs);
    World w;
    const auto prepare = [&](World& game) {
        const bool loaded = game.load(secs, true);
        EXPECT(loaded && game.grid());
        if (!loaded || !game.grid()) return false;
        game.apply_retail_overlay();
        game.set_suspicion_table(suspicion_table_for_tests());
        wire_app_combat_tables(game);
        wire_app_chargen_table(game);
        wire_app_crime_table(game);
        wire_app_economics_table(game);
        wire_app_people_bank(game);
        game.set_ticks_per_week(24000);
        return true;
    };
    if (!prepare(w)) return;
    // CAP2. Read the saved opponents byte (section 25, city+0x25BD)
    // for the two replay modes. Keep the R5 diagnostic at Normal.
    const int cap6 = z2_env_int("GOC_CAP6", 0);
    const bool walk = cap6 == 2;
    // Same idle start as the short replay. Sample all four gangs at each
    // rollover and stop at the first outcome, as the original UI does.
    const bool campaign = cap6 == 4;
    if (cap6) {
        const auto settings = goc::data::peek_retail_save(secs).settings_blob;
        EXPECT(settings.has_value());
        if (!settings) return;
        w.set_opponents_ai((*settings)[0x15]);
        // Ext6B and Ext6C, CLOCK6 before Begin. The two saves have
        // different bird parts and vehicle lists, including nested cars.
        if (w.grid()->rng_seed() == 13081) EXPECT_EQ(w.debug_rng_state(), 1139946198u);
        if (w.grid()->rng_seed() == 32059) EXPECT_EQ(w.debug_rng_state(), 2206399474u);
        std::printf("C6 opponents %d\n", w.opponents_ai());
    } else {
        w.set_opponents_ai(1);
    }
    w.scheduler().set_speed_level(4);
    if (cap6 == 3) {
        EXPECT_EQ(w.grid()->rng_seed(), 32059u);
        auto city = std::make_unique<World>();
        if (!prepare(*city)) return;
        city->set_opponents_ai(w.opponents_ai());
        city->scheduler().set_speed_level(4);
        z2_replay_recruit_dispatches(w, *city);
        return;
    }
    // Trace just the first advance without consuming extra draws.
    // Compare with 0x712500, seeded by 0x7124F0.
    if (cap6) {
        std::printf("C6 seed %08x state %llx mode %d\n", unsigned(w.grid()->rng_seed()),
                    static_cast<unsigned long long>(w.debug_rng_state()), cap6);
        w.enable_draw_trace(true);
    }
    const auto& grid = *w.grid();
    EXPECT(w.gangs().size() >= 4u);
    if (w.gangs().size() < 4u) return;
    std::array<const Cell*, 4> hq{}, front{};
    for (std::size_t g = 0; g < 4; ++g) {
        const auto& gang = w.gangs()[g];
        hq[g] = grid.at(gang.hq_col, gang.hq_row);
        const auto* b = hq[g];
        if (b && b->premises)
            front[g] = grid.at(b->premises->tile_col, b->premises->tile_row);
        std::printf("CAP g%zu hq %d,%d front %d,%d cash %lld\n", g,
                    int(gang.hq_col), int(gang.hq_row), front[g] ? int(front[g]->fine_col) : -1,
                    front[g] ? int(front[g]->fine_row) : -1, static_cast<long long>(gang.cash));
    }
    EXPECT(hq[0] && front[0]);
    if (!hq[0] || !front[0]) return;
    std::array<int, 4> seen{-1, -1, -1, -1};
    auto show = [&] {
        std::printf("CAP week %u outcome %d cash %lld\n", w.week(), int(w.outcome()),
                    static_cast<long long>(w.gangs()[0].cash));
        if (campaign) {
            for (std::size_t g = 0; g < 4; ++g) {
                const auto& gang = w.gangs()[g];
                // Compare the task handler plants with original 0x6751F0
                // tallies. The separate recruit wave is outside this list.
                for (const auto& plant : w.debug_ai_week_plants(g)) {
                    const auto& o = plant.order;
                    std::printf("PLANT %u %zu %d %d %d %d %d %d\n", w.week(), g, int(o.kind),
                                int(plant.task), int(o.dest_col), int(o.dest_row), int(o.crew), o.area.count());
                }
                std::printf("CAMP w%u g%zu cash %lld members %d blocks %d active %d\n",
                            w.week(), g, static_cast<long long>(gang.cash), w.gang_list_strength(g),
                            int(grid.claimed_blocks(static_cast<int>(g))), int(gang.active));
                if (g < w.last_week().gang_ledgers.size()) {
                    const auto& l = w.last_week().gang_ledgers[g];
                    std::printf("CAMP ledger w%u g%zu legal %lld illegal %lld wages %lld expenses %lld funds %lld\n",
                                w.week(), g, static_cast<long long>(l.legal_income),
                                static_cast<long long>(l.illegal_income), static_cast<long long>(l.wages_paid),
                                static_cast<long long>(l.expense_total()), static_cast<long long>(gang.ledger.ai_budget));
                }
            }
            std::fflush(stdout);
        }
        const auto& roster = w.entities().all();
        const auto runner = front[0]->runner_entity;
        const auto* man = runner && runner <= roster.size() ? &roster[runner - 1] : nullptr;
        std::printf("CAP front c%u type %d class %d id %u gang %d profit %d lv %d\n",
                    w.week(), int(front[0]->type), man ? int(man->raw_tag) : -1,
                    man ? unsigned(man->id) : 0u, int(front[0]->runner_gang),
                    int(front[0]->biz_profit), int(front[0]->land_value));
        if (const auto* ec = w.econ_state(); cap6 && ec && front[0]->biz_kind < ec->records.size()) {
            // 0x46EE80, capacity before / after the rollover.
            const auto& r = ec->records[front[0]->biz_kind];
            std::printf("C6 market c%u kind %u CC %d NP %d\n", w.week(), unsigned(front[0]->biz_kind),
                        int(r.city_capacity), int(r.number_present));
        }
        if (!w.last_week().gang_ledgers.empty()) {
            const auto& l = w.last_week().gang_ledgers.front();
            std::printf("CAP ledger c%u legal %lld illegal %lld sales %lld wages %lld expenses %lld levy %lld\n",
                        w.week(), static_cast<long long>(l.legal_income),
                        static_cast<long long>(l.illegal_income), static_cast<long long>(l.sales_income),
                        static_cast<long long>(l.wages_paid), static_cast<long long>(l.expense_total()),
                        static_cast<long long>(l.levy_taken));
        }
    };
    show();
    // Compare the original rollover-out snapshot at 0x7041E0, before
    // 0x7669D0 runs the next planners and charges their purchases.
    const bool first_c = walk && w.grid()->rng_seed() == 32059;
    bool sampled_first = false;
    if (campaign || first_c) w.set_begin_instant_hook([&] {
        if (campaign) show();
        if (!first_c || w.week() != 1) return;
        sampled_first = true;
        // Ext6C.07, parity15 rollover-out. Repeat captures vary with the market.
        constexpr int cash[] = {27572, 37372, 18809, 38374};
        constexpr int funds[] = {12217, 17384, -531, 17478};
        constexpr int legal[] = {840, 1276, 786, 1004};
        constexpr int illegal[] = {-130, 9345, 8695, 14880};
        const auto& ledgers = w.last_week().gang_ledgers;
        EXPECT(ledgers.size() >= 4);
        for (std::size_t g = 0; g < 4 && g < ledgers.size(); ++g) {
            EXPECT_EQ(w.gangs()[g].cash, cash[g]);
            EXPECT_EQ(w.gangs()[g].ledger.ai_budget, funds[g]);
            EXPECT_EQ(ledgers[g].legal_income, legal[g]);
            EXPECT_EQ(ledgers[g].illegal_income, illegal[g]);
        }
    });
    std::vector<int> raid_phase;
    int guard = 0;
    if (walk && w.grid()->rng_seed() == 32059 && front[0]) {
        z2_first_market(w, *front[0]);
        z2_first_trams(w);
    }
    // As in SG4, advance can continue after the latch. This is diagnostic
    // only. Keep the first outcome visible, never add cash or revive a boss.
    bool latched = false;
    // Scene1 rival pair from 0x4D8950 and 0x4CF0A0. Sample Pos6
    // and the installed order, including the first change of destination.
    auto sample = [&] {
        const auto& v = w.entities().all();
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto& m = v[i];
            if ((m.id != 16230 && m.id != 16275) || !m.alive || m.kind != EntityKind::Person) continue;
            const auto* q = w.orders().queue(i);
            const auto* o = q ? q->current() : nullptr;
            if (w.grid()->rng_seed() == 32059 && w.week() == 0) {
                const auto t = w.week_progress_ticks();
                if (t == 30) EXPECT(o && o->phase() == 0);
                const bool first = m.id == 16230;
                const unsigned door = first ? 5300u : 5880u;
                if (t >= 40 && t <= door + 220) {
                    const int phase = t < door ? 1 : t < door + 200 ? 2 : t < door + 220 ? 3 : 4;
                    EXPECT(o && o->kind == goc::core::OrderKind::Recruit && o->phase() == phase);
                    EXPECT(!w.movement().crossing_held(i));
                    if (t == door || t >= door + 200) {
                        const bool inside = t != door;
                        EXPECT_EQ(int(m.fine_col), inside ? (first ? 121 : 112) : (first ? 120 : 112));
                        EXPECT_EQ(int(m.fine_row), first ? 107 : (inside ? 93 : 94));
                        EXPECT_EQ(int(m.sub_x), inside ? 48 : (first ? 83 : 25));
                        EXPECT_EQ(int(m.sub_y), inside ? 48 : (first ? 25 : 13));
                    }
                }
                if (t == 40 || t == 60) {
                    EXPECT(o && o->phase() == 1);
                    EXPECT_EQ(int(m.sub_y), t == 40 ? 48 : (m.id == 16230 ? 58 : 38));
                }
            }
            std::printf("C6 walk c%u t%llu g%d id%u class%d at %d,%d,%d,%d order %d ph%d to %d,%d\n",
                        w.week(), static_cast<unsigned long long>(w.week_progress_ticks()),
                        int(m.gang), unsigned(m.id), int(m.raw_tag), int(m.fine_col), int(m.fine_row),
                        int(m.sub_x), int(m.sub_y), o ? int(o->kind) : -1, o ? int(o->phase()) : -1,
                        o ? int(o->dest_col) : -1, o ? int(o->dest_row) : -1);
        }
    };
    // 0x4CF0A0. Sites and counts cannot identify the two
    // contested pairs. Record order on +27C before the week-end hire pass.
    std::vector<std::uint32_t> listed[4], g2_ids;
    const auto sample_lists = [&] {
        if (w.week() != 0) return;
        for (std::size_t gang = 0; gang < 4; ++gang) {
            const auto& ids = w.recruit_list(gang);
            while (listed[gang].size() < ids.size()) {
                const auto slot = listed[gang].size();
                const auto key = ids[slot];
                listed[gang].push_back(key);
                const auto& all = w.entities().all();
                EXPECT(key > 0 && key <= all.size());
                if (key == 0 || key > all.size()) continue;
                const auto& m = all[key - 1];
                if (gang == 2) g2_ids.push_back(m.id);
                std::printf("C6 listed c%u t%llu g%zu slot%zu id%u at %d,%d\n",
                            w.week(), static_cast<unsigned long long>(w.week_progress_ticks()),
                            gang, slot, unsigned(m.id), int(m.fine_col), int(m.fine_row));
            }
        }
    };
    if (walk) sample();
    while (w.week() < (walk ? 1u : 12u) && ++guard < 400000) {
        const auto last = w.week();
        w.advance(walk ? 0.03 : 0.25);
        if (cap6 && guard == 1) {
            const auto* d = w.draw_trace();
            EXPECT(d != nullptr);
            if (d) {
                std::printf("C6 first advance %zu draws\n", d->size());
                for (std::size_t i = 0; i < std::min<std::size_t>(d->size(), 32); ++i)
                    std::printf("C6 draw %zu actor%u sys%d value%u\n", i, unsigned((*d)[i].actor),
                                int((*d)[i].sys), unsigned((*d)[i].value));
            }
            w.enable_draw_trace(false);
        }
        if (walk) {
            sample();
            sample_lists();
        }
        for (std::size_t g = 1; g < 4; ++g) {
            const auto side = static_cast<int>(g);
            const int mask = (hq[0]->known_to(side) ? 1 : 0) | (front[0]->known_to(side) ? 2 : 0);
            if (mask == seen[g]) continue;
            seen[g] = mask;
            std::printf("CAP c%u t%llu g%zu known %d\n", w.week(),
                        static_cast<unsigned long long>(w.week_progress_ticks()), g, mask);
        }
        const auto& actors = w.entities().all();
        raid_phase.resize(actors.size(), -1);
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const auto& man = actors[i];
            if (man.kind != EntityKind::Person || !man.alive || man.gang < 1 || man.gang > 3)
                continue;
            const auto* q = w.orders().queue(i);
            const auto* o = q ? q->current() : nullptr;
            const int ph = o && o->kind == goc::core::OrderKind::Raid ? int(o->phase()) : -1;
            if (ph >= 0 && ph != raid_phase[i])
                std::printf("CAP raid c%u g%d id%u phase %d pos %d,%d target %d,%d\n",
                            w.week(), int(man.gang), unsigned(man.id), ph, int(man.fine_col),
                            int(man.fine_row), int(o->dest_col), int(o->dest_row));
            raid_phase[i] = ph;
        }
        const bool ended = w.outcome() != goc::core::Outcome::None;
        if (!campaign && (w.week() != last || (ended && !latched))) show();
        if (campaign && ended) break;
        if (ended && !latched) std::puts("CAP outcome latched. Later ticks are diagnostic only.");
        latched = latched || ended;
    }
    if (campaign || first_c) w.set_begin_instant_hook({});
    if (first_c) EXPECT(sampled_first);
    if (walk) {
        if (w.grid()->rng_seed() == 32059) {
            // CAP2 Ext6C, original solo_g.log. Both contested pairs.
            const std::vector<std::uint32_t> expected{18756,18755,18741,18740,18716,
                                                       18715,18708,18707,18719,18718};
            EXPECT(g2_ids == expected);
            const auto& roster = w.entities().all();
            std::vector<std::uint32_t> retained;
            for (const auto key : listed[2])
                if (key && key <= roster.size() && roster[key - 1].gang == 2)
                    retained.push_back(roster[key - 1].id);
            EXPECT(retained == std::vector<std::uint32_t>(expected.begin(), expected.begin() + 5));
            EXPECT_EQ(w.gangs()[0].cash, 27572);
            EXPECT(!w.last_week().gang_ledgers.empty());
            if (!w.last_week().gang_ledgers.empty()) {
                const auto& l = w.last_week().gang_ledgers.front();
                EXPECT_EQ(l.legal_income, 840);
                EXPECT_EQ(l.illegal_income, -130);
            }
        }
        const auto& all = w.entities().all();
        for (std::size_t gang = 1; gang < 4; ++gang) {
            std::printf("C6 retained c%u g%zu", w.week(), gang);
            for (const auto key : listed[gang]) {
                if (key && key <= all.size() && all[key - 1].gang == static_cast<int>(gang))
                    std::printf(" %u", unsigned(all[key - 1].id));
            }
            std::puts("");
        }
    }
    EXPECT(guard < 400000);
}

namespace {

bool z2_on_reserve(const World& w, std::uint32_t i1) {
    const auto& r = w.reserve_list();
    return std::find(r.begin(), r.end(), i1) != r.end();
}

// The first free, live reserve man of `tag` on the map (index + 1), or 0.
std::uint32_t z2_free_reserve_man(const World& w, std::uint8_t tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang < 0 && e.raw_tag == tag &&
            e.on_map() && z2_on_reserve(w, static_cast<std::uint32_t>(i + 1)))
            return static_cast<std::uint32_t>(i + 1);
    }
    return 0;
}

}  // namespace

// Retail's Recruit Lawyer 0x676D60 walks only the gang's
// +0x27C list for a tag 27 (the list walk @0x676DE8-@0x676ECA); with none listed it
// goes to the latch +0x49 and the kind-15 batch over the marked blocks (@0x677120). The
// recode's reduction also hired a free lawyer standing on a site the gang knows (P3, 5c8690e7).
GOC_TEST(z2_ai_lawyer_hire_takes_no_free_man_off_a_known_site) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();   // the supply staffs the sites from the reserve
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g) && e.raw_tag == 27)
            e.alive = false;
    w->debug_set_gang_cash(g, 10000000);   // affordable
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    std::vector<std::size_t> free_lawyers;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.raw_tag != 27 ||
            !e.on_map() || !z2_on_reserve(*w, static_cast<std::uint32_t>(i + 1)))
            continue;
        goc::core::reveal_cell_to_gang(*grid, e.fine_col, e.fine_row, static_cast<int>(g));
        free_lawyers.push_back(i);
    }
    EXPECT(!free_lawyers.empty());
    EXPECT(w->recruit_list(g).empty());
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  %zu free lawyers on known sites; slot after the task #%u\n", free_lawyers.size(),
                w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
    for (const std::size_t i : free_lawyers) EXPECT_EQ(all[i].gang, -1);
}

// Nor does 0x676D60 seat a tag 27 of the gang's own who is not in the slot (the
// recode's member loop): the slot +0x48C is filled only off +0x27C.
GOC_TEST(z2_ai_lawyer_slot_is_not_refilled_from_the_gang) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    const auto& all = w->entities().all();
    const std::uint32_t l1 = gd.attorney_index1;
    EXPECT(l1 != 0 && l1 <= all.size());
    if (l1 == 0 || l1 > all.size()) return;
    EXPECT_EQ(all[l1 - 1].gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(all[l1 - 1].raw_tag), 27);
    gd.attorney_index1 = 0;   // the slot empties; the man stays a member
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  set-up lawyer #%u, slot after the task #%u\n", l1, w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
}

// The man off +0x27C goes through the register 0x6D8D10 (0x676D60 L220 /
// 0x6768D0 @0x676BAC.., thunk 0x4059C0), which sets him down at the HQ +0x2D0 (L28), and
// Recruit Accountant 0x6768D0 takes the first tag 26 on the list with no money test (the walk
// @0x67695C-@0x6769EC compares the tag only; the hit arm @0x676BAC goes straight to the
// release / register), where Recruit Lawyer gates on its two clauses (0x676D60 L107).
GOC_TEST(z2_ai_specialist_hire_takes_the_listed_man_through_the_register) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    EXPECT(gd.hq_col >= 0 && gd.hq_row >= 0);
    // The lawyer: affordable, one listed.
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    const std::uint32_t law = z2_free_reserve_man(*w, 27);
    EXPECT(law != 0);
    if (law == 0) return;
    w->debug_list_recruit(g, law);
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    const Entity& L = all[law - 1];
    std::printf("  lawyer #%u: slot #%u, gang %d at (%u,%u), HQ (%d,%d)\n", law,
                w->gangs()[g].attorney_index1, L.gang, L.fine_col, L.fine_row, gd.hq_col,
                gd.hq_row);
    EXPECT_EQ(w->gangs()[g].attorney_index1, law);
    EXPECT_EQ(L.gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(L.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(L.fine_row), gd.hq_row);
    EXPECT(std::find(w->recruit_list(g).begin(), w->recruit_list(g).end(), law) ==
           w->recruit_list(g).end());
    // The accountant: no money at all (neither clause of 0x676D60 L107 would hold), one listed.
    if (gd.accountant_index1 != 0 && gd.accountant_index1 <= all.size())
        all[gd.accountant_index1 - 1].alive = false;
    gd.accountant_index1 = 0;
    const std::uint32_t acc = z2_free_reserve_man(*w, 26);
    EXPECT(acc != 0);
    if (acc == 0) return;
    w->debug_list_recruit(g, acc);
    w->debug_set_gang_cash(g, 0);
    w->debug_ai_recruit_specialist(g, 26);
    std::printf("  accountant #%u at cash 0: slot #%u, gang %d\n", acc,
                w->gangs()[g].accountant_index1, all[acc - 1].gang);
    EXPECT_EQ(w->gangs()[g].accountant_index1, acc);
    EXPECT_EQ(all[acc - 1].gang, static_cast<int>(g));
}
