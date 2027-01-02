// (GitHub issue 19, "We're going to need more people" although the team has enough). 0x499820 picks the
// team's base by the newest order alone (0x499D30 compares an order with itself), so one more order can move the
// team to another base, from which an area already booked takes a route more than it has men. With "Fix original
// bugs" the other bases are tried before the order is refused, and the week starts from the one that was taken.
#include <algorithm>
#include <array>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "game/world_queries.h"
#include "mp_rig.h"

using namespace mprig;
using namespace goc::core;

namespace {

constexpr int kFits = 0;   // any dial reading

Order job(OrderKind k, int col, int row, int crew = 1) {
    Order o;
    o.kind = k;
    o.dest_col = static_cast<std::uint16_t>(col);
    o.dest_row = static_cast<std::uint16_t>(row);
    o.crew = static_cast<std::uint8_t>(crew);
    return o;
}

// 40 blocks in a row at block row 16. From column 0 on that row they are four routes, from 14 blocks below five.
Order street(int crew) {
    Order o = job(OrderKind::CollectProtection, 0xFFFF, 0xFFFF, crew);
    o.area.resize(40, 32);
    for (int x = 0; x < 40; ++x) o.area.set(x, 16);
    return o;
}

struct CountingRng final : IRng {
    std::uint32_t n = 0;
    std::uint32_t next_u32() override { return 0x1234567u * ++n; }
    void seed(std::uint32_t) override {}
};

struct Team {
    CityGrid grid;
    OrderTimeEnv env;
    GroupTimeTeam t;
    Team(std::pair<int, int> hq, std::vector<std::pair<int, int>> offices, int people) {
        env.grid = &grid;
        t.route_start = true;
        t.hq_col = hq.first;
        t.hq_row = hq.second;
        t.offices = std::move(offices);
        t.people = people;
        t.guns = 9;
        t.cash = 100000;
    }
    int ask(bool fix, std::vector<const Order*> orders) {
        grid.set_fix_original_bugs(fix);
        t.orders = std::move(orders);
        return std::min(kFits, group_time_check(t, env));
    }
    TeamStart start(bool fix, std::vector<const Order*> orders) {
        grid.set_fix_original_bugs(fix);
        t.orders = std::move(orders);
        return team_list(t, env).start;
    }
};

constexpr std::pair<int, int> kNear{0, 80}, kFar{0, 150};   // on the street's row, and 14 blocks below

}  // namespace

// Both ways round (from the headquarters to an Office and back) and in both booking orders.
GOC_TEST(team_bases_one_more_job_does_not_cost_the_team_its_week) {
    const Order area = street(4), one = job(OrderKind::Raid, 5, 150);
    for (const bool office_near : {false, true}) {
        Team team(office_near ? kFar : kNear, {office_near ? kNear : kFar}, 9);
        EXPECT_EQ(team.ask(false, {&area}), kFits);
        // The original: the job beside the other base takes the team there, and the street lacks a man.
        EXPECT_EQ(team.ask(false, {&area, &one}), kRefusalNotEnoughPeople);
        EXPECT_EQ(team.start(false, {&area, &one}).row, 150);
        EXPECT_EQ(team.ask(false, {&one, &area}), kFits);   // booked the other way round it always went
        for (const auto& list : {std::vector{&area, &one}, std::vector{&one, &area}}) {
            EXPECT_EQ(team.ask(true, list), kFits);
            EXPECT_EQ(team.start(true, list).row, 80);   // and the week starts there
        }
    }
}

// What cannot be done is refused as before, and for the same reason.
GOC_TEST(team_bases_a_real_shortage_is_still_refused) {
    const Order area = street(4), too_few = street(3), one = job(OrderKind::Raid, 5, 150);
    const Order away = job(OrderKind::Raid, 199, 159), walk = job(OrderKind::GoTo, 199, 159);
    Order bribe = job(OrderKind::BribePerson, 5, 150);
    bribe.money = 500;
    for (const bool fix : {false, true}) {
        Team team(kNear, {kFar}, 9);
        EXPECT_EQ(team.ask(fix, {&too_few, &one}), kRefusalNotEnoughPeople);   // four routes at best, three men
        team.t.people = 2;
        EXPECT_EQ(team.ask(fix, {&area, &one}), kRefusalNotEnoughPeople);      // three in all, four wanted
        team.t.people = 9;
        team.t.cash = 499;
        EXPECT_EQ(team.ask(fix, {&area, &bribe}), kRefusalNotEnoughMoney);
        team.t.cash = 100000;
        team.t.offices = {{0, 70}};   // no base within a week of the far corner
        EXPECT_EQ(team.ask(fix, {&away}), kRefusalNotEnoughTime);
        EXPECT_EQ(team.ask(fix, {&walk}), kRefusalNotEnoughTime);
        EXPECT_EQ(team.ask(fix, {&area, &away}), kRefusalNotEnoughTime);
        // Out of reach from the base with enough men: with the fixes on he speaks of time, not of people.
        team.t.offices = {kFar};
        const Order corner = job(OrderKind::Raid, 180, 159);
        EXPECT_EQ(team.ask(fix, {&area, &corner}), fix ? kRefusalNotEnoughTime : kRefusalNotEnoughPeople);
    }
}

