// Lane choices (1.4, 2026-12-07),
// (GL4). Retail-rule
// pins; the reads are -CHOICES.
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

#include "core/map/city_grid.h"
#include "core/orders/order_results.h"
#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderArea;
using goc::core::OrderKind;
using goc::core::OrderResult;
using goc::core::World;

namespace {

bool ch_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool ch_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

const goc::game::AppAssets& ch_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

// Scene1 with the app's combat tables (the close-combat fixture's set-up).
bool ch_fight_world(World& w) {
    if (!ch_load(w, "Scene1")) return false;
    const auto& a = ch_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return true;
}

int ch_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

auto& ch_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

// A free-standing class-29 hood of gang g (not the command), skipping `skip`.
std::size_t ch_hood(World& w, int g, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || e.gang != g ||
            e.raw_tag != 29 || e.no_employer || e.arrested || e.custody || e.parked ||
            e.aboard || !e.on_map())
            continue;
        if (w.designated_boss_index1(static_cast<std::size_t>(g)) == i + 1) continue;
        return i;
    }
    return SIZE_MAX;
}

Order ch_goto(const World& w, std::size_t man, int dx = 3) {
    const Entity& e = w.entities().all()[man];
    Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(e.fine_col + dx);
    o.dest_row = e.fine_row;
    return o;
}

bool ch_has_order(const World& w, std::size_t i) {
    const goc::core::OrderQueue* q = w.orders().queue(i);
    return q && (q->has_current() || q->pending_count() > 0);
}

std::uint16_t ch_serial(const World& w, std::size_t i) {
    const goc::core::OrderQueue* q = w.orders().queue(i);
    return q && q->current() ? q->current()->serial : std::uint16_t{0};
}

void ch_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

// The block's inner ring cells (block slots 6..8, 11, 13, 16..18) of (fc, fr).
std::vector<Cell*> ch_inner_ring(CityGrid& grid, int fc, int fr) {
    std::vector<Cell*> out;
    const int bx = fc / 5, by = fr / 5;
    for (int v = 1; v < 4; ++v)
        for (int i = 1; i < 4; ++i) {
            if (v == 2 && i == 2) continue;
            Cell* c = grid.at_mutable(static_cast<std::uint32_t>(bx * 5 + i),
                                      static_cast<std::uint32_t>(by * 5 + v));
            if (c) out.push_back(c);
        }
    return out;
}

std::size_t ch_spawn(World& w, int gang, int c, int r) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity e;
    e.id = 0xEC400000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    for (int rad = 0; rad <= 10; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (!w.movement().walkable(c + dx, r + dy)) continue;
                e.fine_col = static_cast<std::uint16_t>(c + dx);
                e.fine_row = static_cast<std::uint16_t>(r + dy);
                ents.add(e);
                w.movement().bind(ents);
                w.orders().bind(ents, /*preserve=*/true);
                return ents.size() - 1;
            }
    return SIZE_MAX;
}

}  // namespace

// 0x566900: a fresh order takes word_79D59C++ as its serial; the copy 0x567220 keeps it.
// The recode stamps it where the order is first queued.
GOC_TEST(choices_order_serial_stamped_once_copies_keep_it) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    const int g = ch_human(w);
    const std::size_t a = ch_hood(w, g), b = ch_hood(w, g, a);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    w.orders().assign(a, ch_goto(w, a));
    const std::uint16_t sa = ch_serial(w, a);
    EXPECT(sa != 0);
    const Order copy = *w.orders().queue(a)->current();   // 0x567220: the word goes along
    w.orders().assign(b, copy);
    EXPECT_EQ(static_cast<int>(ch_serial(w, b)), static_cast<int>(sa));
    w.orders().clear(b);
    w.orders().assign(b, ch_goto(w, b));                  // a new order: a new serial
    EXPECT(ch_serial(w, b) != 0);
    EXPECT(ch_serial(w, b) != sa);
}

