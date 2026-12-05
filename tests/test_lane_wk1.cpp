// (2026-12-01, for 1.3): the week planners run at "Begin the Working
// Week", as in retail. The
// planning-end driver 0x7669D0 runs the human turn 0x6D6860 (the stance commit
// 0x6DDE60, the team commits, the ledger zero @0x6D6AA2), then the AI think
// 0x6D6070 per rival, then the supply flows, and only then releases the sim
// (0x738C50). Runtime: c10_wars_front_run2_log.txt (2026-11-16) logs every week the
// Begin box's thumb-up click, then 0x6D6860 and the 0x6D6070s ~1 s later at sim
// t = 0, the rollover minutes earlier. The recode ran them inside the rollover.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::World;

namespace {

bool wk1_load_scene1(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

int wk1_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

int wk1_rival(const World& w, int h) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (static_cast<int>(g) != h && w.gangs()[g].active && !w.gangs()[g].human)
            return static_cast<int>(g);
    return -1;
}

// Scene1, a short week, played to the week-1 rollover (parked in planning when
// `planning`).
bool wk1_roll_to_week1(World& w, bool planning) {
    if (!wk1_load_scene1(w)) return false;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(planning);
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == 0 && budget-- > 0) w.advance(ts);
    return w.week() == 1 && w.planning() == planning;
}

std::vector<long long> wk1_rival_cash(const World& w, int h) {
    std::vector<long long> v;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (static_cast<int>(g) != h) v.push_back(static_cast<long long>(w.gangs()[g].cash));
    return v;
}

}  // namespace