// The original's choice stands whenever it works, a base is left alone without a second one, and nothing draws
// a random number more than the original does.
GOC_TEST(team_bases_the_choice_and_the_draws_of_the_original_stay) {
    const Order area = street(4), one = job(OrderKind::Raid, 5, 150), two = job(OrderKind::Raid, 9, 150);
    for (const auto& list : {std::vector{&one, &two}, std::vector{&one}, std::vector{&area}, std::vector{&one, &area}}) {
        Team team(kNear, {kFar, {100, 80}}, 9);
        CountingRng off, on;
        team.env.rng = &off;
        const TeamStart was = team.start(false, list);
        team.ask(false, list);
        team.env.rng = &on;
        const TeamStart now = team.start(true, list);
        EXPECT_EQ(team.ask(true, list), kFits);
        EXPECT(was.col == now.col && was.row == now.row);
        EXPECT_EQ(on.n, off.n);
    }
    Team alone(kFar, {}, 9);
    EXPECT_EQ(alone.ask(true, {&area, &one}), kRefusalNotEnoughPeople);
    CountingRng off, on;
    Team moved(kNear, {kFar}, 9);
    moved.env.rng = &off;
    EXPECT_EQ(moved.ask(false, {&area, &one}), kRefusalNotEnoughPeople);
    moved.env.rng = &on;
    EXPECT_EQ(moved.ask(true, {&area, &one}), kFits);
    EXPECT_EQ(on.n, off.n);
}

// Of several bases that work the one with the shortest way is taken.
GOC_TEST(team_bases_the_shortest_way_that_works) {
    const Order area = street(4), one = job(OrderKind::Raid, 5, 150);
    Team team({0, 60}, {kFar, kNear, {0, 75}}, 9);
    EXPECT_EQ(team.ask(true, {&area, &one}), kFits);
    EXPECT_EQ(team.start(true, {&area, &one}).row, 80);
}

// A preferred man's orders are counted from a base of their own (0x4917D0 pass 2), picked the same way.
GOC_TEST(team_bases_a_preferred_mans_orders_too) {
    const Order here = job(OrderKind::Raid, 0, 0), there = job(OrderKind::Raid, 80, 0);
    Team team({0, 0}, {{150, 0}}, 4);
    team.t.members = {7};
    team.t.assignees = {7, 7, 7};
    // From the Office 2 x 150 + 70 cells, from the headquarters 80; a week is 250. His oldest order decides.
    EXPECT_EQ(team.ask(false, {&there, &here, &here}), kRefusalNotEnoughTime);
    EXPECT_EQ(team.ask(true, {&there, &here, &here}), kFits);
    const std::vector<const Order*> his = {&there, &here, &here};
    EXPECT_EQ(group_start(team.t, his, team.env).col, 0);
    team.grid.set_fix_original_bugs(false);
    EXPECT_EQ(group_start(team.t, his, team.env).col, 150);
}

// "Only this much" cuts an area down to what the team can do from any of its bases, and that much is accepted.
GOC_TEST(team_bases_only_this_much_agrees_with_the_booking) {
    const Order one = job(OrderKind::Raid, 5, 150);
    int kept[2]{};
    for (const bool fix : {false, true}) {
        Order area = street(3);
        Team team(kFar, {kNear}, 9);
        EXPECT_EQ(team.ask(fix, {&one, &area}), kRefusalNotEnoughPeople);
        EXPECT_EQ(only_this_much(team.t, &area, team.env), kRefusalOnlyThisMuch);
        EXPECT_EQ(team.ask(fix, {&one, &area}), kFits);
        kept[fix] = area.area.count();
    }
    std::printf("  blocks kept: %d, with the fixes %d\n", kept[0], kept[1]);
    EXPECT(kept[1] >= kept[0] && kept[0] > 0);
}