// 0x437DC0 @0x437E3A-@0x437E5A: Last Week's Orders looks a report up by its order's serial
// alone. A team's copies of one cell order meet one node and the later report is dropped
// (loc_43827D: the node's area width is 0); two distinct orders with the same reporter, kind and
// cell are two nodes; an area order's copies merge code and area (@0x437EB0-@0x437EED,
// 0x4030E9).
GOC_TEST(choices_lastweek_nodes_key_on_the_order_serial) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    const int g = ch_human(w);
    const std::size_t a = ch_hood(w, g), b = ch_hood(w, g, a);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    auto& os = w.orders();
    os.clear_result_log();
    const Entity& ea = w.entities().all()[a];
    const Entity& eb = w.entities().all()[b];
    const std::uint16_t dc = ea.fine_col, dr = ea.fine_row;
    // One cell order, two reporters (a team's copies): one node, the first report's code.
    os.log_order_result(a, ea, OrderKind::GoTo, dc, dr, goc::core::kResultCompleted, {}, 0,
                        nullptr, 101);
    os.log_order_result(b, eb, OrderKind::GoTo, dc, dr, goc::core::kResultFailed, {}, 0, nullptr,
                        101);
    EXPECT_EQ(os.result_log().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(os.result_log()[0].code),
              static_cast<int>(goc::core::kResultCompleted));
    EXPECT_EQ(os.result_log()[0].reporter_index1, static_cast<std::uint32_t>(a) + 1);
    // A second order of the same reporter, kind and cell: its own node.
    os.log_order_result(a, ea, OrderKind::GoTo, dc, dr, goc::core::kResultFailed, {}, 0, nullptr,
                        102);
    EXPECT_EQ(os.result_log().size(), std::size_t{2});
    // An area order's copies: the code merge and the area OR.
    OrderArea a1, a2;
    a1.resize(40, 32);
    a2.resize(40, 32);
    a1.set(3, 4);
    a2.set(5, 6);
    os.log_order_result(a, ea, OrderKind::GoTo, dc, dr, goc::core::kResultCompleted, {}, 0, &a1,
                        103);
    os.log_order_result(b, eb, OrderKind::GoTo, dc, dr, goc::core::kResultFailed, {}, 0, &a2,
                        103);
    EXPECT_EQ(os.result_log().size(), std::size_t{3});
    const OrderResult& r = os.result_log()[2];
    EXPECT_EQ(static_cast<int>(r.code), static_cast<int>(goc::core::kResultFailed));
    EXPECT(r.area.test(3, 4));
    EXPECT(r.area.test(5, 6));
    // A copy whose area width differs from the node's: dropped.
    OrderArea a3;
    a3.resize(200, 160);
    a3.set(1, 1);
    os.log_order_result(b, eb, OrderKind::GoTo, dc, dr, goc::core::kResultArrested, {}, 0, &a3,
                        103);
    EXPECT_EQ(os.result_log().size(), std::size_t{3});
    EXPECT_EQ(static_cast<int>(os.result_log()[2].code),
              static_cast<int>(goc::core::kResultFailed));
}

