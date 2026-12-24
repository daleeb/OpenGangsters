// pins: the command log + replay (game/command_log.h) —
// every SimCommand recorded with its tick, the log file round trip, and a
// replay of a recorded session (variable frame pacing, live commands)
// reproducing the sim's state hash on a fresh world.
#include <cstdlib>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

#include "core/sim/world.h"
#include "core/map/territory_planes.h"
#include "core/sim/save_state.h"
#include "data/codec/dat_codec.h"
#include "game/command_log.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::CmdId;
using goc::game::CommandLog;
using goc::game::CommandRecord;
using goc::game::SimCommands;

namespace {

std::optional<goc::core::World> cl_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t first_member(const goc::core::World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == gang && all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

}  // namespace

// The log records each command once, with the tick it ran at and the id
// it FIRED (set_paused -> Pause / Unpause), whatever the result.
GOC_TEST(command_log_records_tick_id_payload) {
    goc::core::World w;
    SimCommands sc(w);
    CommandLog log;
    sc.set_log(&log);
    sc.set_paused({true});
    sc.set_paused({false});
    sc.set_speed({2});
    sc.plan_remove({7, 3});   // refuses (no gang 7) — still recorded
    sc.begin_working_week();
    const auto& r = log.records();
    EXPECT_EQ(r.size(), static_cast<std::size_t>(5));
    if (r.size() != 5) return;
    EXPECT(r[0].id == CmdId::Pause);
    EXPECT(r[1].id == CmdId::Unpause);
    EXPECT(r[2].id == CmdId::SetSpeed);
    EXPECT(r[3].id == CmdId::PlanRemove);
    EXPECT(r[4].id == CmdId::BeginWeek);
    EXPECT_EQ(std::get<goc::game::SetSpeedCmd>(r[2].payload).level, 2);
    EXPECT_EQ(std::get<goc::game::PlanRemoveCmd>(r[3].payload).entry, 3u);
    EXPECT(std::holds_alternative<std::monostate>(r[4].payload));
    for (const CommandRecord& rec : r) EXPECT_EQ(rec.tick, w.sim_ticks());
    // Detached: nothing more is recorded.
    sc.set_log(nullptr);
    sc.set_speed({0});
    EXPECT_EQ(log.records().size(), static_cast<std::size_t>(5));
}

// The file round trip keeps every field (an order with an area bitmap, a
// string payload, the start hash); a truncated or foreign buffer refuses.
GOC_TEST(command_log_file_round_trip) {
    CommandLog log;
    log.start_hash = 0x1122334455667788ull;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Patrol;
    o.dest_col = 41;
    o.dest_row = 17;
    o.target_index1 = 9;
    o.money = -250;
    o.crew = 3;
    o.area.resize(40, 32);
    o.area.set(5, 6);
    log.stage(120, goc::game::IssueOrderCmd{1, 22, o});
    log.commit(CmdId::IssueOrder);
    log.stage(121, goc::game::SetHumanGangNameCmd{"The Untouchables"});
    log.commit(CmdId::SetHumanGangName);
    log.stage(400, goc::game::ResourceCmd{12, 3, 1500});
    log.commit(CmdId::BuyWeapon);
    log.stage(400, std::monostate{});
    log.commit(CmdId::BeginWeek);
    const std::vector<std::uint8_t> bytes = goc::game::serialize(log);
    CommandLog back;
    EXPECT(goc::game::deserialize(bytes, back));
    EXPECT_EQ(back.start_hash, log.start_hash);
    EXPECT_EQ(back.records().size(), static_cast<std::size_t>(4));
    if (back.records().size() != 4) return;
    const auto& io = std::get<goc::game::IssueOrderCmd>(back.records()[0].payload);
    EXPECT_EQ(back.records()[0].tick, 120u);
    EXPECT_EQ(io.unit, 22u);
    EXPECT(io.order.kind == goc::core::OrderKind::Patrol);
    EXPECT_EQ(io.order.dest_col, 41);
    EXPECT_EQ(io.order.money, -250);
    EXPECT_EQ(io.order.crew, 3);
    EXPECT(io.order.area.test(5, 6));
    EXPECT(!io.order.area.test(6, 5));
    EXPECT(std::get<goc::game::SetHumanGangNameCmd>(back.records()[1].payload)
               .name == "The Untouchables");
    EXPECT_EQ(std::get<goc::game::ResourceCmd>(back.records()[2].payload).price,
              1500);
    EXPECT(back.records()[3].id == CmdId::BeginWeek);
    // Truncated / foreign buffers refuse and leave `out` alone.
    std::vector<std::uint8_t> cut(bytes.begin(), bytes.end() - 3);
    CommandLog none;
    EXPECT(!goc::game::deserialize(cut, none));
    EXPECT(none.records().empty());
    std::vector<std::uint8_t> foreign = bytes;
    foreign[0] = 'X';
    EXPECT(!goc::game::deserialize(foreign, none));
}

// The replay contract: a session recorded under uneven frame pacing (multi-
// tick pumps, a pause, a speed change, live orders) replays one tick per
// pump on a fresh Scene1 world to the SAME state hash at the same tick.
GOC_TEST(command_log_replay_reproduces_the_session) {
    auto a = cl_scene1();
    auto b = cl_scene1();
    if (!a || !b) {
        std::printf("  (no install - skip)\n");
        return;
    }
    SimCommands sa(*a);
    CommandLog log;
    log.start_hash = goc::game::replay_state_hash(*a);
    sa.set_log(&log);
    const int h = goc::game::human_gang_idx(*a);
    const std::size_t u = h >= 0 ? first_member(*a, h, 29) : SIZE_MAX;
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const double pace[] = {0.05, 0.11, 0.023, 0.2, 0.07};
    for (int fr = 0; fr < 240; ++fr) {
        a->advance(pace[fr % 5]);
        if (fr == 10) sa.set_speed({2});
        if (fr == 30 || fr == 150) {
            goc::core::Order o;
            o.kind = goc::core::OrderKind::GoTo;
            const auto& e = a->entities().all()[u];
            o.dest_col = static_cast<std::uint16_t>(e.fine_col + 6);
            o.dest_row = static_cast<std::uint16_t>(e.fine_row + 2);
            sa.issue_order({static_cast<std::uint32_t>(h),
                            static_cast<std::uint32_t>(u), o});
        }
        if (fr == 60) sa.set_paused({true});
        if (fr == 64) sa.set_paused({false});
        if (fr == 90) sa.cheat_cash({static_cast<std::uint32_t>(h), 5000});
        if (fr == 200) sa.stop_unit({static_cast<std::uint32_t>(h),
                                     static_cast<std::uint32_t>(u)});
    }
    const std::uint64_t end = a->sim_ticks();
    EXPECT(end > 0);
    EXPECT_EQ(log.records().size(), static_cast<std::size_t>(7));
    // Through the file, as a bug-repro log would travel.
    CommandLog file;
    EXPECT(goc::game::deserialize(goc::game::serialize(log), file));
    SimCommands sb(*b);
    const goc::game::ReplayResult rr = goc::game::replay(*b, sb, file, end);
    EXPECT(rr.ok);
    if (!rr.ok) std::printf("  replay: %s\n", rr.error.c_str());
    EXPECT_EQ(rr.applied, static_cast<std::size_t>(7));
    EXPECT_EQ(b->sim_ticks(), end);
    EXPECT(goc::game::replay_state_hash(*b) == goc::game::replay_state_hash(*a));
    // A different start refuses up front (the start-hash key).
    auto c = cl_scene1();
    SimCommands scc(*c);
    c->advance(1.0);
    EXPECT(!goc::game::replay(*c, scc, file, end).ok);
}

namespace {

// . The two peers own separate Worlds. Only the ordered command stream
// crosses between them. Use the same simulation sections as replay_state_hash.
using goc::core::World;

std::string first_difference(const World& a, const World& b) {
    if (a.sim_ticks() != b.sim_ticks()) return "tick";
    if (a.week() != b.week()) return "week";
    if (a.planning() != b.planning()) return "phase";
    const auto left = goc::core::debug_save_section_hashes(a);
    const auto right = goc::core::debug_save_section_hashes(b);
    if (left.size() != right.size()) return "section count";
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].first != right[i].first) return "section order";
        if (left[i].first != "hdr_meta" && left[i].second != right[i].second)
            return left[i].first;
    }
    return {};
}