namespace {

// The player's first team with everybody in it, and a base of his in another gang's street: his headquarters
// point moves there, his Office stays where it was. The same in every copy of the city.
struct TwoBases {
    std::size_t g = 0, lead = SIZE_MAX;
    int office_col = 0, office_row = 0, hq_col = 0, hq_row = 0;
};

TwoBases two_bases(World& w, int gang) {
    TwoBases b;
    b.g = static_cast<std::size_t>(gang);
    const auto tabs = command_tabs(w, gang);
    if (tabs.empty()) return b;
    for (std::size_t i = 0; i < w.entities().all().size(); ++i) {
        const Entity& e = w.entities().all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.raw_tag == 29 && e.crew_leader_index1 == 0)
            w.assign_to_team(i, tabs[0]);
    }
    GroupTimeTeam t;
    w.debug_fill_team_start(b.g, t);
    if (t.offices.empty()) return b;
    std::tie(b.office_col, b.office_row) = t.offices.front();
    int best = 0;
    for (const GangDef& o : w.gangs()) {
        const int d = std::abs(static_cast<int>(o.hq_col) - b.office_col) + std::abs(static_cast<int>(o.hq_row) - b.office_row);
        if (d <= best) continue;
        best = d;
        b.hq_col = o.hq_col;
        b.hq_row = o.hq_row;
    }
    if (best < 40) return b;
    auto& mine = const_cast<std::vector<GangDef>&>(w.gangs())[b.g];
    mine.hq_col = static_cast<decltype(mine.hq_col)>(b.hq_col);
    mine.hq_row = static_cast<decltype(mine.hq_row)>(b.hq_row);
    b.lead = tabs[0];
    return b;
}

// Explore the `blocks` blocks nearest to (col, row).
Order explore(const World& w, int col, int row, int blocks, int crew) {
    Order o = job(OrderKind::Explore, 0xFFFF, 0xFFFF, crew);
    const int bw = static_cast<int>(w.grid()->width()), bh = static_cast<int>(w.grid()->height());
    o.area.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
    std::vector<std::array<int, 3>> by_way;
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) by_way.push_back({std::abs(x - col / 5) + std::abs(y - row / 5), y, x});
    std::sort(by_way.begin(), by_way.end());
    for (int i = 0; i < blocks && i < static_cast<int>(by_way.size()); ++i)
        o.area.set(by_way[static_cast<std::size_t>(i)][2], by_way[static_cast<std::size_t>(i)][1]);
    return o;
}

// An area round the Office that just fits the week, and a job for one man beside the other base which the
// original then refuses for lack of people.
struct Jobs {
    Order area, one;
    bool found = false;
};
Jobs find_jobs(World& w, const TwoBases& b) {
    Jobs j;
    const bool fix = w.fix_original_bugs();
    w.set_fix_original_bugs(false);
    j.one = job(OrderKind::Patrol, b.hq_col, b.hq_row);
    const int men = w.team_size(b.lead);
    for (int crew = std::max(2, men - 1); crew >= 2 && !j.found; --crew)
        for (int n = 200; n >= 10 && !j.found; n -= 5) {
            j.area = explore(w, b.office_col, b.office_row, n, crew);
            Order probe = j.area;
            if (w.booking_refusal(b.g, b.lead, probe) != kRefusalNone) continue;
            w.set_fix_original_bugs(true);   // it must fit with the other corrections, too
            probe = j.area;
            const int with = w.booking_refusal(b.g, b.lead, probe);
            w.set_fix_original_bugs(false);
            if (with != kRefusalNone) continue;
            if (w.plan_assign(b.g, b.lead, j.area) != kRefusalNone) continue;
            probe = j.one;
            j.found = w.booking_refusal(b.g, b.lead, probe) == kRefusalNotEnoughPeople;
            w.plan_remove(b.g, w.week_plan(b.g).entries.size() - 1);
            if (j.found) std::printf("  team of %d: %d blocks for %d, and one job more is refused\n", men + 1, n, crew);
            else break;   // the largest area that fits: smaller ones are no nearer to the edge
        }
    w.set_fix_original_bugs(fix);
    return j;
}

struct Solo {
    std::shared_ptr<MemoryNet> net = std::make_shared<MemoryNet>();
    Pc pc{net};
    World& w = pc.world;
    bool start(const std::string& pick, bool fix) {
        pc.settings.set_int("SP_FIX_ORIGINAL_BUGS", fix ? 1 : 0);
        if (!pc.session.start_pick(pick, 1, 1, "T. Bell").started) return false;
        w.set_planning_enabled(true);
        if (!w.planning()) w.enter_planning();
        return true;
    }
};