// A War set on the diplomacy page during the planning window reaches the
// rival's stance machine (0x6DD950's pressure term reads the human's live byte)
// at this Begin, not a week later; before Begin nothing has read it.
GOC_TEST(wk1_war_declared_in_planning_is_read_by_rival_stance_machine_at_begin) {
    World a, b;
    if (!wk1_roll_to_week1(a, true) || !wk1_roll_to_week1(b, true)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int h = wk1_human(a);
    const int r = wk1_rival(a, h);
    EXPECT(h >= 0 && r >= 0);
    if (h < 0 || r < 0) return;
    const auto hr = static_cast<std::size_t>(h), rr = static_cast<std::size_t>(r);
    EXPECT(a.gangs()[hr].stance[rr] != goc::core::kStanceWar);
    a.set_player_stance(hr, rr, goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(a.gangs()[hr].stance[rr]),
              static_cast<int>(goc::core::kStanceWar));
    // Planning: the rival has not thought yet (same book in both worlds).
    a.advance(0.25);
    EXPECT_EQ(static_cast<int>(a.gangs()[rr].hostility[hr]),
              static_cast<int>(b.gangs()[rr].hostility[hr]));
    const std::uint32_t ta = a.debug_ai_think_runs();
    a.begin_working_week();
    b.begin_working_week();
    EXPECT_EQ(a.debug_ai_think_runs(), ta + 1);
    // The human's War survives his own commit (pending = live)...
    EXPECT_EQ(static_cast<int>(a.gangs()[hr].stance[rr]),
              static_cast<int>(goc::core::kStanceWar));
    // ...and the rival's pressure row read it: more hostility than without it.
    const int ha = a.gangs()[rr].hostility[hr], hb = b.gangs()[rr].hostility[hr];
    std::printf("  rival g%d hostility to g%d after Begin: war %d, no war %d\n", r, h, ha, hb);
    if (hb < 255) EXPECT(ha > hb);
}

// The rivals' funds stand still through the planning window (their buys / hires
// / set-ups happen at Begin), and a parked week the player leaves alone reaches
// the street in the same state as an unparked one (the headless sequence): the
// same cash, hostility and save image.
GOC_TEST(wk1_rival_funds_unchanged_through_planning_and_parked_equals_unparked) {
    World p, q;
    if (!wk1_roll_to_week1(p, true) || !wk1_roll_to_week1(q, false)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int h = wk1_human(p);
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::vector<long long> at_halt = wk1_rival_cash(p, h);
    const std::uint32_t runs = p.debug_ai_think_runs();
    for (int i = 0; i < 20; ++i) p.advance(0.25);   // parked pumps
    EXPECT(wk1_rival_cash(p, h) == at_halt);
    EXPECT_EQ(p.debug_ai_think_runs(), runs);
    // The unparked world planned at its rollover's tail: one think per week.
    EXPECT_EQ(q.debug_ai_think_runs(), runs + 1);
    p.begin_working_week();
    EXPECT_EQ(p.debug_ai_think_runs(), runs + 1);
    const std::vector<long long> after = wk1_rival_cash(p, h);
    const std::vector<long long> unparked = wk1_rival_cash(q, h);
    bool moved = false;
    for (std::size_t i = 0; i < after.size(); ++i) moved = moved || after[i] != at_halt[i];
    std::printf("  rival cash at the halt / after Begin / unparked:");
    for (std::size_t i = 0; i < after.size(); ++i)
        std::printf(" %lld/%lld/%lld", at_halt[i], after[i], unparked[i]);
    std::printf("\n");
    EXPECT(moved);
    EXPECT(after == unparked);
    // Parked == unparked: the same money, the same books, the same save image.
    // Golden / Q1 / headless play the unparked path, players the parked one.
    for (std::size_t g = 0; g < p.gangs().size(); ++g) {
        EXPECT_EQ(p.gangs()[g].ledger.net(), q.gangs()[g].ledger.net());
        EXPECT_EQ(static_cast<long long>(p.gangs()[g].cash),
                  static_cast<long long>(q.gangs()[g].cash));
        for (std::size_t i = 0; i < 4; ++i) {
            if (p.gangs()[g].hostility[i] != q.gangs()[g].hostility[i])
                std::printf("  hostility g%zu->g%zu parked %d unparked %d\n", g, i,
                            static_cast<int>(p.gangs()[g].hostility[i]),
                            static_cast<int>(q.gangs()[g].hostility[i]));
            EXPECT_EQ(static_cast<int>(p.gangs()[g].hostility[i]),
                      static_cast<int>(q.gangs()[g].hostility[i]));
        }
    }
    const auto hp = goc::core::debug_save_section_hashes(p);
    const auto hq = goc::core::debug_save_section_hashes(q);
    EXPECT_EQ(hp.size(), hq.size());
    for (std::size_t i = 0; i < hp.size() && i < hq.size(); ++i) {
        if (hp[i].first == "hdr_meta") continue;
        if (hp[i].second != hq[i].second)
            std::printf("  section %s differs (parked vs unparked)\n", hp[i].first.c_str());
        EXPECT(hp[i].second == hq[i].second);
    }
}

// A planning-window purchase posts to the live ledger block, which the Finances
// fill 0x51FA90 reads, and is zeroed at Begin (0x6D6860 @0x6D6AA2): it shows that
// week and is never part of next week's levy base (gang_finance.cpp, led.net()).
GOC_TEST(wk1_planning_purchase_shows_that_week_and_is_not_levied) {
    World a, b;
    if (!wk1_roll_to_week1(a, true) || !wk1_roll_to_week1(b, true)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int h = wk1_human(a);
    EXPECT(h >= 0);
    if (h < 0) return;
    const auto hg = static_cast<std::size_t>(h);
    const auto closed = a.gangs()[hg].ledger;   // the closed week, live in planning
    EXPECT_EQ(closed.net(), a.last_week().gang_ledgers[hg].net());
    const long long cash0 = static_cast<long long>(a.gangs()[hg].cash);
    const int price = World::armory_price(0);
    EXPECT(a.buy_armory(hg, 0));
    EXPECT_EQ(static_cast<long long>(a.gangs()[hg].cash), cash0 - price);
    // The buy books no ledger lane (0x683800 / 0x684660 touch +0x514 only), so the
    // planning-window posting is staged on the +0x500 lane the way its retail writer does
    // (the Bribe exec 0x4DD6A0 @0x4DD709-@0x4DD71F: +0x514 -= bribe, +0x500 += bribe).
    EXPECT_EQ(a.gangs()[hg].ledger.purchases_paid, closed.purchases_paid);
    const_cast<std::vector<goc::core::GangDef>&>(a.gangs())[hg].ledger.purchases_paid += price;
    EXPECT_EQ(a.gangs()[hg].ledger.purchases_paid, closed.purchases_paid + price);
    a.begin_working_week();
    b.begin_working_week();
    EXPECT_EQ(a.gangs()[hg].ledger.purchases_paid, 0);
    EXPECT_EQ(a.gangs()[hg].ledger.net(), 0);
    // The week after: the same block and levy as the world that bought nothing.
    const double ts = a.scheduler().tick_seconds();
    int budget = 4000;
    while (a.week() == 1 && budget-- > 0) a.advance(ts);
    budget = 4000;
    while (b.week() == 1 && budget-- > 0) b.advance(ts);
    EXPECT(a.week() == 2 && b.week() == 2);
    const auto& la = a.gangs()[hg].ledger;
    const auto& lb = b.gangs()[hg].ledger;
    std::printf("  week-2 rollover: purchases %lld / %lld, levy base %lld / %lld\n",
                static_cast<long long>(la.purchases_paid),
                static_cast<long long>(lb.purchases_paid),
                static_cast<long long>(la.levy_base), static_cast<long long>(lb.levy_base));
    EXPECT_EQ(la.purchases_paid, lb.purchases_paid);
    EXPECT_EQ(la.levy_base, lb.levy_base);
}

// A save taken in the planning window (GOCS v114) has the planners still to run:
// loading it and pressing Begin plans exactly once, as the unsaved world does.
GOC_TEST(wk1_planning_save_load_begin_plans_once) {
    World w;
    if (!wk1_roll_to_week1(w, true)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int h = wk1_human(w);
    const std::string tmp = goctest::temp_fixture("goc_wk1_planning_save");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(wk1_load_scene1(w2));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT(w2.planning());
    EXPECT_EQ(w2.debug_ai_think_runs(), 0u);
    w.begin_working_week();
    w2.begin_working_week();
    EXPECT_EQ(w2.debug_ai_think_runs(), 1u);
    EXPECT(wk1_rival_cash(w2, h) == wk1_rival_cash(w, h));
    const double ts = w2.scheduler().tick_seconds();
    for (int i = 0; i < 50; ++i) w2.advance(ts);
    EXPECT_EQ(w2.debug_ai_think_runs(), 1u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A pre-v114 save taken in the planning window planned at its rollover (the old
// order): its Begin commits the human's teams and plans nothing more.
GOC_TEST(wk1_pre_v114_planning_save_loads_without_a_second_plan) {
    World w;
    if (!wk1_roll_to_week1(w, true)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int h = wk1_human(w);
    const std::string tmp = goctest::temp_fixture("goc_wk1_pre114_save");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(b, 108));
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    World w2;
    EXPECT(wk1_load_scene1(w2));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT(w2.planning());
    const std::vector<long long> before = wk1_rival_cash(w2, h);
    w2.begin_working_week();
    EXPECT(!w2.planning());
    EXPECT_EQ(w2.debug_ai_think_runs(), 0u);
    EXPECT(wk1_rival_cash(w2, h) == before);
    const double ts = w2.scheduler().tick_seconds();
    for (int i = 0; i < 50; ++i) w2.advance(ts);
    EXPECT_EQ(w2.debug_ai_think_runs(), 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The opening window: a session that boots parked plans at its first Begin and
// not again at the first pump (the opening-plan path is for unparked sessions).
GOC_TEST(wk1_opening_window_plans_once_at_begin) {
    World w;
    if (!wk1_load_scene1(w)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    w.set_ticks_per_week(500);
    w.set_planning_enabled(true);
    w.enter_planning();
    EXPECT_EQ(w.debug_ai_think_runs(), 0u);
    w.begin_working_week();
    EXPECT_EQ(w.debug_ai_think_runs(), 1u);
    w.advance(0.0);
    // An unparked boot plans its opening window at the first pump: the same state.
    World u;
    EXPECT(wk1_load_scene1(u));
    u.set_ticks_per_week(500);
    u.scheduler().set_speed_level(0);
    u.advance(0.0);
    EXPECT_EQ(u.debug_ai_think_runs(), 1u);
    const auto hw = goc::core::debug_save_section_hashes(w);
    const auto hu = goc::core::debug_save_section_hashes(u);
    EXPECT_EQ(hw.size(), hu.size());
    for (std::size_t i = 0; i < hw.size() && i < hu.size(); ++i) {
        if (hw[i].first == "hdr_meta") continue;
        if (hw[i].second != hu[i].second)
            std::printf("  section %s differs (parked vs unparked boot)\n", hw[i].first.c_str());
        EXPECT(hw[i].second == hu[i].second);
    }
    const double ts = w.scheduler().tick_seconds();
    for (int i = 0; i < 20; ++i) w.advance(ts);
    EXPECT_EQ(w.debug_ai_think_runs(), 1u);
}