// Controlled survival fixture. Leave the other two gangs under AI control.
// No state corrections, reloads or cash injections once the run has begun.
bool prepare_pair_member(World& w) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    if (gangs.size() != 4 || !gangs[0].active || !gangs[1].active) return false;
    for (std::size_t i = 0; i < gangs.size(); ++i) {
        gangs[i].human = i < 2;
        if (gangs[i].human) gangs[i].cash = 1000000;
        gangs[i].stance.fill(goc::core::kStancePeace);
        gangs[i].pending_stance.fill(goc::core::kStancePeace);
    }
    w.set_planning_enabled(true);
    w.enter_planning();
    return true;
}

// At speed level 4 each executed tick advances the scaled clock by ten.
// A takes single ticks, B uses uneven batches, clipped at command boundaries.
bool pump_to(World& w, std::uint64_t target, bool batch) {
    constexpr int sizes[] = {7, 3, 8, 2, 5};
    int frame = 0;
    while (w.sim_ticks() < target) {
        const int left = static_cast<int>((target - w.sim_ticks()) / 10);
        int budget = batch ? sizes[frame++ % 5] : 1;
        if (budget > left) budget = left;
        if (budget == 0 || w.advance(w.scheduler().tick_seconds() * (budget + 0.00001)) <= 0)
            return false;
    }
    return w.sim_ticks() == target;
}

bool run_two_peers(World& a, World& b, unsigned weeks) {
    if (!prepare_pair_member(a) || !prepare_pair_member(b)) return false;
    SimCommands host(a), remote(b);
    CommandLog out;
    host.set_log(&out);
    unsigned commands = 0, checks = 0;
    // Keep the stopwatch out of the simulation. Timings are diagnostic only:
    // a busy test machine can change these substantially even for the same week.
    using Clock = std::chrono::steady_clock;
    const auto seconds_since = [](Clock::time_point t) {
        return std::chrono::duration<double>(Clock::now() - t).count();
    };
    double hash_seconds = 0;
    const auto compare = [&](const char* phase) {
        const auto before = Clock::now();
        const auto diff = first_difference(a, b);
        hash_seconds += seconds_since(before);
        ++checks;
        if (diff.empty()) return true;
        std::printf("  MP15 Scene1 seed=0x12345678 week=%u tick=%llu/%llu %s "
                    "after command #%u first difference: %s\n", a.week(),
                    static_cast<unsigned long long>(a.sim_ticks()),
                    static_cast<unsigned long long>(b.sim_ticks()), phase, commands, diff.c_str());
        return false;
    };
    const auto deliver = [&]() {
        CommandLog in;
        if (!goc::game::deserialize(goc::game::serialize(out), in) ||
            in.records().size() != out.records().size() || in.records().empty()) return false;
        for (const auto& r : in.records()) {
            ++commands;
            if (r.tick != b.sim_ticks() || !goc::game::apply_record(remote, r).ok) {
                std::printf("  MP15 rejected command #%u id=%u week=%u\n",
                            commands, static_cast<unsigned>(r.id), b.week());
                return false;
            }
        }
        out.clear();
        return true;
    };
    if (!compare("start")) return false;
    const auto start = a.week();
    for (unsigned n = 0; n < weeks; ++n) {
        const auto began = Clock::now();
        hash_seconds = 0;
        a.reset_tick_profile();
        b.reset_tick_profile();
        const auto t = a.sim_ticks();
        const auto span = a.ticks_per_week();
        if (!a.planning() || !b.planning() || span != 24000) return false;
        for (unsigned g = 0; g < 2; ++g) {
            // The player chooses a member from their own copy of the city.
            const World& local = g == 0 ? a : b;
            auto unit = first_member(local, g, 28);
            if (unit == SIZE_MAX) unit = first_member(local, g, 29);
            if (!local.gangs()[g].active || unit == SIZE_MAX) {
                std::printf("  MP15 no crew for gang %u week %u\n", g, n);
                return false;
            }
            goc::core::Order o;
            o.kind = (n + g) % 2 ? goc::core::OrderKind::Patrol : goc::core::OrderKind::Explore;
            o.dest_col = static_cast<std::uint16_t>(local.gangs()[g].hq_col);
            o.dest_row = static_cast<std::uint16_t>(local.gangs()[g].hq_row);
            const auto result = host.issue_order({g, static_cast<std::uint32_t>(unit), o});
            if (!result.ok || a.week_plan(g).empty()) {
                std::printf("  MP15 plan refused gang=%u week=%u reason=%d\n", g, n, result.refusal);
                return false;
            }
        }
        if (!deliver() || !compare("planning")) return false;
        if (!host.begin_working_week().ok || !host.set_speed({4}).ok ||
            !deliver() || !compare("commit")) return false;
        const double planning_seconds = seconds_since(began) - hash_seconds;
        for (unsigned half = 1; half <= 2; ++half) {
            const auto target = t + span * half / 2;
            if (!pump_to(a, target, false) || !pump_to(b, target, true)) {
                std::printf("  MP15 clock stalled or overshot at week=%u half=%u\n", n, half);
                return false;
            }
            if (!compare(half == 1 ? "midweek" : "rollover")) return false;
        }
        if (a.week() != start + n + 1 || !a.planning() || !b.planning()) {
            std::printf("  MP15 stopped after %u weeks, outcome=%d\n", n + 1, static_cast<int>(a.outcome()));
            return false;
        }
        {
            const auto& p = a.tick_profile();
            const auto& q = b.tick_profile();
            std::printf("  MP15 week=%u seconds total=%.3f hash=%.3f plan=%.3f "
                        "movement=%.3f alerts=%.3f orders=%.3f traffic=%.3f civilians=%.3f "
                        "entities=%zu\n", n + 1, seconds_since(began), hash_seconds, planning_seconds,
                        p.movement + q.movement, p.alerts + q.alerts, p.orders + q.orders,
                        p.traffic + q.traffic, p.civilians + q.civilians, a.entities().size());
        }
        if (n == 0 || (n + 1) % 10 == 0 || n + 1 == weeks) {
            std::printf("  MP15 matched %u week%s, %llu scaled ticks, %u commands, %u comparisons\n",
                        n + 1, n == 0 ? "" : "s", static_cast<unsigned long long>(a.sim_ticks()), commands, checks);
            std::fflush(stdout);
        }
    }
    // Negative control: an extra RNG draw must be observable.
    b.debug_burn_rng(1);
    const auto drift = first_difference(a, b);
    std::printf("  MP15 deliberate extra RNG draw: %s\n", drift.c_str());
    return !drift.empty() && commands == weeks * 4;
}
}  // namespace

