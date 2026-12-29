// Winning and losing, and what a saved game must hold, B15, B16, B54, B55.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/gang_host.h"
#include "core/police/justice.h"
#include "core/rules/custom_rules.h"
#include "core/sim/gang.h"
#include "core/sim/world.h"
#include "custom_rig.h"
#include "game/command_log.h"
#include "test_framework.h"

namespace {
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Outcome;
using goc::core::Rule;
using goc::core::World;
using goctest::CustomRig;

constexpr const char* kSkip = "  (skipped: no install)\n";

void goal(World& w, int type, std::int64_t money, int week) {
    goc::core::VictoryInfo v = w.victory();
    v.type = type;
    v.target_blocks = 0;
    v.target_assets = money;
    v.target_weeks = week;
    w.set_victory(v);
}

void kill_boss(World& w, std::size_t g) {
    const std::uint32_t boss = w.designated_boss_index1(g);
    EXPECT(boss != 0);
    if (boss) w.debug_kill_person(boss, 2);
}

// A match of three in a new city of four gangs, saved in `a` and opened again in `b`.
struct Pair {
    CustomRig a, b;
    std::filesystem::path file;
    explicit Pair(const char* name) : a((std::string(name) + "_a").c_str()), b((std::string(name) + "_b").c_str()),
                                      file(goctest::temp_fixture(name)) {}
    bool start() {
        const auto rules = goctest::rules_with({{Rule::Gangs, 4}, {Rule::People, 500}});
        a.world.set_custom_players(3);
        if (!a.city(31, &rules)) return false;
        a.world.set_custom_players(0);
        if (!a.world.set_human_gangs(3)) return false;
        a.world.set_local_gang(0);
        a.world.set_planning_enabled(true);
        a.world.enter_planning();
        return true;
    }
    bool reopen() {
        if (!goc::core::save_world_state(a.world, a.session->scene_name, file.string())) return false;
        const bool ok = b.session->start_save(file.string(), 1, 1, "").started;
        std::error_code ec;
        std::filesystem::remove(file, ec);
        b.world.set_local_gang(1);
        b.world.set_planning_enabled(true);
        return ok;
    }
    bool same() const { return goc::game::replay_state_hash(a.world) == goc::game::replay_state_hash(b.world); }
};
}  // namespace

// B09, B16: two players and no other gang: the week's end reads no third gang, and the one left has won at once.
GOC_TEST(b16_the_last_player_left_wins_the_same_week) {
    for (const int gangs : {2, 4}) {
        CustomRig rig("b16");
        if (!rig.ok) { std::printf(kSkip); return; }
        const auto rules = goctest::rules_with({{Rule::Gangs, gangs}, {Rule::People, 500}});
        EXPECT(rig.city(11, &rules));
        World& w = rig.world;
        EXPECT_EQ(w.gangs().size(), static_cast<std::size_t>(gangs));
        EXPECT(w.set_human_gangs((1u << gangs) - 1u));
        rig.weeks(1, 24);
        EXPECT(w.outcome() == Outcome::None);
        for (std::size_t g = 1; g < w.gangs().size(); ++g) kill_boss(w, g);
        rig.weeks(1, 24);
        EXPECT(w.outcome_for(0) != Outcome::None && w.outcome_for(0) == w.outcome());
        for (int g = 1; g < gangs; ++g) EXPECT(w.outcome_for(g) != w.outcome_for(0) && w.outcome_for(g) != Outcome::None);
    }
}

// B15: 0x43B370 counts a gang whose leader is dead as nothing, so the richest of the living wins.
GOC_TEST(b15_a_dead_leaders_money_wins_nothing) {
    for (const int type : {3, 2}) {
        CustomRig rig("b15");
        if (!rig.ok) { std::printf(kSkip); return; }
        const auto rules = goctest::rules_with({{Rule::People, 500}});
        EXPECT(rig.city(11, &rules));
        World& w = rig.world;
        EXPECT(w.set_human_gangs(0b0111));
        for (std::size_t g = 0; g < 4; ++g) w.debug_set_gang_cash(g, g == 1 ? 200000 : g == 0 ? 60000 : 20000);
        goal(w, type, 100000, static_cast<int>(w.week()) + 1);
        kill_boss(w, 1);
        rig.weeks(1, 24);
        const Outcome rich = w.outcome_for(1), next = w.outcome_for(0);
        std::printf("  goal %d: the dead leader %d, the richest living player %d\n", type, static_cast<int>(rich), static_cast<int>(next));
        EXPECT(rich != Outcome::None && !goc::core::outcome_is_win(rich));
        if (type == 3) EXPECT(goc::core::outcome_is_win(next));
    }
}