const TeamSchedule* week_of(const World& w, const TwoBases& b) {
    for (const TeamSchedule& s : w.team_schedules())
        if (s.head1 == static_cast<std::uint32_t>(b.lead) + 1) return &s;
    return nullptr;
}

// Every order of the week has its men, and they set out from the Office.
void check_crews(const World& w, const TwoBases& b, std::size_t orders) {
    const TeamSchedule* ts = week_of(w, b);
    EXPECT(ts != nullptr);
    if (!ts) return;
    EXPECT(ts->recs.size() >= orders);
    std::set<std::size_t> manned;
    for (const TeamRow& r : ts->rows)
        for (const std::int16_t at : r.slot) {
            if (at <= 0 || r.man1 == 0) continue;
            manned.insert(static_cast<std::size_t>(at) - 1);
            const Entity& e = w.entities().all()[r.man1 - 1];
            EXPECT(std::abs(static_cast<int>(e.fine_col) - b.office_col) + std::abs(static_cast<int>(e.fine_row) - b.office_row) < 5);
        }
    for (std::size_t i = 0; i < ts->recs.size(); ++i) {
        EXPECT(ts->recs[i].c.order.crew > 0);
        EXPECT(manned.count(i) == 1);
    }
    std::printf("  %zu orders on %zu rows from (%d,%d)\n", ts->recs.size(), ts->rows.size(), b.office_col, b.office_row);
}

}  // namespace

// In a city: booked, saved, loaded, and the week done with everybody on his job.
GOC_TEST(team_bases_a_week_from_the_base_that_works) {
    NEED_GAME();
    Solo s;
    EXPECT(s.start("new:12345", true));
    World& w = s.w;
    EXPECT(w.fix_original_bugs());
    const TwoBases b = two_bases(w, human_gang_idx(w));
    EXPECT(b.lead != SIZE_MAX);
    if (b.lead == SIZE_MAX) return;
    const Jobs j = find_jobs(w, b);
    EXPECT(j.found);
    if (!j.found) return;
    EXPECT_EQ(w.plan_assign(b.g, b.lead, j.area), kRefusalNone);
    w.set_fix_original_bugs(false);
    EXPECT_EQ(w.plan_assign(b.g, b.lead, j.one), kRefusalNotEnoughPeople);
    w.set_fix_original_bugs(true);
    EXPECT_EQ(w.plan_assign(b.g, b.lead, j.one), kRefusalNone);
    EXPECT_EQ(w.week_plan(b.g).entries.size(), 2u);
    const int dial = w.team_time_used(b.g, b.lead);
    EXPECT(dial > 0);
    const std::string file = goctest::temp_fixture("team_bases");
    EXPECT(save_world_state(w, s.pc.session.scene_name, file));
    for (const bool loaded : {false, true}) {
        if (loaded) EXPECT(s.pc.session.start_save(file, 1, 1, "T. Bell").started);
        EXPECT(w.fix_original_bugs());
        auto& mine = const_cast<std::vector<GangDef>&>(w.gangs())[b.g];
        EXPECT(mine.hq_col == b.hq_col && mine.hq_row == b.hq_row);
        EXPECT_EQ(w.team_time_used(b.g, b.lead), dial);
        const int week = static_cast<int>(w.week());
        w.begin_working_week();
        w.advance(w.scheduler().tick_seconds());
        check_crews(w, b, 3);
        w.scheduler().set_speed_level(4);
        std::size_t handed = 0, done = 0, all = 0;
        for (int guard = 0; !w.planning() && w.outcome() == Outcome::None && guard < 400000; ++guard) {
            if (const TeamSchedule* ts = week_of(w, b); ts && !ts->recs.empty()) {
                all = ts->recs.size();
                handed = static_cast<std::size_t>(std::count_if(ts->recs.begin(), ts->recs.end(), [](const TeamRecord& r) { return r.handed; }));
                done = static_cast<std::size_t>(std::count_if(ts->recs.begin(), ts->recs.end(), [](const TeamRecord& r) { return r.done; }));
            }
            w.advance(0.25);
        }
        EXPECT_EQ(static_cast<int>(w.week()), week + 1);
        EXPECT(all >= 3 && handed == all);   // nobody's order was dropped
        std::printf("  %s: %zu of %zu orders handed out, %zu done\n", loaded ? "loaded" : "played on", handed, all, done);
    }
    fs::remove(file);
}