GOC_TEST(command_log_mp15_two_player_lockstep) {
    if (!fs::exists(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat")) {
        std::printf("  (no install - skip)\n");
        return;
    }
    auto a = cl_scene1();
    auto b = cl_scene1();
    char flag[16]{};
    std::size_t len = 0;
    const bool soak = getenv_s(&len, flag, sizeof(flag), "GOC_SOAK") == 0 && flag[0] == '1';
    EXPECT(a && b && run_two_peers(*a, *b, soak ? 100u : 1u));
}

// ---- seats and views ------------------------------------------------
namespace {

bool prepare_seats(World& w, std::uint8_t mask, int local) {
    if (w.gangs().size() != 4 || !w.set_human_gangs(mask)) return false;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        if (gangs[g].human) w.debug_set_gang_cash(g, 1000000);
        gangs[g].stance.fill(goc::core::kStancePeace);
        gangs[g].pending_stance.fill(goc::core::kStancePeace);
    }
    for (std::size_t g = 0; g < gangs.size(); ++g) {   // Scene1 lists nobody: one recruit each
        if (!gangs[g].human) continue;
        const auto man = w.debug_mint_free_person(29);
        if (man == SIZE_MAX) return false;
        w.debug_list_recruit(g, static_cast<std::uint32_t>(man + 1));
    }
    w.set_local_gang(local);
    w.set_planning_enabled(true);
    w.enter_planning();
    return w.local_gang() == local;
}

CommandRecord record(const World& w, CmdId id, goc::game::CmdPayload p) {
    CommandRecord r;
    r.tick = w.sim_ticks();
    r.id = id;
    r.payload = std::move(p);
    return r;
}

// What one player looks at while the others play: his own pages, inbox and mutes. None of it may
// reach the shared state.
void browse(World& w, SimCommands& sc, unsigned n) {
    const int g = w.local_gang();
    const goc::game::WorldQueries q(w, nullptr, nullptr);
    std::size_t sink = goc::game::gang_roster(w, 8).size() + w.human_listed(g).size() +
                       w.news_law_lines().size() + w.news_crime_lines().size() +
                       w.news_death_lines().size();
    for (const auto& s : w.spy_patrol().spies())
        for (std::size_t t = 0; t < 5; ++t)
            sink += static_cast<std::size_t>(w.snitch_price(s.entity_index, t, static_cast<std::size_t>(g)));
    goc::core::rebuild_territory_planes(*w.grid(), g);
    if (n % 2 == 0 || g == 1) sink += sc.take_telegrams().size();
    if (g == 1) (void)w.toggle_gen_mute(n % 6);
    (void)w.take_street_look_barks();
    (void)sink;
}

struct Peer {
    World* w;
    SimCommands sc;
    explicit Peer(World& world) : w(&world), sc(world) {}
};

// Two PCs, each with its own view (`seat`), and a host that only orders the stream. Each player
// builds commands from his own copy; both PCs then apply the same stream through the seat check.
bool run_two_seats(World& a, World& b, int seat_a, int seat_b, unsigned weeks) {
    const auto mask = static_cast<std::uint8_t>((1u << seat_a) | (1u << seat_b));
    if (!prepare_seats(a, mask, seat_a) || !prepare_seats(b, mask, seat_b)) return false;
    Peer pa(a), pb(b);
    unsigned refused = 0, hired = 0, applied = 0;
    unsigned played[2] = {0, 0};
    // Both players bid for this shop in the first week: one site, one owner, the same on both PCs.
    std::size_t shop = SIZE_MAX;
    long best = 0;
    for (std::size_t i = 0; i < a.grid()->cells().size(); ++i) {
        const auto& c = a.grid()->cells()[i];
        if (c.type != 6 || c.runner_gang >= 0 || c.master_col != 0xFFFF || c.vacant) continue;
        const auto off = [&](int seat) {
            const auto& g = a.gangs()[static_cast<std::size_t>(seat)];
            return std::labs(long{c.fine_col} - g.hq_col) + std::labs(long{c.fine_row} - g.hq_row);
        };
        const long d = (std::max)(off(seat_a), off(seat_b));
        if (shop == SIZE_MAX || d < best) { shop = i; best = d; }
    }
    if (shop == SIZE_MAX) return false;
    const auto same = [&](const char* phase) {
        const auto diff = first_difference(a, b);
        if (!diff.empty())
            std::printf("  MP15 seats week=%u %s first difference: %s\n", a.week(), phase, diff.c_str());
        return diff.empty();
    };
    const auto send = [&](int seat, const CommandRecord& r, bool want) {
        const auto ra = goc::game::apply_seat_record(pa.sc, a, seat, r);
        const auto rb = goc::game::apply_seat_record(pb.sc, b, seat, r);
        ++applied;
        if (ra.ok != rb.ok || ra.refusal != rb.refusal || (want && !ra.ok)) {
            std::printf("  MP15 seats week=%u seat=%d id=%u ok=%d/%d refusal=%d/%d result=%d\n", a.week(),
                        seat, static_cast<unsigned>(r.id), ra.ok, rb.ok, ra.refusal, rb.refusal,
                        static_cast<int>(a.outcome_for(seat)));
            return false;
        }
        return true;
    };
    if (!same("start")) return false;
    const auto span = a.ticks_per_week();
    for (unsigned n = 0; n < weeks; ++n) {
        if (a.outcome() != goc::core::Outcome::None) {
            std::printf("  MP15 seats %d/%d match over after %u weeks, results %d/%d\n", seat_a, seat_b, n,
                        static_cast<int>(a.outcome_for(seat_a)), static_cast<int>(a.outcome_for(seat_b)));
            return a.outcome() == b.outcome() && hired > 0;
        }
        const auto t = a.sim_ticks();
        browse(a, pa.sc, n);
        browse(b, pb.sc, n + 1);
        for (const int seat : {seat_a, seat_b}) {
            const World& mine = seat == seat_a ? a : b;
            const int other = seat == seat_a ? seat_b : seat_a;
            const auto g = static_cast<std::uint32_t>(seat);
            if (mine.seat_out(seat)) {   // beaten: both PCs refuse him and the match goes on
                const auto before = goc::game::replay_state_hash(a);
                const auto r = record(mine, CmdId::SetStance,
                                      goc::game::SetStanceCmd{g, static_cast<std::uint32_t>(other),
                                                              goc::core::kStancePeace});
                if (goc::game::seat_may_issue(a, seat, r) || !send(seat, r, false) ||
                    goc::game::replay_state_hash(a) != before) return false;
                ++refused;
                continue;
            }
            ++played[seat == seat_a ? 0 : 1];
            auto unit = first_member(mine, seat, 28);
            if (unit == SIZE_MAX) unit = first_member(mine, seat, 29);
            auto theirs = first_member(mine, other, 28);
            if (theirs == SIZE_MAX) theirs = first_member(mine, other, 29);
            if (unit == SIZE_MAX) return false;
            goc::core::Order o;
            o.kind = (n + g) % 2 ? goc::core::OrderKind::Patrol : goc::core::OrderKind::Explore;
            o.dest_col = static_cast<std::uint16_t>(mine.gangs()[g].hq_col);
            o.dest_row = static_cast<std::uint16_t>(mine.gangs()[g].hq_row);
            const auto u = static_cast<std::uint32_t>(unit), v = static_cast<std::uint32_t>(theirs);
            if (!send(seat, record(mine, CmdId::IssueOrder, goc::game::IssueOrderCmd{g, u, o}), true) ||
                !send(seat, record(mine, CmdId::PayGangster, goc::game::SetPayCmd{u, 200 + static_cast<int>(n)}), true) ||
                !send(seat, record(mine, CmdId::SetStance,
                                   goc::game::SetStanceCmd{g, static_cast<std::uint32_t>(other),
                                                           goc::core::kStancePeace}), true))
                return false;
            // The rival's man, from this seat: refused on both PCs, nothing changes.
            const auto before = goc::game::replay_state_hash(a);
            if (theirs != SIZE_MAX) {
                if (!send(seat, record(mine, CmdId::IssueOrder, goc::game::IssueOrderCmd{g, v, o}), false) ||
                    !send(seat, record(mine, CmdId::Dismiss, goc::game::DismissCmd{v}), false) ||
                    goc::game::replay_state_hash(a) != before) return false;
                refused += 2;
            }
            // Each arms his own man, and neither can spend through the other's.
            const auto cash = a.gangs()[g].cash;
            const goc::game::ResourceCmd gun{u, 4, World::res_weapon_price(4)};
            if (n < 2 && (!send(seat, record(mine, CmdId::BuyWeapon, gun), true) ||
                          a.gangs()[g].cash != cash - gun.price)) return false;
            if (n < 2 && theirs != SIZE_MAX) {
                const auto held = goc::game::replay_state_hash(a);
                if (!send(seat, record(mine, CmdId::BuyWeapon,
                                       goc::game::ResourceCmd{v, 4, gun.price}), false) ||
                    goc::game::replay_state_hash(a) != held) return false;
                ++refused;
            }
            if (n == 0) {
                const auto hood = first_member(mine, seat, 29);
                goc::core::Order bid;
                bid.kind = goc::core::OrderKind::BuyPremises;
                bid.dest_col = a.grid()->cells()[shop].fine_col;
                bid.dest_row = a.grid()->cells()[shop].fine_row;
                if (hood == SIZE_MAX || hood == unit ||
                    !send(seat, record(mine, CmdId::IssueOrder, goc::game::IssueOrderCmd{
                                           g, static_cast<std::uint32_t>(hood), bid}), true)) return false;
            }
            const auto listed = mine.human_listed(seat);
            if (!listed.empty() && n < 4) {
                const auto row = static_cast<std::int32_t>(listed.front());
                if (!send(seat, record(mine, CmdId::HireToPool, goc::game::HireCmd{row}), true)) return false;
                if (mine.entities().all()[listed.front()].gang != seat) return false;
                ++hired;
            }
        }
        if (!same("planning")) return false;
        for (Peer* p : {&pa, &pb})
            if (!p->sc.begin_working_week().ok || !p->sc.set_speed({4}).ok) return false;
        for (unsigned half = 1; half <= 2; ++half) {
            if (!pump_to(a, t + span * half / 2, false) || !pump_to(b, t + span * half / 2, true)) {
                std::printf("  MP15 seats clock stopped week=%u outcome=%d\n", n, static_cast<int>(a.outcome()));
                return false;
            }
            browse(b, pb.sc, n);
            if (!same(half == 1 ? "midweek" : "rollover")) return false;
        }
        if (n == 0) {
            const int won = a.grid()->cells()[shop].runner_gang;
            std::printf("  MP15 seats %d/%d shop %zu, %ld cells off, went to gang %d\n", seat_a, seat_b, shop,
                        best, won);
            if (won != b.grid()->cells()[shop].runner_gang || (won != seat_a && won != seat_b)) return false;
        }
        if ((n + 1) % 10 == 0 || n + 1 == weeks) {
            std::printf("  MP15 seats %d/%d matched %u weeks, %u commands, %u refused, %u hired, "
                        "weeks in play %u/%u\n",
                        seat_a, seat_b, n + 1, applied, refused, hired, played[0], played[1]);
            std::fflush(stdout);
        }
    }
    return hired > 0;
}

bool soak_flag() {
    char flag[16]{};
    std::size_t len = 0;
    return getenv_s(&len, flag, sizeof(flag), "GOC_SOAK") == 0 && flag[0] == '1';
}

}  // namespace

