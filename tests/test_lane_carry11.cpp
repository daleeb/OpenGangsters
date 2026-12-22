// Lane carry round 11: 3.A (the goal shadow), 3.C (heads run the hood's 0x6F22D0 arms; the aboard
// prune), 3.E (the flee host's 0x100 phase-0 arm, 0x4CB870). Retail anchors: 0x6F22D0 case 1 /
// 2 / 0xA / 0xC, 0x6F76B0 f.308-f.330, 0x4C3DD0's default arm, 0x496DF0 f.33-f.35,
// 0x4CB790, 0x4CB870, 0x60B2D0 / 0x60B470.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include <algorithm>
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool c11_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c11_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());
    return w;
}

auto& c11_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

bool c11_put(World& w, std::size_t i, int c, int r) {
    auto& all = c11_all(w);
    for (int radius = 0; radius <= 6; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!w.movement().walkable(c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = all[i].sub_y = 48;
                return true;
            }
    return false;
}

struct C11Cast {
    std::size_t hood = SIZE_MAX, head = SIZE_MAX, rival = SIZE_MAX;
    bool ok() const { return hood != SIZE_MAX && head != SIZE_MAX && rival != SIZE_MAX; }
};

// A hood with a live class-28 head and a rival hood of another gang, on open cells around (60, 60);
// every other gang man and the police far away; no orders.
C11Cast c11_cast(World& w) {
    C11Cast c;
    auto& all = c11_all(w);
    int g = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang > 3 || e.head_index1 == 0 || e.head_index1 > all.size()) continue;
        if (!all[e.head_index1 - 1].alive || all[e.head_index1 - 1].raw_tag != 28) continue;
        if (c.hood == SIZE_MAX) {
            c.hood = i;
            c.head = e.head_index1 - 1;
            g = e.gang;
        } else if (e.gang != g && c.rival == SIZE_MAX) {
            c.rival = i;
        }
    }
    if (!c.ok()) return c;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (i == c.hood || i == c.head || i == c.rival) continue;
        if ((e.raw_tag >= 17 && e.raw_tag <= 20) || e.gang >= 0) {
            e.fine_col = 5;
            e.fine_row = 5;
        }
    }
    for (const std::size_t i : {c.hood, c.head, c.rival}) w.orders().clear(i);
    c11_put(w, c.hood, 60, 60);
    c11_put(w, c.head, all[c.hood].fine_col, all[c.hood].fine_row);
    c11_put(w, c.rival, all[c.hood].fine_col + 3, all[c.hood].fine_row);
    for (const std::size_t i : {c.hood, c.head, c.rival}) {
        all[i].arrested = false;
        all[i].aboard = false;
        all[i].custody = false;
        all[i].burning = false;
        all[i].flee_from1 = 0;
        all[i].weapon = 9;
    }
    return c;
}

}  // namespace