// GOCS v213: the orders' serials, the counter and the nodes' serials ride the save.
GOC_TEST(choices_order_serial_rides_the_save) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    const int g = ch_human(w);
    const std::size_t a = ch_hood(w, g);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    w.orders().assign(a, ch_goto(w, a));
    w.orders().assign(a, ch_goto(w, a, 4));
    const std::uint16_t s0 = ch_serial(w, a);
    const std::uint16_t s1 = w.orders().queue(a)->pending()[0].serial;
    w.orders().clear_result_log();
    w.orders().log_order_result(a, w.entities().all()[a], OrderKind::GoTo, 1, 1,
                                goc::core::kResultCompleted, {}, 0, nullptr, s0);
    const std::uint16_t next = w.orders().next_serial();
    const std::string tmp = goctest::temp_fixture("goc_choices_serial");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    if (!ch_load(w2, "Scene1")) return;
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(static_cast<int>(ch_serial(w2, a)), static_cast<int>(s0));
    const goc::core::OrderQueue* q2 = w2.orders().queue(a);
    EXPECT(q2 && q2->pending().size() == 1);
    if (q2 && q2->pending().size() == 1)
        EXPECT_EQ(static_cast<int>(q2->pending()[0].serial), static_cast<int>(s1));
    EXPECT_EQ(w2.orders().result_log().size(), std::size_t{1});
    if (!w2.orders().result_log().empty())
        EXPECT_EQ(static_cast<int>(w2.orders().result_log()[0].serial), static_cast<int>(s0));
    EXPECT_EQ(static_cast<int>(w2.orders().next_serial()), static_cast<int>(next));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// PT7.1: the bout's pop writes no +0x58 (0x5D2740 case 0xD, 0x5D6B70), so the set the
// bout refresh picked (0x5D7110: 11 / 5 / 4 for a hood) stays on him after the fight,
// here ended by the weekly reset's order delete (0x460300 f.72-f.78, which reads +0x58 for the
// stand anim and writes none).
GOC_TEST(choices_bout_set_lingers_after_the_fight) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    int checked = 0;
    for (int pair = 0; pair < 6 && checked == 0; ++pair) {
        World w;
        if (!ch_fight_world(w)) return;
        const std::size_t a = ch_hood(w, 0);
        std::size_t t = SIZE_MAX;
        {
            // the pair-th class-29 hood of gang 1
            int seen = 0;
            t = SIZE_MAX;
            const auto& all0 = w.entities().all();
            for (std::size_t j = 0; j < all0.size(); ++j) {
                const Entity& f = all0[j];
                if (f.kind != EntityKind::Person || !f.alive || f.gang != 1 || f.raw_tag != 29 ||
                    !f.on_map() || f.no_employer)
                    continue;
                if (seen++ == pair) { t = j; break; }
            }
        }
        if (a == SIZE_MAX || t == SIZE_MAX) break;
        auto& all = ch_all(w);
        // stand them side by side on open ground
        const CityGrid* grid = w.grid();
        bool placed = false;
        for (int r = 0; r < 200 && !placed; ++r)
            for (int c = 0; c < 200 && !placed; ++c) {
                const Cell* c0 = grid->at(static_cast<std::uint32_t>(all[a].fine_col + c),
                                          static_cast<std::uint32_t>(all[a].fine_row + r));
                const Cell* c1 = grid->at(static_cast<std::uint32_t>(all[a].fine_col + c + 1),
                                          static_cast<std::uint32_t>(all[a].fine_row + r));
                if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                    all[a].fine_col = static_cast<std::uint16_t>(all[a].fine_col + c);
                    all[a].fine_row = static_cast<std::uint16_t>(all[a].fine_row + r);
                    all[t].fine_col = static_cast<std::uint16_t>(all[a].fine_col + 1);
                    all[t].fine_row = all[a].fine_row;
                    all[a].sub_x = all[a].sub_y = all[t].sub_x = all[t].sub_y = 48;
                    placed = true;
                }
            }
        // 0x5D7110 (bout_hood_set): set 0 when +0xB8 bit 1 is set, 11 when Fists <=
        // Knives or a woman, else rand 5 / 4: stage a man who takes 5 / 4.
        all[a].order_ended = false;
        all[a].skills_aux[1] = 200;
        all[a].skills_aux[4] = 0;
        all[a].gender = 1;
        Order o;
        o.kind = OrderKind::AssaultPerson;
        o.target_index1 = static_cast<std::uint32_t>(t) + 1;
        o.target_id = all[t].id;
        w.orders().set_order(a, o);
        int set = -1;
        for (int i = 0; i < 600; ++i) {
            ch_tick(w);
            const Entity& e = w.entities().all()[a];
            if (w.orders().in_close_combat(a) && (e.anim_set == 4 || e.anim_set == 5)) {
                set = e.anim_set;
                break;
            }
        }
        if (set < 0) continue;
        const std::uint8_t weapon = w.entities().all()[a].weapon;
        w.debug_run_weekly_crew_morale();
        EXPECT(!w.orders().in_close_combat(a));
        if (weapon != set) {   // 0x6F65C0's `+0xC4 == +0x58` clear is not on this path anyway
            std::printf("  hood #%zu fought in set %d; after the reset: set %d (anim %d)\n", a,
                        set, static_cast<int>(w.entities().all()[a].anim_set),
                        static_cast<int>(w.entities().all()[a].anim_id));
            EXPECT_EQ(static_cast<int>(w.entities().all()[a].anim_set), set);
            ++checked;
        }
    }
    if (checked == 0) std::printf("  (no bat / club bout staged in Scene1's first pairs)\n");
}