GOC_TEST(mp15_seats_two_views_one_city) {
    auto a = cl_scene1();
    if (!a) return;
    auto b = cl_scene1();
    EXPECT(b && run_two_seats(*a, *b, 0, 1, soak_flag() ? 100u : 2u));
    // Neither person is the first gang, and the first PC plays the later one.
    auto c = cl_scene1();
    auto d = cl_scene1();
    EXPECT(c && d && run_two_seats(*c, *d, 3, 1, soak_flag() ? 20u : 2u));
}

// The view is not state: any local gang gives the same hash, and a gang nobody plays is no view.
GOC_TEST(mp15_local_gang_is_a_view) {
    auto w = cl_scene1();
    if (!w) return;
    EXPECT_EQ(w->local_gang(), w->first_human());
    EXPECT(w->set_human_gangs(0b0110));
    const auto h = goc::game::replay_state_hash(*w);
    EXPECT_EQ(w->local_gang(), 1);
    w->set_local_gang(2);
    EXPECT_EQ(goc::game::human_gang_idx(*w), 2);
    EXPECT(goc::game::replay_state_hash(*w) == h);
    w->set_local_gang(3);
    EXPECT_EQ(w->local_gang(), 1);
    EXPECT(!w->set_human_gangs(0) && !w->set_human_gangs(0b10000));
    EXPECT(goc::game::replay_state_hash(*w) == h);
}

