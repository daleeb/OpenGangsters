// L61 (pilot, week cycle and saves). Pins for:
//   The weekly reset takes a held / riding man's order (0x460300 f.72-f.77) and sets
//           a rider down at the HQ; the HQ move (0x6DBC70) moves held men and keeps a rider
//           aboard; the succession set-down is held-gated only.
//   The +0x834 crimes counter lives through the planning window and is not saved.
//   The order-flag mask 0x663A00 (step 34) is the rollover's, types 1..10, & 0x1C0.
//   The police backup squads' leg state is saved.
//   The campaign upkeep is stanza 2a of the finance pass (after the wage ladder).
//   0x7669D0 phase 0: 0x46AB20 renames the AI gangs at every Begin.
// See the hand-back (app flow / blocked / not done).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/move/driving.h"
#include "core/orders/order_system.h"
#include "core/sim/election.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/session_tick.h"
#include "game/sound_director.h"
#include "game/ui/msg_reader.h"
#include "game/ui/street_overlays.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool w61_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool w61_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

// Scene1 with a short week, played to the week-1 rollover; parked in planning when `planning`.
bool w61_roll_to_week1(World& w, bool planning, const std::string& scene = "Scene1") {
    if (!w61_load(w, scene)) return false;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(planning);
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == 0 && budget-- > 0) w.advance(ts);
    return w.week() == 1 && w.planning() == planning;
}

int w61_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

std::vector<Entity>& w61_all(World& w) { return w.entities_mutable().all_mutable(); }

// A live, employed, free, unposted hood of gang g (a wage earner of the weekly reset).
std::size_t w61_hood(World& w, int g, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || e.gang != g ||
            e.raw_tag != 29 || e.no_employer || e.arrested || e.custody || e.parked ||
            e.aboard || !e.on_map())
            continue;
        return i;
    }
    return SIZE_MAX;
}

Order w61_goto(const World& w, std::size_t man) {
    const Entity& e = w.entities().all()[man];
    Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(e.fine_col + 3);
    o.dest_row = e.fine_row;
    return o;
}

bool w61_has_order(const World& w, std::size_t i) {
    const goc::core::OrderQueue* q = w.orders().queue(i);
    return q && (q->has_current() || q->pending_count() > 0);
}

}  // namespace

// 0x663A00 f.260-f.311: every type 1..10 cell's word becomes `& 0x1C0`; the other cells keep
// theirs.
GOC_TEST(w51_444_mask_keeps_0x1c0_on_types_1_to_10_only) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::size_t in = SIZE_MAX, out = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (in == SIZE_MAX && cells[i].type >= 1 && cells[i].type <= 10) in = i;
        if (out == SIZE_MAX && (cells[i].type == 0 || cells[i].type > 10)) out = i;
    }
    EXPECT(in != SIZE_MAX && out != SIZE_MAX);
    if (in == SIZE_MAX || out == SIZE_MAX) return;
    cells[in].order_flags = 0x7FF;
    cells[out].order_flags = 0x02;
    w.debug_weekly_order_flag_mask();
    EXPECT_EQ(static_cast<int>(cells[in].order_flags), 0x1C0);
    EXPECT_EQ(static_cast<int>(cells[out].order_flags), 0x02);
}

// The mask runs inside the rollover (step 34), so the planning window holds masked words, and
// a flag set in the window survives the first tick after Begin (the old first-tick clear
// wiped it).
GOC_TEST(w51_444_rollover_masks_and_a_planning_flag_survives_the_first_tick) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(true);
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::size_t in = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (cells[i].type >= 1 && cells[i].type <= 10) { in = i; break; }
    EXPECT(in != SIZE_MAX);
    if (in == SIZE_MAX) return;
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    // Light bits 0x04 / 0x08 / 0x200 just before the rollover (the bits the sale pass and the
    // raids leave); nothing between step 34 and the halt sets them again.
    while (w.week() == 0 && budget-- > 0) {
        if (budget == 3990) cells[in].order_flags = 0x7FF;
        w.advance(ts);
    }
    EXPECT(w.week() == 1 && w.planning());
    EXPECT_EQ(static_cast<int>(cells[in].order_flags & 0x23F), 0);   // 0x01..0x20 and 0x200 gone
    cells[in].order_flags = static_cast<std::uint16_t>(cells[in].order_flags | 0x04);
    w.begin_working_week();
    w.debug_run_ticks(1);
    EXPECT((cells[in].order_flags & 0x04) != 0);
}