// A world with no hit tables has no strike: the Kill holds (no completion, no debrief cascade,
// no report) until the weekly reset deletes it unreported (0x460300 f.72-f.77), as the app's
// own-accountant Kill does. It used to complete at once and settle.
GOC_TEST(choices_tables_less_kill_holds_until_the_reset) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    w.scheduler().set_speed_level(0);
    const int g = ch_human(w);
    const std::size_t a = ch_hood(w, g);
    const std::size_t t = ch_hood(w, g == 1 ? 2 : 1);
    EXPECT(a != SIZE_MAX && t != SIZE_MAX);
    if (a == SIZE_MAX || t == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = w.entities().all()[t].id;
    w.orders().assign(a, o);
    w.orders().clear_result_log();
    const std::uint8_t h0 = w.entities().all()[t].attitude_hostility[static_cast<std::size_t>(g)];
    for (int i = 0; i < 60; ++i) ch_tick(w);
    const goc::core::OrderQueue* q = w.orders().queue(a);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson);
    EXPECT(w.entities().all()[t].alive);
    bool node = false;
    for (const OrderResult& r : w.orders().result_log())
        if (r.reporter_index1 == a + 1 && r.kind == OrderKind::KillPerson) node = true;
    EXPECT(!node);
    EXPECT_EQ(static_cast<int>(w.entities().all()[t].attitude_hostility[static_cast<std::size_t>(g)]),
              static_cast<int>(h0));
    w.debug_run_weekly_crew_morale();
    EXPECT(!ch_has_order(w, a));
}

// 0x460300 f.72-f.78: a held man's order goes at the weekly reset (no held test); f.90 gates only
// the setPos, so he is not moved. The escort is the officer's: escort_officer (the bank key) stays.
GOC_TEST(choices_reset_deletes_a_held_mans_order_escort_kept) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    w.advance(0.0);
    const int g = ch_human(w);
    const std::size_t m = ch_hood(w, g);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    Entity& e = ch_all(w)[m];
    e.arrested = true;
    e.escort_officer = 1;
    w.orders().assign(m, ch_goto(w, m));
    w.orders().assign(m, ch_goto(w, m));
    const std::uint16_t c0 = e.fine_col, r0 = e.fine_row;
    w.debug_run_weekly_crew_morale();
    const Entity& after = w.entities().all()[m];
    EXPECT(!ch_has_order(w, m));
    EXPECT_EQ(static_cast<int>(after.fine_col), static_cast<int>(c0));
    EXPECT_EQ(static_cast<int>(after.fine_row), static_cast<int>(r0));
    EXPECT(after.arrested);
    EXPECT_EQ(after.escort_officer, 1u);
}

// 0x460300 f.72-f.77 has no riding test: the human pass ends a rider's order and journey too
// and sets him down where the trip stopped.
GOC_TEST(choices_human_pass_ends_a_riders_order) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    w.advance(0.0);
    const int g = ch_human(w);
    const std::size_t m = ch_hood(w, g);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    Entity& e = ch_all(w)[m];
    e.aboard = true;
    e.vehicle_index1 = 1;
    w.orders().assign(m, ch_goto(w, m));
    w.debug_delete_human_week_orders();
    const Entity& after = w.entities().all()[m];
    EXPECT(!after.aboard);
    EXPECT_EQ(after.vehicle_index1, 0u);
    EXPECT(!ch_has_order(w, m));
}