GOC_TEST(mp15_seat_commands_only_his_own) {
    auto w = cl_scene1();
    if (!w || !prepare_seats(*w, 0b0011, 0)) return;
    using namespace goc::game;
    const auto mine = static_cast<std::uint32_t>(first_member(*w, 0, 29));
    const auto rival = static_cast<std::uint32_t>(first_member(*w, 1, 29));
    const auto may = [&](int seat, CmdId id, CmdPayload p) {
        return seat_may_issue(*w, seat, record(*w, id, std::move(p)));
    };
    EXPECT(may(0, CmdId::PayHood, SetPayCmd{mine, 50}));
    EXPECT(!may(0, CmdId::PayHood, SetPayCmd{rival, 50}));
    EXPECT(may(1, CmdId::PayHood, SetPayCmd{rival, 50}));
    EXPECT(!may(0, CmdId::PayHood, SetPayCmd{mine, -1}));
    EXPECT(!may(0, CmdId::PayHood, SetPayCmd{0xFFFFFFFFu, 50}));
    EXPECT(!may(2, CmdId::PayHood, SetPayCmd{mine, 50}));    // an AI gang
    EXPECT(!may(-1, CmdId::PayHood, SetPayCmd{mine, 50}) && !may(9, CmdId::PayHood, SetPayCmd{mine, 50}));
    EXPECT(!may(0, CmdId::SetStance, SetStanceCmd{1, 0, 0}));
    EXPECT(!may(0, CmdId::BuyWeapon, ResourceCmd{mine, 0, -5}));
    EXPECT(!may(0, CmdId::ArmedMove, StreetGroupCmd{0, {mine, rival}, {}}));
    EXPECT(may(0, CmdId::HireAllToPool, std::monostate{}));
    EXPECT(!may(0, CmdId::BeginWeek, std::monostate{}));
    EXPECT(!may(0, CmdId::SetSpeed, SetSpeedCmd{4}));
    EXPECT(!may(0, CmdId::CheatCash, CheatCashCmd{0, 1}));
    EXPECT(!may(0, CmdId::QaIssueOrderNow, IssueOrderCmd{0, mine, {}}));
    // The record's own seat byte does not count.
    SimCommands sc(*w);
    CommandRecord forged = record(*w, CmdId::PayHood, SetPayCmd{mine, 77});
    forged.seat = 0;
    EXPECT(!apply_seat_record(sc, *w, 1, forged).ok);
    EXPECT(w->go_straight_blocker(0) != nullptr && w->run_for_office_blocker(0) != nullptr);
}

// One seat beaten: the match goes on, he can no longer command, and the state survives a save.
GOC_TEST(mp15_beaten_seat_and_save_round_trip) {
    auto w = cl_scene1();
    if (!w || !prepare_seats(*w, 0b0011, 0)) return;
    w->debug_set_boss_convicted(true, 1);
    SimCommands sc(*w);
    const auto end = w->sim_ticks() + w->ticks_per_week();
    EXPECT(sc.begin_working_week().ok && sc.set_speed({4}).ok);
    EXPECT(pump_to(*w, end, true));
    EXPECT(w->outcome() == goc::core::Outcome::None);
    EXPECT(w->outcome_for(0) == goc::core::Outcome::None);
    EXPECT(w->seat_out(1) && !w->seat_out(0));
    const auto rival = static_cast<std::uint32_t>(first_member(*w, 1, 29));
    EXPECT(!goc::game::seat_may_issue(*w, 1, record(*w, CmdId::PayHood, goc::game::SetPayCmd{rival, 50})));

    const std::string path = (fs::temp_directory_path() / "goc_mp15_seats.sav").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto r = cl_scene1();
    EXPECT(r && goc::core::load_world_state(*r, "Scene1", path));
    std::error_code ec;
    fs::remove(path, ec);
    if (!r) return;
    EXPECT_EQ(r->human_count(), std::size_t{2});
    EXPECT(r->seat_out(1) && !r->seat_out(0));
    // The saved state only: the tick counter is not in the file, so a loaded city starts at 0
    // (the snapshot has to carry it).
    EXPECT_EQ(r->sim_ticks(), std::uint64_t{0});
    const auto left = goc::core::debug_save_section_hashes(*w);
    const auto right = goc::core::debug_save_section_hashes(*r);
    EXPECT_EQ(left.size(), right.size());
    unsigned differ = 0;
    for (std::size_t i = 0; i < left.size() && i < right.size(); ++i)
        if (left[i].first != "hdr_meta" && left[i].second != right[i].second) {
            std::printf("  MP15 save round trip differs: %s\n", left[i].first.c_str());
            ++differ;
        }
    EXPECT_EQ(differ, 0u);
}