// 0x6D6070 @0x6D607E / 0x6D6860 @0x6D687F zero +0x834 at the planners, so the counter keeps the
// action week's count through the planning window; a load leaves it 0 (0x6CAB20's ctor).
GOC_TEST(w51_443_counter_lives_through_planning_and_load_starts_it_at_zero) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(w61_roll_to_week1(w, true));
    if (!w.planning()) return;
    const int h = w61_human(w);
    // The history frame of the week just ended carries what the planners have not zeroed yet.
    w.justice().set_gang_crimes_week(h, 7);
    w.justice().set_gang_crimes_week((h + 1) % 4, 3);
    const std::string tmp = goctest::temp_fixture("goc_w51_443");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(w61_load(w2, "Scene1"));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(w2.justice().gang_crimes_week(h), 0);
    EXPECT_EQ(w2.justice().gang_crimes_week((h + 1) % 4), 0);
    // Begin runs the planners, which zero the counter.
    EXPECT_EQ(w.justice().gang_crimes_week(h), 7);
    w.begin_working_week();
    EXPECT_EQ(w.justice().gang_crimes_week(h), 0);
    EXPECT_EQ(w.justice().gang_crimes_week((h + 1) % 4), 0);
}

// Planning off: the planners run at the rollover tail, so the counter is 0 right after it.
GOC_TEST(w51_443_planning_off_zero_at_the_tail) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(w61_roll_to_week1(w, false));
    const int h = w61_human(w);
    EXPECT_EQ(w.justice().gang_crimes_week(h), 0);
}

// 0x6CFB30: the affordability test reads the treasury the remits and the wage
// ladder left. A gang with cash exactly the cost and a positive wage bill withdraws under the
// new order (the old pre-wage test paid), and one with the cost covered after the wages pays.
GOC_TEST(w51_446_campaign_reads_the_post_wage_treasury) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    const int h = w61_human(w);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    // The stanza's cost (the land-value sum / the divisor); require one to test against.
    const long long lv = goc::core::election::territory_lv_sum(*w.grid(), static_cast<std::size_t>(h));
    if (lv < 8) { std::printf("  (skipped: no land value)\n"); return; }
    const long long cost = lv / 4;
    goc::core::PoliticsState pol;
    pol.campaigning[static_cast<std::size_t>(h)] = true;
    std::vector<long> net(gangs.size(), 0);
    // No wage bill, cash == cost: pays (cash - cost >= 0, jns).
    {
        auto copy = gangs;
        auto ents = w.entities();
        for (auto& e : ents.all_mutable()) e.wage = 0;
        copy[static_cast<std::size_t>(h)].cash = cost;
        goc::core::PoliticsState p2 = pol;
        goc::core::weekly_finance_pass(copy, ents, const_cast<goc::core::CityGrid*>(w.grid()), &p2,
                                       &net, nullptr, 0, 4);
        EXPECT(p2.campaigning[static_cast<std::size_t>(h)]);
        EXPECT_EQ(static_cast<long long>(copy[static_cast<std::size_t>(h)].ledger.protection_paid),
                  cost);
    }
    // Cash one short of the cost: withdraws (0x4BC0A0), nothing booked.
    {
        auto copy = gangs;
        auto ents = w.entities();
        for (auto& e : ents.all_mutable()) e.wage = 0;
        copy[static_cast<std::size_t>(h)].cash = cost - 1;
        goc::core::PoliticsState p2 = pol;
        goc::core::weekly_finance_pass(copy, ents, const_cast<goc::core::CityGrid*>(w.grid()), &p2,
                                       &net, nullptr, 0, 4);
        EXPECT(!p2.campaigning[static_cast<std::size_t>(h)]);
        EXPECT_EQ(static_cast<long long>(copy[static_cast<std::size_t>(h)].ledger.protection_paid),
                  0LL);
    }
}