// A preferred man sets out from the base his booking was counted from: with two orders the older one picks it
// (0x4909B4 sorts his records as 0x491BCB does). He used to go by the newer one.
GOC_TEST(team_bases_a_preferred_man_sets_out_where_he_was_booked) {
    NEED_GAME();
    for (const bool office_first : {false, true}) {
        Solo s;
        EXPECT(s.start("new:12345", false));
        World& w = s.w;
        const TwoBases b = two_bases(w, human_gang_idx(w));
        EXPECT(b.lead != SIZE_MAX);
        if (b.lead == SIZE_MAX) return;
        std::size_t man = SIZE_MAX;
        for (std::size_t i = 0; i < w.entities().all().size(); ++i)
            if (w.entities().all()[i].crew_leader_index1 == b.lead + 1 && w.entities().all()[i].raw_tag == 29) man = i;
        EXPECT(man != SIZE_MAX);
        if (man == SIZE_MAX) return;
        // One block beside the base he belongs to, then one more than half the way to the other base.
        const int col = office_first ? b.office_col : b.hq_col, row = office_first ? b.office_row : b.hq_row,
                  to_col = office_first ? b.hq_col : b.office_col, to_row = office_first ? b.hq_row : b.office_row;
        for (const Order& o : {explore(w, col, row, 1, 1), explore(w, col + (to_col - col) * 3 / 5, row + (to_row - row) * 3 / 5, 1, 1)}) {
            const int answer = w.plan_assign(b.g, man, o);
            EXPECT_EQ(answer, kRefusalNone);
            if (answer != kRefusalNone) std::printf("  refused: %d\n", answer);
        }
        w.begin_working_week();
        const Entity& e = w.entities().all()[man];
        std::printf("  he sets out from (%u,%u), his older order is at (%d,%d)\n", e.fine_col, e.fine_row, col, row);
        EXPECT(std::abs(static_cast<int>(e.fine_col) - col) + std::abs(static_cast<int>(e.fine_row) - row) < 5);
    }
}

// Two players, both with two bases: the same answers, dials and city on both PCs, through a whole week.
GOC_TEST(team_bases_a_match_stays_the_same_on_both_pcs) {
    NEED_GAME();
    MatchRules r = rules("new:12345");
    r.hoods = 10;
    std::array<Jobs, 2> jobs;
    r.fix_original_bugs = true;
    for (const bool rehearsal : {true, false}) {   // the first match only finds the jobs
        Lan lan;
        Pc &host = lan.add(), &guest = lan.add();
        const bool started = open_lobby(lan, host, {&guest}, r) && start_playing(lan, host, {&guest});
        EXPECT(started);
        if (!started) return;
        std::array<TwoBases, 2> base;
        for (Pc* p : {&host, &guest})
            for (int g = 0; g < 2; ++g) base[static_cast<std::size_t>(g)] = two_bases(p->world, g);
        EXPECT(base[0].lead != SIZE_MAX && base[1].lead != SIZE_MAX);
        if (base[0].lead == SIZE_MAX || base[1].lead == SIZE_MAX) return;
        if (rehearsal) {
            for (std::size_t g = 0; g < 2; ++g) jobs[g] = find_jobs(host.world, base[g]);
            EXPECT(jobs[0].found && jobs[1].found);
            if (!jobs[0].found || !jobs[1].found) return;
            continue;
        }
        EXPECT(same_city(host, guest));
        for (Pc* p : {&host, &guest}) {
            const auto g = static_cast<std::size_t>(p->game.seat());
            for (const Order* o : {&jobs[g].area, &jobs[g].one}) {
                IssueOrderCmd c;
                c.gang = static_cast<std::uint32_t>(g);
                c.unit = static_cast<std::uint32_t>(base[g].lead);
                c.order = *o;
                CmdResult now = p->cmd.issue_order(c);
                if (now.pending && lan.run(1000, [&] { return !p->results.empty(); })) now = p->results[0].result;
                p->results.clear();
                EXPECT(now.ok && now.refusal == kRefusalNone);
                if (!now.ok) std::printf("  seat %zu: refusal %d, %s\n", g, now.refusal, now.reason.c_str());
            }
        }
        lan.pass(200);
        for (std::size_t g = 0; g < 2; ++g) {
            EXPECT_EQ(host.world.week_plan(g).entries.size(), 2u);
            const int dial = host.world.team_time_used(g, base[g].lead);
            EXPECT(dial > 0 && dial == guest.world.team_time_used(g, base[g].lead));
        }
        EXPECT(same_city(host, guest) && host.trace == guest.trace);
        EXPECT(begin_all(lan, {&host, &guest}));
        EXPECT(to_next_book(lan, host, {&host, &guest}));
        lan.pass(300);
        EXPECT(playing(host) && playing(guest) && same_city(host, guest) && host.game.match()->stopped().empty());
    }
}