// ---- a restored city against uninterrupted play ---------------------------------
namespace {

// Tick counters differ after a load (the file has none), so only the saved sections compare.
std::string section_difference(const World& a, const World& b) {
    const auto left = goc::core::debug_save_section_hashes(a);
    const auto right = goc::core::debug_save_section_hashes(b);
    if (left.size() != right.size()) return "section count";
    std::string out;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (left[i].first != "hdr_meta" && left[i].second != right[i].second)
            out += (out.empty() ? "" : ",") + left[i].first;
    return out;
}

bool week_orders(World& w, SimCommands& sc, unsigned n) {
    for (std::uint32_t g = 0; g < 2; ++g) {
        if (!w.human_gang(static_cast<int>(g))) continue;
        auto unit = first_member(w, static_cast<int>(g), 28);
        if (unit == SIZE_MAX) unit = first_member(w, static_cast<int>(g), 29);
        goc::core::Order o;
        o.kind = (n + g) % 2 ? goc::core::OrderKind::Patrol : goc::core::OrderKind::Explore;
        o.dest_col = static_cast<std::uint16_t>(w.gangs()[g].hq_col);
        o.dest_row = static_cast<std::uint16_t>(w.gangs()[g].hq_row);
        // A gang with nobody to send sits the week out; the city still has to play on.
        if (unit == SIZE_MAX || !sc.issue_order({g, static_cast<std::uint32_t>(unit), o}).ok)
            std::printf("  MP15-26 week %u: gang %u gives no order (unit %d)\n", n, g,
                        unit == SIZE_MAX ? -1 : static_cast<int>(unit));
    }
    return sc.begin_working_week().ok && sc.set_speed({4}).ok;
}

// Which walkers' indoor legs part, for the v269 section.
void print_indoor_legs(const World& a, const World& b) {
    unsigned shown = 0;
    for (std::size_t i = 0; i < a.entities().size() && i < b.entities().size() && shown < 6; ++i) {
        const auto p = a.movement().debug_indoor_leg(i), q = b.movement().debug_indoor_leg(i);
        if (p == q) continue;
        const auto& e = a.entities().all()[i];
        std::printf("    person %zu tag %d gang %d at %d,%d: played %s / restored %s\n", i, e.raw_tag,
                    e.gang, e.fine_col, e.fine_row, p.c_str(), q.c_str());
        ++shown;
    }
}

// Both random streams side by side: the length and the first draw that parts.
void print_draws(const World& a, const World& b) {
    const auto& p = *a.draw_trace();
    const auto& q = *b.draw_trace();
    std::size_t k = 0;
    while (k < p.size() && k < q.size() && p[k] == q[k]) ++k;
    std::printf("    draws %zu / %zu, first difference at %zu\n", p.size(), q.size(), k);
    for (std::size_t j = k > 3 ? k - 3 : 0; j < k + 3; ++j) {
        if (j < p.size()) std::printf("      played   %zu: actor %u sys %d value %u\n", j, p[j].actor, static_cast<int>(p[j].sys), p[j].value);
        if (j < q.size()) std::printf("      restored %zu: actor %u sys %d value %u\n", j, q[j].actor, static_cast<int>(q[j].sys), q[j].value);
    }
}

// Where the two saves part, byte by byte: section, its length on both sides, the first spots.
void print_bytes(const World& a, const World& b) {
    const auto base = fs::temp_directory_path() / "goc_mp15_26_dump";
    using Marks = std::vector<std::tuple<std::string, std::size_t, std::size_t>>;
    const auto read = [&](const World& w, const char* tag, std::vector<char>& img, Marks& marks) {
        const std::string p = base.string() + tag;
        (void)goc::core::debug_save_section_hashes(w, p);
        {
            std::ifstream f(p, std::ios::binary);
            img.assign(std::istreambuf_iterator<char>(f), {});
            std::ifstream m(p + ".marks.txt");
            std::string n;
            std::size_t lo = 0, hi = 0;
            while (m >> n >> lo >> hi) marks.emplace_back(n, lo, hi);
        }
        std::error_code ec;
        fs::remove(p, ec);
        fs::remove(p + ".marks.txt", ec);
    };
    std::vector<char> x, y;
    Marks mx, my;
    read(a, "_a", x, mx);
    read(b, "_b", y, my);
    unsigned rows = 0;
    for (std::size_t s = 0; s < mx.size() && s < my.size() && rows < 8; ++s) {
        const auto& [name, lo, hi] = mx[s];
        const auto& [name2, lo2, hi2] = my[s];
        if (name == "hdr_meta") continue;
        const std::size_t n = hi - lo, n2 = hi2 - lo2;
        std::string spots;
        std::size_t bad = 0;
        for (std::size_t k = 0; k < n && k < n2; ++k)
            if (x[lo + k] != y[lo2 + k] && ++bad <= 12)
                spots += " +" + std::to_string(k) + ":" + std::to_string(x[lo + k] & 255) + "/" +
                         std::to_string(y[lo2 + k] & 255);
        if (!bad && n == n2) continue;
        ++rows;
        std::printf("    bytes %s len %zu/%zu, %zu differ:%s\n", name.c_str(), n, n2, bad, spots.c_str());
    }
}

// Who parts: attitudes (v34) and the shopkeepers' witness slots (v47).
void print_people(const World& a, const World& b) {
    unsigned shown = 0;
    for (std::size_t i = 0; i < a.entities().size() && i < b.entities().size() && shown < 6; ++i) {
        const auto& p = a.entities().all()[i];
        const auto& q = b.entities().all()[i];
        if (p.attitude_hostility == q.attitude_hostility && p.attitude_fear == q.attitude_fear) continue;
        std::printf("    attitude person %zu tag %d/%d gang %d/%d alive %d/%d section %d: h %d,%d,%d,%d / %d,%d,%d,%d\n",
                    i, p.raw_tag, q.raw_tag, p.gang, q.gang, p.alive, q.alive, p.source_section,
                    p.attitude_hostility[0], p.attitude_hostility[1], p.attitude_hostility[2], p.attitude_hostility[3],
                    q.attitude_hostility[0], q.attitude_hostility[1], q.attitude_hostility[2], q.attitude_hostility[3]);
        ++shown;
    }
    const auto& sa = a.meetings().meetings();
    const auto& sb = b.meetings().meetings();
    if (sa.size() != sb.size()) std::printf("    meetings %zu / %zu\n", sa.size(), sb.size());
    shown = 0;
    for (std::size_t i = 0; i < a.entities().size() && shown < 6; ++i) {
        const auto *p = a.orders().queue(i), *q = b.orders().queue(i);
        const bool pc = p && p->has_current(), qc = q && q->has_current();
        if ((p != nullptr) == (q != nullptr) && pc == qc) continue;
        const auto& e = a.entities().all()[i];
        std::printf("    order slot person %zu tag %d gang %d alive %d custody %d section %d: slot %d/%d current %d/%d\n",
                    i, e.raw_tag, e.gang, e.alive, e.custody, e.source_section, p != nullptr, q != nullptr, pc, qc);
        ++shown;
    }
    const auto& k = a.witnesses().keepers();
    const auto& l = b.witnesses().keepers();
    shown = 0;
    for (std::size_t i = 0; i < k.size() && i < l.size() && shown < 6; ++i) {
        if (k[i].slot == l[i].slot && k[i].count == l[i].count && k[i].gang_bits == l[i].gang_bits &&
            k[i].pending1 == l[i].pending1 && k[i].pending_code == l[i].pending_code) continue;
        std::printf("    keeper %zu: count %d/%d bits %d/%d pending %u,%d / %u,%d slots %u,%u,%u,%u / %u,%u,%u,%u\n",
                    i, k[i].count, l[i].count, k[i].gang_bits, l[i].gang_bits, k[i].pending1, k[i].pending_code,
                    l[i].pending1, l[i].pending_code, k[i].slot[0], k[i].slot[1], k[i].slot[2], k[i].slot[3],
                    l[i].slot[0], l[i].slot[1], l[i].slot[2], l[i].slot[3]);
        ++shown;
    }
}

// State the save sections cannot show: every plain field of every cell, and the business records.
void print_hidden(const World& a, const World& b) {
    if (!a.grid() || !b.grid()) return;
    const auto& x = a.grid()->cells();
    const auto& y = b.grid()->cells();
    std::map<std::string, std::pair<unsigned, std::size_t>> odd;
    const auto note = [&](const char* n, std::size_t i) {
        auto& e = odd[n];
        if (!e.first++) e.second = i;
    };
    for (std::size_t i = 0; i < x.size() && i < y.size(); ++i) {
#define GOC_ONE(f) if (!(x[i].f == y[i].f)) note(#f, i);
#define GOC_ARR(f) if (!std::equal(std::begin(x[i].f), std::end(x[i].f), std::begin(y[i].f))) note(#f, i);
        GOC_ONE(type)
        GOC_ONE(kind_code)
        GOC_ONE(civic_kind)
        GOC_ONE(cls)
        GOC_ONE(fine_col)
        GOC_ONE(fine_row)
        GOC_ONE(land_value)
        GOC_ONE(word_0c)
        GOC_ONE(def_tile_lo)
        GOC_ONE(def_tile_hi)
        GOC_ONE(tile_skip_mask)
        GOC_ONE(block_no_cut)
        GOC_ONE(ground_overlay)
        GOC_ONE(shape)
        GOC_ONE(attr)
        GOC_ONE(vertex_gate)
        GOC_ONE(claims)
        GOC_ONE(word30)
        GOC_ONE(biz_kind)
        GOC_ONE(biz_profit)
        GOC_ONE(biz_till)
        GOC_ONE(biz_trend)
        GOC_ONE(biz_size)
        GOC_ONE(biz_weeks_owned)
        GOC_ONE(biz_stock_liquor)
        GOC_ONE(biz_stock_stolen)
        GOC_ONE(biz_stock_cfeit)
        GOC_ONE(biz_prot_demand)
        GOC_ONE(biz_backlog)
        GOC_ONE(runner_gang)
        GOC_ONE(runner_entity)
        GOC_ONE(list_host)
        GOC_ONE(list_pass)
        GOC_ONE(works_weeks)
        GOC_ONE(works_bit14)
        GOC_ONE(works_state)
        GOC_ONE(works_funded)
        GOC_ONE(works_marked)
        GOC_ONE(works_pool)
        GOC_ONE(fire_flags)
        GOC_ONE(event_flags)
        GOC_ONE(closed_weeks)
        GOC_ONE(vacant)
        GOC_ONE(gang_nibbles)
        GOC_ONE(gang_tiers)
        GOC_ONE(racket_level)
        GOC_ONE(occupied)
        GOC_ONE(known_mask)
        GOC_ONE(order_flags)
        GOC_ARR(occ_hostility)
        GOC_ARR(occ_fear)
        GOC_ARR(occ_crime)
        GOC_ONE(occ_tip_marks)
        GOC_ONE(occ_bribed)
        GOC_ONE(occ_juror_mark)
        GOC_ONE(occ_phase)
        GOC_ONE(occ_phase_set)
        GOC_ONE(master_col)
        GOC_ONE(master_row)
#undef GOC_ONE
#undef GOC_ARR
    }
    if (const auto *p = a.econ_state(), *q = b.econ_state(); p && q) {
        for (std::size_t k = 0; k < p->illegal_records.size() && k < q->illegal_records.size(); ++k)
            if (p->illegal_records[k].owned_per_gang != q->illegal_records[k].owned_per_gang)
                std::printf("    illegal record %zu: owned counts part\n", k);
        for (std::size_t k = 0; k < p->records.size() && k < q->records.size(); ++k)
            if (p->records[k].cc_trend_state != q->records[k].cc_trend_state ||
                p->records[k].cc_last_delta != q->records[k].cc_last_delta ||
                p->records[k].city_capacity != q->records[k].city_capacity)
                std::printf("    legal record %zu: capacity state parts\n", k);
    }
    for (int g = 0; g < 4; ++g)
        if (a.justice().gang_crimes_week(g) != b.justice().gang_crimes_week(g))
            std::printf("    gang %d crimes this week: %d / %d\n", g, a.justice().gang_crimes_week(g),
                        b.justice().gang_crimes_week(g));
    for (const auto& [n, e] : odd)
        std::printf("    cell field %s: %u cells, first %zu (type %d)\n", n.c_str(), e.first, e.second, x[e.second].type);
}

struct RestoreReport {
    bool on_load = true, after = true;
    std::string sections;   // what drifted
    bool ended = false;     // a clock stopped: the match is over
};

// `r` has just been restored: step it and the city that never stopped `ticks` on. The first
// difference is printed.
RestoreReport follow_restored(World& live, World* r, std::uint64_t ticks, const char* where,
                              unsigned week, bool orders) {
    RestoreReport out;
    // App policy, not in the file (app.cpp sets it at start): without it the restored city rolls
    // straight from the week's end into the next week instead of stopping to plan.
    r->set_planning_enabled(live.planning_enabled());
    const auto diff = section_difference(live, *r);
    if (!diff.empty()) {
        out.on_load = false;
        std::printf("  MP15-26 week %u %s: differs on load: %s\n", week, where, diff.c_str());
        print_bytes(live, *r);
    }
    print_hidden(live, *r);
    if (orders) {
        live.clear_draw_trace();
        r->clear_draw_trace();
        live.enable_draw_trace(true);
        r->enable_draw_trace(true);
        SimCommands a(live), b(*r);
        std::printf("  >>> played begin %u\n", week);
        std::fflush(stdout);
        const bool ok = week_orders(live, a, week);
        std::printf("  >>> restored begin %u\n", week);
        std::fflush(stdout);
        if (!ok || !week_orders(*r, b, week)) return {out.on_load, false, "stopped"};
        std::printf("  >>> begun %u\n", week);
        std::fflush(stdout);
        const auto begun = section_difference(live, *r);
        if (!begun.empty()) {
            std::printf("  MP15-26 week %u %s: parts at Begin: %s\n", week, where, begun.c_str());
            print_people(live, *r);
            print_bytes(live, *r);
            print_draws(live, *r);
        }
    }
    constexpr std::uint64_t kStep = 1000;
    for (std::uint64_t t = 0; t < ticks; t += kStep) {
        live.clear_draw_trace();
        r->clear_draw_trace();
        live.enable_draw_trace(true);
        r->enable_draw_trace(true);
        // Markers for a GOC_SIM_DEBUG=1 run: the two logs of one stretch can then be compared.
        std::printf("  >>> played\n");
        std::fflush(stdout);
        const auto t0 = live.sim_ticks(), u0 = r->sim_ticks();
        const bool went = pump_to(live, t0 + kStep, false);
        std::printf("  >>> restored\n");
        std::fflush(stdout);
        const bool followed = pump_to(*r, u0 + kStep, false);
        if (!went || !followed) {
            // The match may end here: on the same tick, with the same result and the same city.
            const auto apart = section_difference(live, *r);
            const bool ended = !went && !followed && live.outcome() != goc::core::Outcome::None &&
                               live.outcome() == r->outcome() && live.sim_ticks() - t0 == r->sim_ticks() - u0 &&
                               apart.empty();
            std::printf("  MP15-26 week %u %s: clocks stopped after %llu / %llu, outcome %d / %d, apart: %s\n",
                        week, where, static_cast<unsigned long long>(t + live.sim_ticks() - t0),
                        static_cast<unsigned long long>(t + r->sim_ticks() - u0), static_cast<int>(live.outcome()),
                        static_cast<int>(r->outcome()), apart.empty() ? "none" : apart.c_str());
            out.after = ended;
            out.ended = true;
            if (!ended) out.sections = "stopped";
            return out;
        }
        const auto after = section_difference(live, *r);
        if (!after.empty()) {
            std::printf("  MP15-26 week %u %s: drifts within %llu units: %s\n", week, where,
                        static_cast<unsigned long long>(t + kStep), after.c_str());
            print_indoor_legs(live, *r);
            print_people(live, *r);
            print_bytes(live, *r);
            print_draws(live, *r);
            live.enable_draw_trace(false);
            out.after = false;
            out.sections = after;
            // Finish the live city's stretch so the next checkpoint starts in the right place.
            if (t + kStep < ticks) pump_to(live, live.sim_ticks() + (ticks - t - kStep), false);
            return out;
        }
    }
    return out;
}

// Save `w`, restore into a fresh city, then follow it.
RestoreReport restore_and_follow(const World& w, World& live, std::uint64_t ticks, const char* where,
                                 unsigned week, bool orders) {
    const std::string path = goctest::temp_fixture("goc_mp15_26");
    auto r = cl_scene1();
    if (!r || !goc::core::save_world_state(w, "Scene1", path) ||
        !goc::core::load_world_state(*r, "Scene1", path)) {
        std::printf("  MP15-26 week %u %s: save or load failed\n", week, where);
        return {false, false, "load"};
    }
    return follow_restored(live, &*r, ticks, where, week, orders);
}

// A city as the app runs it: the game's own session, with every data table in place.
struct AppCity {
    static goc::platform::Vfs& vfs() {
        static goc::platform::Vfs v{GOC_GAME_ROOT};
        return v;
    }
    static goc::game::AppAssets* assets() {
        static goc::game::AppAssets a;
        static const bool ok = a.load(vfs());
        return ok ? &a : nullptr;
    }
    goc::game::AppConfig cfg;
    goc::game::Settings settings{fs::path(goctest::temp_fixture_dir("goc_mp15_app").string() + ".ini")};
    World world;
    SimCommands cmd{world};
    goc::game::AppContext ctx{cfg, vfs(), *assets(), settings, world, world, cmd};
    goc::game::Session session{ctx};