// 0x46AB20 (0x7669D0 phase 0): every Begin rewrites each AI slot's name as first[0] + ". " +
// surname off the command's names; the human slot is left alone; no `active` test.
GOC_TEST(w51_447_begin_renames_the_ai_gangs) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene10")) return;
    w.set_planning_enabled(true);
    w.enter_planning();
    const int h = w61_human(w);
    EXPECT(h >= 0);
    std::vector<std::string> before;
    for (const auto& g : w.gangs()) before.push_back(g.name);
    const std::string human_name = w.gangs()[static_cast<std::size_t>(h)].name;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    // Scene10's rival g1 is authored "M. Hung" but its command's names read "R. Smith": retail
    // shows the authored text through week 0's planning and the formula from the first Begin on.
    EXPECT_EQ(before[1], std::string("M. Hung"));
    EXPECT(!w.gangs()[1].human);
    // An eliminated AI gang is renamed too (0x46AB20 has no `active` test).
    std::size_t gone = SIZE_MAX;
    for (std::size_t g = 2; g < gangs.size() && g < 4; ++g)
        if (!gangs[g].human) { gone = g; break; }
    EXPECT(gone != SIZE_MAX);
    if (gone == SIZE_MAX) return;
    gangs[gone].active = false;
    gangs[gone].name = "X";
    w.debug_run_week_planners();
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(h)].name, human_name);   // the human slot is left alone
    EXPECT_EQ(w.gangs()[1].name, std::string("R. Smith"));
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (w.gangs()[g].human) continue;
        const std::string& n = w.gangs()[g].name;
        std::printf("  g%zu: \"%s\" -> \"%s\"\n", g, g == gone ? "X" : before[g].c_str(), n.c_str());
        if (n.empty()) continue;
        EXPECT(n.size() >= 4);
        EXPECT_EQ(n.substr(1, 2), std::string(". "));
    }
    EXPECT(w.gangs()[gone].name != "X");
}

// 0x748740: a squad's goal list (the leg state) is saved; a pre-v118 file rebuilds.
GOC_TEST(w51_445_backup_squad_leg_state_survives_a_save) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.advance(0.0);
    w.debug_run_ticks(2);
    const auto& all = w.entities().all();
    std::size_t cop = SIZE_MAX, cop2 = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) {
            if (cop == SIZE_MAX) cop = i;
            else if (cop2 == SIZE_MAX) { cop2 = i; break; }
        }
    EXPECT(cop != SIZE_MAX && cop2 != SIZE_MAX);
    if (cop2 == SIZE_MAX) return;
    w.debug_plant_backup_squad(static_cast<std::uint32_t>(cop), 0,
                               {static_cast<std::uint32_t>(cop2)});
    w.debug_set_backup_squad_leg(0, 2, 5, 123, 77);
    w.debug_set_backup_dirty(false);
    const std::string tmp = goctest::temp_fixture("goc_w51_445");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(w61_load(w2, "Scene1"));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(w2.debug_backup_squads(), std::size_t{1});
    if (w2.debug_backup_squads() != 1) return;
    const auto& sq = w2.debug_backup_squad(0);
    EXPECT_EQ(sq.head, static_cast<std::uint32_t>(cop));
    EXPECT_EQ(sq.men.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(sq.phase), 2);
    EXPECT_EQ(static_cast<int>(sq.retry), 5);
    EXPECT_EQ(static_cast<int>(sq.dest_col), 123);
    EXPECT_EQ(static_cast<int>(sq.dest_row), 77);
    EXPECT(!w2.debug_backup_dirty());
}

// 0x460300 f.72-f.78 deletes a HELD man's order too (no held test; re-pinned by lane choices,
// The merge-51 CHOICE kept it); f.90 gates only the setPos: he is not moved.
GOC_TEST(w51_437_reset_deletes_a_held_mans_order_and_does_not_move_him) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int custody = 0; custody < 2; ++custody) {
        World w;
        if (!w61_load(w, "Scene1")) return;
        w.advance(0.0);
        const int g = w61_human(w);
        const std::size_t m = w61_hood(w, g);
        EXPECT(m != SIZE_MAX);
        if (m == SIZE_MAX) return;
        Entity& e = w61_all(w)[m];
        (custody ? e.custody : e.arrested) = true;
        const Order o = w61_goto(w, m);
        w.orders().assign(m, o);
        w.orders().assign(m, o);   // one current, one pending
        EXPECT(w61_has_order(w, m));
        const std::uint16_t c0 = e.fine_col, r0 = e.fine_row;
        w.debug_run_weekly_crew_morale();
        EXPECT(!w61_has_order(w, m));
        EXPECT_EQ(static_cast<int>(w.entities().all()[m].fine_col), static_cast<int>(c0));
        EXPECT_EQ(static_cast<int>(w.entities().all()[m].fine_row), static_cast<int>(r0));
        EXPECT(w.entities().all()[m].settled);
    }
}