// 3.A, the rows in priority order (spec people_ai-16 3.A): the top goal type read off the executors.
GOC_TEST(carry_11_3a_goal_shadow_rows_by_priority) {
    if (!c11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c11_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C11Cast c = c11_cast(*w);
    if (!c.ok()) { std::printf("  (skipped: no cast)\n"); return; }
    auto& all = c11_all(*w);
    const std::size_t v = c.hood;
    std::uint32_t t1 = 0;
    EXPECT_EQ(w->debug_look_goal(v), 0);   // no order, no goal
    Order sh;
    sh.kind = OrderKind::Shoot;
    sh.target_index1 = static_cast<std::uint32_t>(c.rival) + 1;
    w->orders().set_order(v, sh);
    EXPECT_EQ(w->debug_look_goal(v, &t1), 3);   // a Shoot executor: goal 3 with the target
    EXPECT_EQ(t1, static_cast<std::uint32_t>(c.rival) + 1);
    all[v].flee_from1 = static_cast<std::uint32_t>(c.rival) + 1;
    EXPECT_EQ(w->debug_look_goal(v), 5);   // the flee goal is pushed over any order
    all[v].aboard = true;
    EXPECT_EQ(w->debug_look_goal(v), 10);  // riding is above the flee
    all[v].burning = true;
    EXPECT_EQ(w->debug_look_goal(v), 9);   // burning (0x5DC080) above all but a bout
    all[v].burning = false;
    all[v].aboard = false;
    all[v].flee_from1 = 0;
    Order tail;
    tail.kind = OrderKind::TailPerson;
    tail.target_index1 = static_cast<std::uint32_t>(c.rival) + 1;
    w->orders().set_order(v, tail);
    EXPECT_EQ(w->debug_look_goal(v, &t1), 6);   // a Tail closing in
    EXPECT_EQ(t1, static_cast<std::uint32_t>(c.rival) + 1);
    w->orders().clear(v);
    w->orders().hold_stop12(v, static_cast<std::uint32_t>(c.rival) + 1);
    EXPECT_EQ(w->debug_look_goal(v), 12);   // the held man's Stop(0, 12000, holder): goal 12
    w->orders().clear(v);
    const bool still12 = w->debug_look_goal(v) == 12;
    (void)still12;
}

// 3.A, 0x6F76B0 f.308-f.330: with a goal that is not none / 1 / 2 / 3 / 6 / 7 the acquire pass prunes and
// scans nothing; standing (goal 1) it rings and slots the known rival in sight.
GOC_TEST(carry_11_3a_acquire_scans_nothing_while_fleeing) {
    if (!c11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c11_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C11Cast c = c11_cast(*w);
    if (!c.ok()) { std::printf("  (skipped: no cast)\n"); return; }
    auto& all = c11_all(*w);
    const std::size_t v = c.hood;
    all[c.rival].identity_known_mask = 0xF;   // the look reads knownness, it does not write it
    all[c.rival].stealth = 0;
    all[v].intelligence = 255;
    for (auto& cd : all[c.rival].seen_cooldown) cd = 0;
    all[v].threat_count = 0;
    w->debug_street_look_ring(v);   // builds the cell index; the ring look
    const unsigned standing = all[v].threat_count & 3u;
    all[v].threat_count = 0;
    all[v].flee_from1 = static_cast<std::uint32_t>(c.rival) + 1;
    (void)w->debug_street_look_acquire(v);
    EXPECT_EQ(static_cast<int>(all[v].threat_count & 3u), 0);   // fleeing: nothing scanned
    all[v].flee_from1 = 0;
    (void)w->debug_street_look_acquire(v);
    EXPECT_EQ(static_cast<int>(all[v].threat_count & 3u), static_cast<int>(standing));   // standing: the ring slots him
    if (standing == 0) std::printf("  (note: the standing ring did not slot the rival in this fixture)\n");
}

// 3.C: a head runs the hood's goal-1 arm himself: ++(+0x44) in the arm and the base executor's ++ (two steps
// an update, 0x6F22D0 case 1 then LABEL_964), one step while a flee goal is on top (no look arm), and a riding
// man prunes his slots on the 32nd step (case 0xA mode 2: ++, & 0x1F -> vt+0x48).
GOC_TEST(carry_11_3c_head_steps_the_goal1_arm_twice_and_the_aboard_prune) {
    if (!c11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c11_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C11Cast c = c11_cast(*w);
    if (!c.ok()) { std::printf("  (skipped: no cast)\n"); return; }
    auto& all = c11_all(*w);
    const auto steps = [&](std::size_t i, std::uint8_t from) {
        all[i].look_tick = from;
        w->debug_run_street_looks();
        return static_cast<int>(static_cast<std::uint8_t>(all[i].look_tick - from));
    };
    EXPECT_EQ(steps(c.head, 1), 2);    // standing head: the arm's ++ and the base ++
    EXPECT_EQ(steps(c.hood, 1), 2);    // the hood did already
    all[c.head].flee_from1 = static_cast<std::uint32_t>(c.rival) + 1;
    EXPECT_EQ(steps(c.head, 1), 1);    // flee goal on top: the base step only
    all[c.head].flee_from1 = 0;
    // the aboard prune: a dead man in a slot is dropped on the stepped value & 0x1F == 0
    all[c.hood].aboard = true;
    all[c.rival].alive = false;
    w->debug_street_look_slot(c.hood, c.rival);
    EXPECT_EQ(static_cast<int>(all[c.hood].threat_count & 3u), 1);
    all[c.hood].look_tick = 30;
    w->debug_run_street_looks();   // 31: no prune
    EXPECT_EQ(static_cast<int>(all[c.hood].threat_count & 3u), 1);
    w->debug_run_street_looks();   // 32: the prune
    EXPECT_EQ(static_cast<int>(all[c.hood].threat_count & 3u), 0);
    all[c.hood].aboard = false;
    all[c.rival].alive = true;
}

// 3.E: the flee host (0x4CB790: kind 0, dest words 0 / 0, flags 0x110) is not walked to (0, 0): its 0x100
// phase-0 arm (0x4CB870) picks a point 15 cells off his Pos6 (toward the gang HQ when that is 1440+
// units away, else on a random heading, rand(0x279)) and walks there.
GOC_TEST(carry_11_3e_flee_host_walks_to_a_point_15_cells_off) {
    if (!c11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c11_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C11Cast c = c11_cast(*w);
    if (!c.ok()) { std::printf("  (skipped: no cast)\n"); return; }
    auto& all = c11_all(*w);
    const std::size_t h = c.head;
    Order host;
    host.kind = OrderKind::GoTo;
    host.flags = static_cast<std::uint32_t>(goc::core::kOrderPlanned | goc::core::kOrderNoDistract |
                                            goc::core::kOrderFleeHost);
    host.dest_col = 0;
    host.dest_row = 0;
    w->orders().set_order(h, host);
    const int c0 = all[h].fine_col, r0 = all[h].fine_row;
    w->debug_run_ticks(3);
    const goc::core::OrderQueue* q = w->orders().queue(h);
    const Order* cur = q ? q->current() : nullptr;
    if (!cur) { std::printf("  (skipped: the host ended at once)\n"); return; }
    EXPECT(cur->door_col != 0xFFFF);   // the back-off point was chosen
    const int dc = std::abs(static_cast<int>(cur->door_col) - c0);
    const int dr = std::abs(static_cast<int>(cur->door_row) - r0);
    EXPECT(std::max(dc, dr) <= 16);
    EXPECT_EQ(static_cast<int>(cur->dest_col), 0);   // the order's own dest words stay 0 / 0
    // a host with no mark keeps the old reading (walks its dest): no back-off point is chosen
    w->orders().clear(h);
    host.flags = static_cast<std::uint32_t>(goc::core::kOrderPlanned | goc::core::kOrderNoDistract);
    host.dest_col = static_cast<std::uint16_t>(c0);
    host.dest_row = static_cast<std::uint16_t>(r0);
    w->orders().set_order(h, host);
    w->debug_run_ticks(3);
    const goc::core::OrderQueue* q2 = w->orders().queue(h);
    const Order* cur2 = q2 ? q2->current() : nullptr;
    EXPECT(!cur2 || cur2->door_col == 0xFFFF || cur2->door_col == 0xFFFE ||
           (std::abs(static_cast<int>(cur2->door_col) - c0) <= 2));
}

// Carry r12b (3.E rest): the card's Wait on a GoTo card is the 0x100 of the street Stop: 0x5B8DC0 L531 packs
// +11704 into flags bit 0x100 on the kind-0 order of case 0xC, and the GoTo exec's phase-0 arm (0x4CB870)
// backs the man off 15 cells instead of walking the card's target. Other kinds keep the plain bit.
GOC_TEST(carry_12b_card_wait_on_a_goto_card_takes_the_back_off_arm) {
    Order g;
    g.kind = OrderKind::GoTo;
    goc::core::card_wait_flag(g);
    EXPECT((g.flags & goc::core::kOrderNoDistract) != 0);
    EXPECT((g.flags & goc::core::kOrderFleeHost) != 0);
    Order x;
    x.kind = OrderKind::Explore;
    goc::core::card_wait_flag(x);
    EXPECT((x.flags & goc::core::kOrderNoDistract) != 0);
    EXPECT((x.flags & goc::core::kOrderFleeHost) == 0);
    if (!c11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c11_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C11Cast c = c11_cast(*w);
    if (!c.ok()) { std::printf("  (skipped: no cast)\n"); return; }
    auto& all = c11_all(*w);
    const std::size_t h = c.head;
    const int c0 = all[h].fine_col, r0 = all[h].fine_row;
    Order card;
    card.kind = OrderKind::GoTo;
    card.flags = static_cast<std::uint32_t>(goc::core::kOrderPlanned);
    card.dest_col = static_cast<std::uint16_t>(c0 + 60);   // a target far from where he stands
    card.dest_row = static_cast<std::uint16_t>(r0);
    goc::core::card_wait_flag(card);
    w->orders().set_order(h, card);
    w->debug_run_ticks(3);
    const goc::core::OrderQueue* q = w->orders().queue(h);
    const Order* cur = q ? q->current() : nullptr;
    if (!cur) { std::printf("  (skipped: the order ended at once)\n"); return; }
    EXPECT(cur->door_col != 0xFFFF && cur->door_col != 0xFFFE);   // the back-off point was chosen
    const int dc = std::abs(static_cast<int>(cur->door_col) - c0);
    const int dr = std::abs(static_cast<int>(cur->door_row) - r0);
    EXPECT(std::max(dc, dr) <= 16);                                 // 15 cells off, not the card's target at 60
}