// B54: the goods in a warehouse are in the save, and the next week's goods find the same room in both games.
GOC_TEST(b54_a_warehouse_keeps_its_goods_in_the_save) {
    Pair p("b54");
    if (!p.a.ok) { std::printf(kSkip); return; }
    EXPECT(p.start());
    World& w = p.a.world;
    auto& cells = const_cast<CityGrid&>(*w.grid()).cells_mutable();
    std::uint32_t man = 0;
    for (std::size_t i = 0; i < w.entities().all().size() && !man; ++i) {
        const Entity& e = w.entities().all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == 0 && e.raw_tag == 29) man = static_cast<std::uint32_t>(i) + 1;
    }
    std::size_t at = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size() && at == SIZE_MAX; ++i)
        if (cells[i].type == 6) at = i;
    EXPECT(at != SIZE_MAX && man != 0);
    if (at == SIZE_MAX || !man) return;
    goc::core::set_gang_host(const_cast<CityGrid&>(*w.grid()), cells[at], 0);
    cells[at].runner_entity = man;
    cells[at].order_flags = static_cast<std::uint16_t>(cells[at].order_flags | 0x100);
    const auto spill = [](World& x, std::int32_t liquor, std::int32_t stolen, std::int32_t cfeit) {   // the week's end, 0x41E260
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(x.gangs());
        gangs[0].depot.inbox = {liquor, stolen, cfeit};
        goc::core::weekly_depot_pass(gangs, const_cast<CityGrid*>(x.grid()), const_cast<goc::data::EconState*>(x.econ_state()), nullptr);
    };
    spill(w, 8000, 3000, 900);
    EXPECT(cells[at].biz_stock_liquor > 0);
    EXPECT(p.reopen());
    const auto stock = [at](const World& x) {
        const Cell& c = x.grid()->cells()[at];
        return std::vector<std::uint32_t>{c.biz_stock_liquor, c.biz_stock_stolen, c.biz_stock_cfeit};
    };
    EXPECT(stock(p.b.world) == stock(w));
    EXPECT(p.same());
    spill(w, 200000, 200000, 200000);
    spill(p.b.world, 200000, 200000, 200000);
    EXPECT(stock(p.b.world) == stock(w));
    EXPECT(p.same());
}

// B55: a prisoner the week's end has tested is not tested again by Assault, in the copy of the city either.
GOC_TEST(b55_a_prisoner_is_tested_once_a_week_in_every_copy) {
    Pair p("b55");
    if (!p.a.ok) { std::printf(kSkip); return; }
    EXPECT(p.start());
    World& w = p.a.world;
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t captor = 0, captive = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 28) continue;
        if (!captor && e.gang == 0) captor = static_cast<std::uint32_t>(i) + 1;
        if (!captive && e.gang == 2) captive = static_cast<std::uint32_t>(i) + 1;
    }
    EXPECT(captor && captive);
    if (!captor || !captive) return;
    all[captive - 1].loyalty = 180;
    for (std::size_t g = 0; g < 4; ++g) all[captive - 1].attitude_hostility[g] = all[captive - 1].attitude_fear[g] = 128;
    all[captor - 1].skills_aux[1] = 60;
    goc::core::Abduction ab;
    ab.captor_index1 = captor;
    ab.captive_index1 = captive;
    ab.held = true;
    w.orders().abductions_mutable().push_back(ab);
    w.debug_run_weekly_knowledge();
    EXPECT(w.orders().abductions()[0].checked_this_week);
    EXPECT(p.reopen());
    EXPECT(p.b.world.orders().abductions().size() == 1 && p.b.world.orders().abductions()[0].checked_this_week);
    for (int k = 0; k < 3; ++k) {
        goc::game::CommandRecord rec;
        rec.seat = 0;
        rec.id = goc::game::CmdId::SetPrisonerAction;
        rec.payload = goc::game::SetPrisonerActionCmd{0, goc::core::kPrisonerAssault, 0};
        const auto x = goc::game::apply_seat_record(*p.a.cmd, p.a.world, 0, rec), y = goc::game::apply_seat_record(*p.b.cmd, p.b.world, 0, rec);
        EXPECT(x.ok == y.ok);
        EXPECT(p.same());
    }
}