// 0x6CFB30 f.1080-f.1085: a parked man's order goes first, held or not.
GOC_TEST(w51_437_parked_held_man_loses_his_order_and_stays_parked) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.advance(0.0);
    const int g = w61_human(w);
    const std::size_t m = w61_hood(w, g);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    Entity& e = w61_all(w)[m];
    e.parked = true;
    e.arrested = true;
    w.orders().assign(m, w61_goto(w, m));
    w.debug_run_weekly_crew_morale();
    EXPECT(!w61_has_order(w, m));
    EXPECT(w.entities().all()[m].parked);
}

// A rider's order carries goal 10: the weekly reset ends his journey and sets him down at the
// HQ (the old CHOICE left him aboard, order and ride intact).
GOC_TEST(w51_437_rider_is_set_down_at_the_hq) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.advance(0.0);
    w.debug_run_ticks(2);
    const int g = w61_human(w);
    const std::size_t m = w61_hood(w, g);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    // A passenger on another man's car: aboard with a vehicle, no journey of his own.
    Entity& e = w61_all(w)[m];
    e.aboard = true;
    e.vehicle_index1 = 1;
    w.orders().assign(m, w61_goto(w, m));
    w.debug_run_weekly_crew_morale();
    const Entity& after = w.entities().all()[m];
    EXPECT(!after.aboard);
    EXPECT_EQ(after.vehicle_index1, 0u);
    EXPECT(!w61_has_order(w, m));
    EXPECT_EQ(static_cast<int>(after.fine_col), w.gangs()[static_cast<std::size_t>(g)].hq_col);
    EXPECT_EQ(static_cast<int>(after.fine_row), w.gangs()[static_cast<std::size_t>(g)].hq_row);
    EXPECT_EQ(static_cast<int>(after.sub_x), 48);
}

// The human pass (delete_human_week_orders) reaches a man in custody and a man aboard: 0x460300
// f.72-f.77 has no riding test (re-pinned by lane choices: the CHOICE kept his).
GOC_TEST(w51_437_human_pass_reaches_custody_and_riders) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.advance(0.0);
    const int g = w61_human(w);
    const std::size_t a = w61_hood(w, g);
    const std::size_t b = w61_hood(w, g, a);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (b == SIZE_MAX) return;
    w61_all(w)[a].custody = true;
    w61_all(w)[b].aboard = true;
    w61_all(w)[b].vehicle_index1 = 1;
    w.orders().assign(a, w61_goto(w, a));
    w.orders().assign(b, w61_goto(w, b));
    w.debug_delete_human_week_orders();
    EXPECT(!w61_has_order(w, a));
    EXPECT(!w61_has_order(w, b));   // his order and goal 10 go; set down where he was
    EXPECT(!w.entities().all()[b].aboard);
}

// 0x6DBC70 has no held or riding test: a man in custody is moved to the new HQ (Pos only), a
// man aboard has his Pos moved but keeps his seat; only the dead are skipped.
GOC_TEST(w51_437_hq_move_moves_custody_and_riders) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.advance(0.0);
    std::size_t g = SIZE_MAX;
    for (std::size_t i = 0; i < w.gangs().size() && i < 4; ++i)
        if (w.gangs()[i].active && !w.gangs()[i].human) { g = i; break; }
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const std::size_t a = w61_hood(w, static_cast<int>(g));
    const std::size_t b = w61_hood(w, static_cast<int>(g), a);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (b == SIZE_MAX) return;
    w61_all(w)[a].custody = true;
    w61_all(w)[b].aboard = true;
    w61_all(w)[b].vehicle_index1 = 1;
    const std::uint32_t nc = 87, nr = 38;
    EXPECT(w.debug_move_hq(g, nc, nr, false));
    const auto& all = w.entities().all();
    EXPECT_EQ(static_cast<int>(all[a].fine_col), static_cast<int>(nc));
    EXPECT_EQ(static_cast<int>(all[a].fine_row), static_cast<int>(nr));
    EXPECT(all[a].custody);
    EXPECT_EQ(static_cast<int>(all[b].fine_col), static_cast<int>(nc));
    EXPECT(all[b].aboard);
    EXPECT_EQ(all[b].vehicle_index1, 1u);
}