    bool start(std::uint32_t seed) {   // 0 = Scene1, else that New City
        cfg.game_root = GOC_GAME_ROOT;
        cfg.scene = "Scene1";
        cfg.new_game = seed != 0;
        cfg.new_game_seed = seed;
        return session.boot() && prepare_pair_member(world);
    }
};

}  // namespace

// A saved city, restored, plays on exactly as the one that never stopped. The normal run covers
// two weeks; GOC_SOAK=1 covers twenty, with a save at every planning window and every midweek.
GOC_TEST(mp15_26_restored_city_matches_uninterrupted_play) {
  for (const bool pair : {true, false}) {
    auto w = cl_scene1();
    if (!w || !prepare_pair_member(*w)) return;
    // One player: the file drops what retail's drops, which leaves only the history graph's crimes
    // count of the week in progress (+0x834; section v22).
    if (!pair) const_cast<std::vector<goc::core::GangDef>&>(w->gangs())[1].human = false;
    std::printf("  MP15-26 %s\n", pair ? "two players" : "one player");
    unsigned load_bad = 0, drift = 0, runs = 0;
    for (unsigned n = 0; n < (soak_flag() ? 20u : 2u); ++n) {
        const auto half = w->ticks_per_week() / 2;
        for (const bool first : {true, false}) {
            const auto r = restore_and_follow(*w, *w, half, first ? "planning" : "midweek", n + 1, first);
            ++runs;
            load_bad += r.on_load ? 0u : 1u;
            drift += r.after || (!pair && r.sections == "v22") ? 0u : 1u;
        }
        if (!w->planning()) break;
        std::fflush(stdout);
    }
    std::printf("  MP15-26 %u restores: %u differ on load, %u drift afterwards\n", runs, load_bad, drift);
    EXPECT_EQ(load_bad, 0u);
    EXPECT_EQ(drift, 0u);
  }
}