// ------------------------------------------------------------------ GL4

// 0x4BD310's new-mayor arm writes no slot: it retires the winner (L185) and, when the old mayor
// stood, the old mayor (L155). The result week's refresh (0x4BD090 head) drops the retired
// principals and the top-up flags the next undrafted officials before the clear.
GOC_TEST(choices_gl4_result_week_refresh_drafts_past_the_winner) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    auto& p = w.politics();
    w.debug_election_begin_race();
    if (p.principal_b_index1 == 0) {
        std::printf("  (no official B drawn)\n");
        return;
    }
    const bool a_mayor = p.principal_a_is_mayor;
    const std::uint32_t b = p.principal_b_index1;
    p.race_extras.fill(-1);
    p.tallies.fill(0);
    p.tallies[0] = 10;
    p.tallies[1] = 90;   // B wins
    w.debug_election_resolve();
    EXPECT(p.mayor_org);
    EXPECT_EQ(p.mayor_person_index1, b);
    EXPECT(w.entities().all()[b - 1].retired_judge);
    EXPECT_EQ(p.principal_b_index1, b);   // Stale until the refresh
    const std::size_t drafted0 = p.drafted.size();
    // The result week's tick: phase 6 -> 7, refresh then clear.
    p.race_phase = 6;
    p.race_repeat = false;
    w.debug_run_weekly_election();
    const std::size_t want = a_mayor ? 2u : 1u;
    std::printf("  B #%u won (A the mayor: %d); drafted %zu -> %zu\n", b, a_mayor ? 1 : 0,
                drafted0, p.drafted.size());
    EXPECT_EQ(p.drafted.size(), drafted0 + want);
    EXPECT_EQ(static_cast<int>(p.race_phase), 0);
}

namespace {

// Runs gang g's Set Up (mode 3, a legal build) of (fc, fr) by a new man beside it; true when
// the man is posted (phase 2 with the done bit: 0x4CCEF0's arrival passed its phase-1 pair).
bool ch_run_setup(World& w, int g, int fc, int fr) {
    const std::size_t man = ch_spawn(w, g, fc, fr);
    if (man == SIZE_MAX) return false;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    Order su;
    su.kind = OrderKind::SetUpBusiness;
    su.dest_col = static_cast<std::uint16_t>(fc);
    su.dest_row = static_cast<std::uint16_t>(fr);
    su.setup_mode = 3;
    su.bkind = 1;
    su.money = 800;
    w.orders().assign(man, su);
    bool posted = false;
    for (int t = 0; t < 3000; ++t) {
        w.debug_run_ticks(1);
        const goc::core::OrderQueue* q = w.orders().queue(man);
        if (!q || !q->has_current() || q->current()->kind != OrderKind::SetUpBusiness) break;
        if (q->current()->phase() == 2 && (q->current()->flags & goc::core::kOrderDone) != 0) {
            posted = true;
            break;
        }
    }
    std::printf("  set up of (%d,%d) by g%d: %s\n", fc, fr, g, posted ? "posted" : "ended");
    return posted;
}

}  // namespace