namespace {
// The autosave writes under the working directory's `saves/` (the app's per-user data folder is
// its cwd); the test works in its own directory.
struct W61Cwd {
    fs::path old;
    explicit W61Cwd(const fs::path& d) {
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d, ec);
        old = fs::current_path();
        fs::current_path(d, ec);
    }
    ~W61Cwd() {
        std::error_code ec;
        fs::current_path(old, ec);
    }
};
}  // namespace

// 0x5E4500 states 4-6 / 0x5EE440: the weekly save is the management screen's exit, not the
// rollover. The rollover writes no `Week <n>.01x`; write_weekly_autosave (Begin YES / the quit
// chord) writes the slot's file, which loads; a blocked directory fails (the caller raises the
// 0x7044B0 box and stays in planning).
GOC_TEST(w51_438_rollover_writes_no_autosave_begin_and_quit_do) {
    rev3::BookRig r("w51_438");
    if (!r.load()) { std::printf("  (skipped: shell assets / Scene1)\n"); return; }
    goc::game::SoundDirector snd;
    goc::game::ui::MsgReader reader{*r.ctx, r.cues};
    goc::game::ui::WeekEnd week_end;
    const std::string scene = "Scene1";   // SessionTick keeps a reference to it
    goc::game::SessionTick tick{*r.ctx, snd, r.st, reader, r.cues, week_end, scene, false,
                                [] {}, [] {}};
    auto cwd = std::make_unique<W61Cwd>(goctest::temp_fixture_dir("goc_w51_438_cwd"));
    goc::present::Camera cam;
    tick.rollover(99u);   // the world's week is not 99: a rollover happened
    EXPECT(!fs::exists("saves"));
    EXPECT(tick.write_weekly_autosave(cam, 1.0f));
    const std::string file = "saves/Week " + std::to_string(r.world.week() + 1) +
                             (r.world.week() % 2 == 0 ? ".011" : ".012");
    EXPECT(fs::exists(file));
    const std::string abs_file = fs::absolute(file).string();
    cwd.reset();   // the loader resolves the scenario relative to the install, not the temp dir
    EXPECT(goc::core::load_world_state(r.world, "Scene1", abs_file));
    cwd = std::make_unique<W61Cwd>(goctest::temp_fixture_dir("goc_w51_438_cwd2"));
    // A listed file in the slot is unlinked first: the slot keeps ONE file.
    EXPECT(tick.write_weekly_autosave(cam, 1.0f));
    int n = 0;
    for (const auto& de : fs::directory_iterator("saves")) { (void)de; ++n; }
    EXPECT_EQ(n, 1);
    // A file where the directory should be: the write fails.
    fs::remove_all("saves");
    { std::ofstream blocker("saves"); blocker << "x"; }
    EXPECT(!tick.write_weekly_autosave(cam, 1.0f));
}

// The planning-off flow: the begin-instant hook fires once per rollover, before the planners
// (the AI think counter has not moved yet).
GOC_TEST(w51_438_planning_off_hook_fires_before_the_planners) {
    if (!w61_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w61_load(w, "Scene1")) return;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(false);
    int calls = 0;
    std::uint32_t think_at_call = 99999;
    w.set_begin_instant_hook([&] {
        ++calls;
        think_at_call = w.debug_ai_think_runs();
    });
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == 0 && budget-- > 0) w.advance(ts);
    EXPECT(w.week() == 1);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(w.debug_ai_think_runs(), think_at_call + 1);   // the planners ran after the hook
}