// The game's own load path (Session::reload_from_save, every data table installed), into a session that
// has already played on. From the second restore each file is written by the restored city, so an error
// too small to see in one load adds up. Scene1 and a generated city.
GOC_TEST(mp15_26_app_session_restores_chain) {
    if (!AppCity::assets()) { std::printf("  (no install - skip)\n"); return; }
    for (const std::uint32_t seed : {0u, 4244u}) {
        auto a = std::make_unique<AppCity>();
        auto b = std::make_unique<AppCity>();
        const bool ready = a->start(seed) && b->start(seed);
        EXPECT(ready);
        if (!ready) return;
        std::printf("  MP15-26 app session, %s\n", a->session.scene_name.c_str());
        // The session to load over: other orders, half a week played.
        EXPECT(week_orders(b->world, b->cmd, 1) && pump_to(b->world, b->world.ticks_per_week() / 2, true));
        const std::string path = goctest::temp_fixture("goc_mp15_26_app");
        const World* source = &a->world;
        unsigned runs = 0, bad = 0;
        for (unsigned n = 0; n < (soak_flag() ? 10u : 1u); ++n) {
            const auto half = a->world.ticks_per_week() / 2;
            for (const bool first : {true, false}) {
                goc::core::SaveView view;
                const bool loaded =
                    goc::core::save_world_state(*source, a->session.scene_name, path) &&
                    b->session.reload_from_save(path, view);
                EXPECT(loaded);
                if (!loaded) return;
                source = &b->world;
                const auto r = follow_restored(a->world, &b->world, half, first ? "planning" : "midweek",
                                               n + 1, first);
                ++runs;
                bad += r.on_load && r.after ? 0u : 1u;
                if (!r.after) source = &a->world;   // so that the next restore is judged on its own
                if (r.ended) break;
            }
            std::fflush(stdout);
            if (a->world.outcome() != goc::core::Outcome::None) break;
        }
        std::printf("  MP15-26 app session: %u restores in a chain, %u differ\n", runs, bad);
        EXPECT_EQ(bad, 0u);
    }
}

// The pending stance row (+0x4BF) is what a Begin commits. It was not in the file, so a
// loaded game went back to the scene's authored stances. The second arm is a file of the v302 format.
GOC_TEST(mp15_26_stances_survive_a_load) {
    for (const int stamp : {303, 302}) {
        auto w = cl_scene1();
        if (!w) return;
        const auto g = static_cast<std::size_t>(w->first_human());
        w->set_planning_enabled(true);
        w->enter_planning();
        SimCommands sc(*w);
        const std::size_t rival = g == 3 ? 2 : 3;
        EXPECT(w->gangs()[g].stance[rival] != goc::core::kStancePeace);
        EXPECT(sc.set_stance({static_cast<std::uint32_t>(g), static_cast<std::uint32_t>(rival),
                              goc::core::kStancePeace}).ok);
        const std::string path = (fs::temp_directory_path() / "goc_mp15_stance.sav").string();
        EXPECT(goc::core::save_world_state(*w, "Scene1", path));
        if (stamp == 302) {
            std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(4);
            f.put(static_cast<char>(stamp & 255));
            EXPECT(f.good());
        }
        auto r = cl_scene1();
        EXPECT(r && goc::core::load_world_state(*r, "Scene1", path));
        std::error_code ec;
        fs::remove(path, ec);
        if (!r) return;
        for (World* v : {&*w, &*r}) {
            SimCommands vs(*v);
            EXPECT(vs.begin_working_week().ok);
            v->debug_run_ticks(2);
            EXPECT_EQ(static_cast<int>(v->gangs()[g].stance[rival]), static_cast<int>(goc::core::kStancePeace));
        }
        EXPECT(w->gangs()[g].stance == r->gangs()[g].stance);
    }
}