// The illegal / legal Set Up card may offer a held vacant lot with no held ring door (the plane
// is retail, qa4ui); the refusal is the Set Up exec's phase-1 pair 0x4046A6 = 0x609F40 &&
// 0x40764E (0x4CCEF0 L80, @0x4CCFFF): 0x609F40's Lot arm takes a vacant Lot whose own
// door fails 0x60DB50 only through an inner ring cell the gang runs or protects with a door.
GOC_TEST(choices_setup_on_a_held_doorless_lot_needs_a_held_ring_door) {
    if (!ch_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!ch_load(w, "Scene1")) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const int g = ch_human(w);
    Cell* lot = nullptr;
    Cell* inner = nullptr;
    for (const Cell& cc : grid->cells()) {
        Cell& c = *grid->at_mutable(cc.fine_col, cc.fine_row);
        if (c.type != 1 || c.runner_gang >= 0 || c.master_col != 0xFFFF ||
            civ.own_door(c.fine_col, c.fine_row, w.movement()))
            continue;
        bool held = false;
        Cell* free_door = nullptr;
        for (Cell* r : ch_inner_ring(*grid, c.fine_col, c.fine_row)) {
            if (r == &c) continue;
            if (r->runner_gang == g || r->racket_gang == g) held = true;
            if (!free_door && r->type >= 2 && r->type <= 10 && r->runner_gang < 0 &&
                r->racket_gang < 0 && civ.own_door(r->fine_col, r->fine_row, w.movement()))
                free_door = r;
        }
        if (held || !free_door) continue;
        lot = &c;
        inner = free_door;
        break;
    }
    EXPECT(lot != nullptr && inner != nullptr);
    if (!lot || !inner) return;
    lot->runner_gang = static_cast<std::int8_t>(g);   // the held vacant site the card offers
    std::printf("  held doorless Lot (%u,%u), ring cell (%u,%u)\n", lot->fine_col, lot->fine_row,
                inner->fine_col, inner->fine_row);
    EXPECT(!ch_run_setup(w, g, lot->fine_col, lot->fine_row));
    Cell* held = inner;
    if (inner->master_col != 0xFFFF || inner->master_row != 0xFFFF)
        held = grid->at_mutable(inner->master_col, inner->master_row);
    if (!held) return;
    held->racket_gang = static_cast<std::int8_t>(g);
    EXPECT(ch_run_setup(w, g, lot->fine_col, lot->fine_row));
}

GOC_TEST(ext_election_flags_and_retired_bench_survive_reload) {
    if (!ch_install()) return;
    World w;
    if (!ch_load(w, "Scene1")) return;
    auto& p = w.politics();
    w.debug_election_begin_race();
    const auto b = p.principal_b_index1;
    EXPECT(b != 0);
    if (!b) return;
    p.tallies.fill(0);
    p.tallies[1] = 100;
    w.debug_election_resolve();
    for (int g : {0, 1}) {
        p.race_extras.fill(-1);
        p.race_extras[0] = static_cast<std::int8_t>(g);
        p.tallies.fill(0);
        p.tallies[2] = 100;
        w.debug_election_resolve();
    }
    EXPECT_EQ(p.mayor_gang, 1);
    EXPECT(p.has_mayor(0) && p.has_mayor(1));
    const auto tmp = goctest::temp_fixture("ext_election");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World restored;
    if (!ch_load(restored, "Scene1")) return;
    EXPECT(goc::core::load_world_state(restored, "Scene1", tmp));
    const auto& r = restored.politics();
    EXPECT(r.has_mayor(0) && r.has_mayor(1) && !r.has_mayor(2));
    EXPECT_EQ(r.mayor_person_index1, b);
    EXPECT(restored.entities().all()[b - 1].retired_judge);
    EXPECT(restored.entities().all()[b - 1].alive);
    const auto next = restored.debug_mint_official(false);
    EXPECT(next != 0 && next != b);
    auto& race = restored.politics();
    race.principal_a_is_mayor = true;
    race.principal_a_index1 = b;
    race.principal_b_index1 = next;
    race.tallies.fill(0);
    race.tallies[1] = 100;
    restored.debug_election_resolve();
    EXPECT_EQ(race.mayor_person_index1, next);
    EXPECT(!restored.entities().all()[b - 1].on_map());
    EXPECT(restored.entities().all()[b - 1].retired_judge);
    EXPECT_EQ(race.principal_a_index1, b);   // still stale until the refresh
    std::remove(tmp.c_str());
}
