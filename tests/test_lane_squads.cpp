// Lane squads (1.4 rows): the police squad
// goal machine 0x743CE0's order installs and the head's look. Retail anchors in each pin.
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

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/police/police_squad.h"
#include "core/orders/detail_pursuit.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/move/vehicle_mover.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderSystem;
using goc::core::PoliceSquad;
using goc::core::PoliceSquads;
using goc::core::SquadList;
using goc::core::World;

namespace {

bool sq_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> sq_scene1() {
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
    return w;
}

void sq_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

std::size_t sq_hood(const World& w, int gang, int skip) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29) && skip-- == 0)
            return i;
    }
    return all.size();
}

std::vector<std::size_t> sq_constables(World& w, std::size_t n) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 && all[i].alive &&
            all[i].squad_index1 == 0 && !all[i].detached &&
            w.police_squads().find(static_cast<std::uint32_t>(i) + 1) == nullptr)
            out.push_back(i);
    return out;
}

Order sq_order(OrderKind k, std::uint32_t flags, unsigned phase, std::uint32_t target1 = 0) {
    Order o;
    o.kind = k;
    o.flags = flags;
    o.set_phase(static_cast<std::uint8_t>(phase));
    o.target_index1 = target1;
    return o;
}

}  // namespace

// 0x568F20 under a new current order with the 0x74A360 (class 18) / 0x5871C0 (class 20) rewrite:
// the old order goes to the FRONT of the queue (the queue is kept); kind 0x1E loses its done bit
// and phase under the squad rule and is untouched under the detail rule; kind 1 keeps its done
// bit under the detail rule; 0x21 in phase 3 goes back to 2, in phase 2 stays; 0x20 in phase 2
// stays, in phase 4 goes to 0; 0x516770's rule (AsIs) pushes the order as it stands.
GOC_TEST(squads_suspend_rules_74A360_5871C0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto men = sq_constables(*w, 1);
    if (men.empty()) { std::printf("  (skipped: no constable)\n"); return; }
    const std::size_t m = men[0];
    OrderSystem& os = w->orders();
    using R = OrderSystem::SuspendRule;
    const Order kill = sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0);
    const auto front_after = [&](const Order& cur, R rule) {
        os.clear(m);
        os.assign(m, cur);
        os.assign(m, sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 0));   // queued behind
        os.suspend_install(m, kill, rule);
        const auto* q = os.queue(m);
        EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson);
        EXPECT(q && q->pending_count() == 2);   // nothing dropped
        EXPECT(q && q->pending_count() == 2 && q->pending()[1].kind == OrderKind::Stand);
        return (q && !q->pending().empty()) ? q->pending().front() : Order{};
    };
    const std::uint32_t done = goc::core::kOrderDone;
    Order f = front_after(sq_order(OrderKind::GuardPosition, done, 2), R::Squad);
    EXPECT(f.kind == OrderKind::GuardPosition);
    EXPECT((f.flags & done) == 0);
    EXPECT_EQ(f.phase(), 0u);
    f = front_after(sq_order(OrderKind::GuardPosition, done, 2), R::Detail);
    EXPECT((f.flags & done) != 0);
    EXPECT_EQ(f.phase(), 2u);
    f = front_after(sq_order(OrderKind::GuardLocation, done, 3), R::Detail);
    EXPECT((f.flags & done) != 0);
    EXPECT_EQ(f.phase(), 0u);
    f = front_after(sq_order(OrderKind::GuardLocation, done, 3), R::Squad);
    EXPECT((f.flags & done) == 0);
    EXPECT_EQ(f.phase(), 0u);
    f = front_after(sq_order(static_cast<OrderKind>(0x21), 0, 3), R::Squad);
    EXPECT_EQ(f.phase(), 2u);
    f = front_after(sq_order(static_cast<OrderKind>(0x21), 0, 2), R::Squad);
    EXPECT_EQ(f.phase(), 2u);
    f = front_after(sq_order(OrderKind::ArrestEscort, 0, 2), R::Squad);
    EXPECT_EQ(f.phase(), 2u);
    f = front_after(sq_order(OrderKind::ArrestEscort, 0, 4), R::Squad);
    EXPECT_EQ(f.phase(), 0u);
    f = front_after(sq_order(OrderKind::Patrol, 0, 3), R::Squad);
    EXPECT_EQ(f.phase(), 0u);
    f = front_after(sq_order(OrderKind::Patrol, 0, 3), R::AsIs);
    EXPECT_EQ(f.phase(), 3u);
    f = front_after(sq_order(OrderKind::Patrol, 0, 3), R::PhaseClear);
    EXPECT_EQ(f.phase(), 0u);
}

// 0x74AB40 (not shooting) -> 0x74A4C0: the squad's Patrol is suspended to the front of its queue
// (0x74A360: kind 0xE phase 0) and the Kill becomes current; vt+0xC8 0x747F90 hands it to every
// man of +0x98 (the recode marks the copy kOrderSquadCopy over his own Patrol). When the squad's
// Kill ends (the target dies, 0x747B30's done arm pops the next order 0x5691A0) the Patrol is the
// squad's order again and each man's copy goes (his Patrol under it resumes).
GOC_TEST(squads_assault_suspends_and_hands_the_kill_74AB40_74A4C0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    const std::size_t a = sq_hood(*w, 0, 1);
    auto men = sq_constables(*w, 3);
    auto& ents = const_cast<EntityStore&>(w->entities());
    if (a >= ents.size() || men.size() < 3) { std::printf("  (skipped: no hood / constables)\n"); return; }
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[2]));
    const std::uint32_t h1 = static_cast<std::uint32_t>(men[0]) + 1;
    w->orders().assign(men[0], sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 2));
    w->orders().assign(men[1], sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0, h1));
    w->orders().assign(men[2], sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0, h1));
    EXPECT_EQ(w->debug_bout_target_reacts(men[1], a), 2);
    const std::uint32_t a1 = static_cast<std::uint32_t>(a) + 1;
    const auto* hq = w->orders().queue(men[0]);
    EXPECT(hq && hq->current() && hq->current()->kind == OrderKind::KillPerson);
    EXPECT(hq && hq->current() && hq->current()->target_index1 == a1);
    EXPECT(hq && hq->pending_count() == 1);
    if (hq && hq->pending_count() == 1) {
        EXPECT(hq->pending().front().kind == OrderKind::Patrol);
        EXPECT_EQ(hq->pending().front().phase(), 0u);
    }
    for (int k = 1; k <= 2; ++k) {
        const auto* mq = w->orders().queue(men[static_cast<std::size_t>(k)]);
        EXPECT(mq && mq->current() && mq->current()->kind == OrderKind::KillPerson);
        EXPECT(mq && mq->current() && mq->current()->target_index1 == a1);
        EXPECT(mq && mq->current() &&
               (mq->current()->flags & goc::core::kOrderSquadCopy) != 0);
        EXPECT(mq && mq->pending_count() == 1 &&
               mq->pending().front().kind == OrderKind::Patrol);
    }
    // The target dies: the squad's Kill ends and its Patrol resumes; the men's copies go.
    ents.all_mutable()[a].alive = false;
    int t = 0;
    for (; t < 600; ++t) {
        sq_tick(*w);
        const auto* q0 = w->orders().queue(men[0]);
        const auto* q1 = w->orders().queue(men[1]);
        const auto* q2 = w->orders().queue(men[2]);
        if (q0 && q0->current() && q0->current()->kind == OrderKind::Patrol && q1 &&
            q1->current() && q1->current()->kind == OrderKind::Patrol && q2 && q2->current() &&
            q2->current()->kind == OrderKind::Patrol)
            break;
    }
    std::printf("  resumed after %d ticks\n", t);
    EXPECT(t < 600);
    const auto* q1 = w->orders().queue(men[1]);
    EXPECT(q1 && q1->current() && q1->current()->target_index1 == h1);
    EXPECT(q1 && q1->current() && (q1->current()->flags & goc::core::kOrderSquadCopy) == 0);
}

// 1: the class-18 head is the squad object, whose tick 0x743CE0 runs the
// constable Update 0x516A70 (thunk 0x404AC0) while it walks: every 64th tick the pick 0x51A8E0,
// and on a gang man with arrest-on-sight (+0x84 & 0x20) the squad's vt+0xFC 0x7457B0 - 0x516770
// on the head and on each +0x98 man (their current orders go to the front of their queues,
// 0x568F20). The recode looked with tag-17 / 19 men only, so a head never fired.
GOC_TEST(squads_head_looks_and_the_squad_shoots_7457B0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    const std::size_t a = sq_hood(*w, 0, 1);
    auto men = sq_constables(*w, 3);
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    if (a >= all.size() || men.size() < 3) { std::printf("  (skipped: no hood / constables)\n"); return; }
    // A straight street run of 12 cells.
    const auto* grid = w->grid();
    int c0 = -1, r0 = -1;
    for (int r = 20; r < 180 && c0 < 0; ++r)
        for (int c = 20; c < 160 && c0 < 0; ++c) {
            bool ok = true;
            for (int k = 0; k < 12 && ok; ++k) {
                const auto* cl = grid->at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                ok = cl && cl->type == 0;
            }
            if (ok) { c0 = c; r0 = r; }
        }
    EXPECT(c0 >= 0);
    if (c0 < 0) return;
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Investigation));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[2]));
    const std::size_t h = men[0];
    all[h].fine_col = static_cast<std::uint16_t>(c0);
    all[h].fine_row = static_cast<std::uint16_t>(r0);
    all[h].sub_x = all[h].sub_y = 48;
    w->movement().ensure_agent(h);
    Order go = sq_order(OrderKind::GoTo, goc::core::kOrderAutoIssued, 0);
    go.dest_col = static_cast<std::uint16_t>(c0 + 11);
    go.dest_row = static_cast<std::uint16_t>(r0);
    w->orders().assign(h, go);
    all[a].arrest_on_sight = true;
    w->orders().clear(a);
    const std::uint32_t a1 = static_cast<std::uint32_t>(a) + 1;
    int t = 0;
    for (; t < 400; ++t) {
        all[a].fine_col = all[h].fine_col;   // he keeps beside the head, in plain sight
        all[a].fine_row = all[h].fine_row;
        all[a].sub_x = 24;
        all[a].sub_y = all[h].sub_y;
        // 0x743CE0 visits the +98 man immediately after the head.
        // Keep him in sight of the target through his own first update.
        all[men[1]].fine_col = all[h].fine_col;
        all[men[1]].fine_row = all[h].fine_row;
        all[men[1]].sub_x = 72;
        all[men[1]].sub_y = all[h].sub_y;
        sq_tick(*w);
        const auto* q = w->orders().queue(h);
        if (q && q->current() && q->current()->kind == OrderKind::KillPerson) break;
    }
    std::printf("  head fired after %d ticks\n", t);
    EXPECT(t < 400);
    const auto* hq = w->orders().queue(h);
    EXPECT(hq && hq->current() && hq->current()->target_index1 == a1);
    EXPECT(hq && hq->pending_count() >= 1 && hq->pending().front().kind == OrderKind::GoTo);
    const auto* far = w->orders().queue(men[2]);
    // His distant teammate has already run his own sight check.
    EXPECT(far && !far->current());
    const auto* mq = w->orders().queue(men[1]);
    EXPECT(mq && mq->current() && mq->current()->kind == OrderKind::KillPerson &&
           mq->current()->target_index1 == a1);
}

// 2: a member's sighting is queued on the squad (0x51AFF0 -> vt+0x60
// 0x745E30(man, 7)) and delivered by the squad's drain vt+0x58 0x745DE0, which the head's
// constable Update 0x516A70 runs on its 16th tick (goal 1: ((tick + 8) & 0xF) == 0); 0x745E70
// case 7 then challenges (vt+0x100 0x7496F0). The list rides the save (GOCS v242).
GOC_TEST(squads_member_sighting_is_queued_and_drained_745E30_745DE0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    const std::size_t a = sq_hood(*w, 0, 1);
    auto men = sq_constables(*w, 2);
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    if (a >= all.size() || men.size() < 2) { std::printf("  (skipped: no hood / constables)\n"); return; }
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Investigation));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    const std::size_t h = men[0];
    const std::uint32_t h1 = static_cast<std::uint32_t>(h) + 1;
    w->orders().assign(h, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    const std::uint32_t a1 = static_cast<std::uint32_t>(a) + 1;
    auto* q = sq.find(h1);
    EXPECT(q != nullptr);
    if (!q) return;
    q->inbox.push_back({a1, 7});
    // (0x748580 -> 0x401D9D = 0x5148F0): a save FREES the squad queue and writes none; the load has none.
    const std::string tmp = goctest::temp_fixture("goc_squads_inbox");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = sq_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto* q2 = w2->police_squads().find(h1);
    EXPECT(q2 != nullptr && q2->inbox.empty());
    EXPECT(sq.find(h1)->inbox.empty());   // the save freed the live queue too
    q = sq.find(h1);
    q->inbox.push_back({a1, 7});   // post it again: the drain below is the next pin
    std::error_code ec;
    fs::remove(tmp, ec);
    // The man stands beside the standing head, wanted; the drain challenges him.
    all[a].fine_col = all[h].fine_col;
    all[a].fine_row = all[h].fine_row;
    all[a].wanted = true;
    all[a].suspicion = 200;   // 0x7496F0: suspicion + hostility >= fear (+64 on payroll)
    all[h].attitude_fear.fill(0);
    all[h].payroll_flags = 0;
    w->orders().clear(a);
    const auto before = w->police_look_stats().challenges + w->police_look_stats().refusals +
                        w->police_look_stats().submits;
    int t = 0;
    for (; t < 80 && !q->inbox.empty(); ++t) {
        all[a].fine_col = all[h].fine_col;
        all[a].fine_row = all[h].fine_row;
        sq_tick(*w);
        q = w->police_squads().find(h1);
        if (!q) break;
    }
    std::printf("  drained after %d ticks\n", t);
    EXPECT(q != nullptr && q->inbox.empty());
    EXPECT(t > 0 && t < 80);
    const auto after = w->police_look_stats().challenges + w->police_look_stats().refusals +
                       w->police_look_stats().submits;
    EXPECT(after > before);
}

// ---- Round 2 ---------------------------------------------------------------------------------

namespace {

// A straight street run of `len` cells (every cell type 0), its west end in (c0, r0).
bool sq_street_run(const World& w, int len, int& c0, int& r0) {
    const auto* grid = w.grid();
    c0 = r0 = -1;
    if (!grid) return false;
    for (int r = 20; r < 180; ++r)
        for (int c = 20; c < 160; ++c) {
            bool ok = true;
            for (int k = 0; k < len && ok; ++k) {
                const auto* cl = grid->at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                ok = cl && cl->type == 0;
            }
            if (ok) { c0 = c; r0 = r; return true; }
        }
    return false;
}

void sq_place(Entity& e, int col, int row) {
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = e.sub_y = 48;
}

// Gang-0 men of tag 29 / 31 other than the command, `n` of them, `skip` first.
std::vector<std::size_t> sq_hoods(const World& w, std::size_t n) {
    std::vector<std::size_t> out;
    for (int k = 0; out.size() < n && k < 200; ++k) {
        const std::size_t h = sq_hood(w, 0, k);
        if (h >= w.entities().all().size()) break;
        out.push_back(h);
    }
    return out;
}

}  // namespace

// 4, the pick's reload: 0x51A8E0 (a2 != 0) clears the slot count
// and reloads it with a2's crew in sight: for a class 29 his head +0xBC, for a class 31 whose
// +0xC0 names himself he heads it (the recode keeps 0 there); the head, then the head's +0x114
// men, in sight (vt+0x44) and not held, into a ten-entry buffer of which four reach the slots
// (count + 1 in two bits). One man in sight: the pick names him. Four in sight: the fourth wraps
// the count to 0 and the pick finds no slot (kept as read).
GOC_TEST(squads_r2_pick_reloads_the_crew_51A8E0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 1);
    auto hoods = sq_hoods(*w, 5);
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    int c0 = -1, r0 = -1;
    if (men.empty() || hoods.size() < 5 || !sq_street_run(*w, 12, c0, r0)) {
        std::printf("  (skipped: no constable / hoods / street)\n");
        return;
    }
    const std::size_t c = men[0];
    const std::size_t l = hoods[0];
    all[l].raw_tag = 31;
    all[l].type_index = 0;
    all[l].crew_leader_index1 = 0;   // retail: his +0xC0 names himself
    all[l].head_index1 = 0;
    const std::uint32_t l1 = static_cast<std::uint32_t>(l) + 1;
    for (std::size_t k = 1; k < hoods.size(); ++k) {
        all[hoods[k]].raw_tag = 29;
        all[hoods[k]].head_index1 = l1;
        all[hoods[k]].gang = all[l].gang;
        all[hoods[k]].wanted = all[hoods[k]].arrest_on_sight = false;
        w->orders().clear(hoods[k]);
    }
    // Every other man of L's crew out of the way.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == l1 && std::find(hoods.begin(), hoods.end(), i) == hoods.end())
            all[i].head_index1 = 0;
    all[l].wanted = all[l].arrest_on_sight = false;
    w->orders().clear(l);
    w->orders().clear(c);
    sq_place(all[c], c0, r0);
    sq_place(all[l], c0 + 4, r0);
    sq_place(all[hoods[1]], c0 + 1, r0);
    all[hoods[1]].alive = false;   // the dying target
    // H2..H4 far off: only L is in sight.
    for (std::size_t k = 2; k < hoods.size(); ++k) sq_place(all[hoods[k]], c0, r0 + 40);
    all[c].threat_count = 0;
    const std::uint32_t h1 = static_cast<std::uint32_t>(hoods[1]) + 1;
    EXPECT_EQ(w->debug_police_look_pick(c, h1), l1);
    // L and three live men in sight: four entries, the count wraps to 0, no pick.
    for (std::size_t k = 2; k < hoods.size(); ++k)
        sq_place(all[hoods[k]], c0 + static_cast<int>(k), r0);
    all[c].threat_count = 0;
    EXPECT_EQ(w->debug_police_look_pick(c, h1), 0u);
    EXPECT_EQ(all[c].threat_count & 3u, 0u);
    w->set_fix_original_bugs(true);
    EXPECT_EQ(w->debug_police_look_pick(c, h1), static_cast<std::uint32_t>(hoods[2]) + 1);
    EXPECT_EQ(all[c].threat_count, 4);
    w->set_fix_original_bugs(false);
    // Three entries (one of the men held): the nearest of them.
    all[hoods[4]].arrested = true;
    EXPECT_EQ(w->debug_police_look_pick(c, h1), static_cast<std::uint32_t>(hoods[2]) + 1);
    EXPECT_EQ(all[c].threat_count & 3u, 3u);
    all[hoods[4]].arrested = false;
}

// 4, the retarget: 0x516770 makes the constable's kind-3 shoot goal (mode
// 0, 0x5658B0); 0x516A70 case 3 re-reads its man every 8th update. Dead -> the pick over his
// crew (his lieutenant, in sight) becomes the target; the lieutenant dead with nobody else in
// sight -> the goal pops and the constable's Patrol under it resumes. The recode's Kill exec
// ended the shoot as soon as its first man fell.
GOC_TEST(squads_r2_shoot_goal_retargets_then_pops_516A70) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 1);
    auto hoods = sq_hoods(*w, 2);
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    int c0 = -1, r0 = -1;
    if (men.empty() || hoods.size() < 2 || !sq_street_run(*w, 12, c0, r0)) {
        std::printf("  (skipped: no constable / hoods / street)\n");
        return;
    }
    const std::size_t c = men[0], l = hoods[0], h = hoods[1];
    const std::uint32_t l1 = static_cast<std::uint32_t>(l) + 1;
    all[l].raw_tag = 31;
    all[l].type_index = 0;
    all[l].crew_leader_index1 = 0;
    all[l].head_index1 = 0;
    all[h].raw_tag = 29;
    all[h].gang = all[l].gang;
    all[h].head_index1 = l1;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == l1 && i != h) all[i].head_index1 = 0;
    for (std::size_t i : {c, l, h}) w->orders().clear(i);
    all[l].wanted = all[l].arrest_on_sight = false;
    all[h].wanted = all[h].arrest_on_sight = false;
    sq_place(all[c], c0, r0);
    sq_place(all[h], c0 + 1, r0);
    sq_place(all[l], c0 + 3, r0);
    w->orders().assign(c, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    all[c].threat_count = 0;
    // 0x516770 L37 -> 0x519470: the holder changes
    // his set and takes one 0x296 draw before the look returns.
    all[c].police_stats[3] = 9;
    all[c].anim_set = 0;
    w->enable_draw_trace(true);
    w->debug_police_shoot(c, h);
    EXPECT_EQ(all[c].anim_set, 9);
    EXPECT_EQ(all[c].frame, 0);
    EXPECT_EQ(w->draw_trace()->size(), 1u);
    w->debug_police_shoot(c, h);  // already shooting, no push
    EXPECT_EQ(w->draw_trace()->size(), 1u);
    w->enable_draw_trace(false);
    const auto* q = w->orders().queue(c);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson &&
           (q->current()->flags & goc::core::kOrderPoliceShoot) != 0 &&
           q->current()->target_index1 == static_cast<std::uint32_t>(h) + 1);
    all[h].alive = false;
    // 0x516A70 L470: phase 0 still runs at the
    // fallen man before the eighth-update test. A clear line and
    // one-cell gap reach the draw arm on the first update.
    all[c].look_tick = 1;
    for (int k = 0; k < 8 && all[c].look_tick == 1; ++k) sq_tick(*w);
    EXPECT(w->orders().debug_goal_phase(c) != 0);
    const auto before = w->police_look_stats().retargets;
    std::uint32_t got = 0;
    int t = 0;
    for (; t < 60; ++t) {
        sq_place(all[l], c0 + 3, r0);
        sq_tick(*w);
        q = w->orders().queue(c);
        if (q && q->current() && q->current()->kind == OrderKind::KillPerson &&
            q->current()->target_index1 != static_cast<std::uint32_t>(h) + 1) {
            got = q->current()->target_index1;
            break;
        }
        if (!q || !q->current() || q->current()->kind != OrderKind::KillPerson) break;
    }
    std::printf("  retargeted after %d ticks to %u (lieutenant %u)\n", t, got, l1);
    EXPECT_EQ(got, l1);
    EXPECT(w->police_look_stats().retargets > before);
    // The lieutenant falls too: nobody left in sight, the goal pops, the Patrol resumes.
    all[l].alive = false;
    const auto ends = w->police_look_stats().shoot_ends;
    for (t = 0; t < 60; ++t) {
        sq_tick(*w);
        q = w->orders().queue(c);
        if (q && q->current() && q->current()->kind == OrderKind::Patrol) break;
    }
    std::printf("  popped after %d ticks\n", t);
    EXPECT(t < 60);
    EXPECT(w->police_look_stats().shoot_ends > ends);
}

// (kinds 0 / 0x10, closed with no port): the squad tick's kind-0 and
// kind-0x10 arms (0x747460 / 0x747540; the detail's 0x5846C0 / 0x5847A0) have no issuer in
// retail. setOrder 0x745860's callers write kinds 30 / 1 / 14 / 33, and every suspending install
// (0x74A4C0's five callers, 0x587310's five) writes 26 or 32. So the recode's squad installs
// (the challenge 0x7496F0 either way, the shoot 0x7457B0) leave a head on kind 0x1A or 0x20,
// never 0 or 0x10, with the beat order (kind 14) kept under them.
GOC_TEST(squads_r2_squad_installs_write_kinds_26_or_32_only) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 2);
    auto hoods = sq_hoods(*w, 2);
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    if (men.size() < 2 || hoods.size() < 2) { std::printf("  (skipped: no men)\n"); return; }
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    const std::size_t hd = men[0];
    const auto kinds_ok = [&](const char* what) {
        const auto* q = w->orders().queue(hd);
        const Order* o = q ? q->current() : nullptr;
        std::printf("  %s: head kind 0x%X\n", what, o ? static_cast<unsigned>(o->kind) : 0xFFu);
        EXPECT(o != nullptr);
        if (!o) return;
        EXPECT(o->kind == OrderKind::KillPerson || o->kind == OrderKind::ArrestEscort);
        EXPECT(o->kind != OrderKind::GoTo && o->kind != OrderKind::ReturnToBase);
        EXPECT(q->pending_count() >= 1 && q->pending().front().kind == OrderKind::Patrol);
    };
    for (int k = 0; k < 2; ++k) {
        const std::size_t a = hoods[static_cast<std::size_t>(k)];
        w->orders().clear(hd);
        w->orders().assign(hd, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
        all[a].fine_col = all[hd].fine_col;
        all[a].fine_row = all[hd].fine_row;
        all[a].suspicion = 255;
        all[hd].attitude_fear.fill(0);
        all[hd].payroll_flags = 0;
        w->orders().clear(a);
        EXPECT(w->debug_police_challenge(hd, a));   // 0x7496F0: 32 (yes) or 26 (no)
        kinds_ok("challenge");
    }
    w->orders().clear(hd);
    w->orders().assign(hd, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    w->debug_police_shoot(hd, hoods[0]);   // 0x7457B0 -> 0x516770 on the head
    kinds_ok("shoot");
}

// ---- Round 4 ---------------------------------------------------------------------------------

namespace {

struct CmdRig {
    std::size_t head = 0, cmd = 0;
    bool ok = false;
};

// A Patrol-list squad head beside gang 0's command, gates open (suspicion over fear).
CmdRig sq_command_rig(World& w) {
    CmdRig r;
    auto men = sq_constables(w, 2);
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const std::uint32_t b1 = w.designated_boss_index1(0);
    if (men.size() < 2 || b1 == 0 || b1 > all.size()) return r;
    for (std::size_t m : men) w.orders().clear(m);
    PoliceSquads& sq = w.police_squads();
    if (!goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol)) return r;
    goc::core::squad_add_member(ents, sq, men[0], men[1]);
    r.head = men[0];
    r.cmd = b1 - 1;
    w.orders().assign(r.head, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    int c0 = -1, r0 = -1;   // away from the station: a street run
    if (!sq_street_run(w, 4, c0, r0)) return r;
    sq_place(all[r.head], c0, r0);
    w.movement().ensure_agent(r.head);
    Entity& c = all[r.cmd];
    c.fine_col = all[r.head].fine_col;
    c.fine_row = all[r.head].fine_row;
    c.sub_x = all[r.head].sub_x;
    c.sub_y = all[r.head].sub_y;
    c.suspicion = 255;
    c.arrested = c.custody = c.held_standing = false;
    all[r.head].attitude_fear.fill(0);
    all[r.head].payroll_flags = 0;
    w.orders().clear(r.cmd);
    Order go = sq_order(OrderKind::Meeting, goc::core::kOrderAutoIssued, 0);
    go.dest_col = static_cast<std::uint16_t>(c.fine_col + 3);
    go.dest_row = c.fine_row;
    w.orders().assign(r.cmd, go);
    r.ok = true;
    return r;
}

}  // namespace

// 5: the squad's challenge 0x7496F0 on a gang command. His vt+0x104
// 0x4616D0 (class 30) holds him (+0x84 |= 0x80, +0xA4 := the squad) and answers yes; case 0x1E
// gives the squad a kind-32 escort with him as +0xBC (its beat order pushed, phase cleared) and
// on him re-types his order to kind 0 under a Stop(0, 10000). Nobody leads him: he keeps his
// cell while the escort goes to the station. The recode never challenged a command.
GOC_TEST(squads_r4_challenged_command_is_held_standing_4616D0_1E) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    EXPECT(w->debug_police_challenge(r.head, r.cmd));
    const Entity& c = all[r.cmd];
    EXPECT(c.arrested && c.held_standing && !c.custody);
    EXPECT_EQ(c.held_by1, static_cast<std::uint32_t>(r.head) + 1);
    const auto* hq = w->orders().queue(r.head);
    EXPECT(hq && hq->current() && hq->current()->kind == OrderKind::ArrestEscort &&
           hq->current()->target_index1 == static_cast<std::uint32_t>(r.cmd) + 1);
    EXPECT(hq && hq->pending_count() >= 1 && hq->pending().front().kind == OrderKind::Patrol);
    const auto* cq = w->orders().queue(r.cmd);
    EXPECT(cq && cq->current() && cq->current()->kind == OrderKind::GoTo);   // +0x10 := 0
    EXPECT_EQ(w->orders().lead_stop(r.cmd), 10000u);
    // Held standing: no second challenge, and he is not led off.
    EXPECT(!w->debug_police_challenge(r.head, r.cmd));
    const std::uint16_t col = c.fine_col, row = c.fine_row;
    for (int t = 0; t < 300; ++t) sq_tick(*w);
    EXPECT(!all[r.cmd].custody);
    EXPECT_EQ(all[r.cmd].fine_col, col);
    EXPECT_EQ(all[r.cmd].fine_row, row);
    EXPECT(all[r.cmd].held_standing);
}

// The squad weekly 0x7425E0 on that goal 32 (its last arm, a class 30): his goal +0x54 is
// deleted; named by a police docket crime he goes on the station list and is set down ON THE
// MAP at the station (0x5D1E50; no custody), and the station walk 0x56D5E0 keeps him while he
// is wanted and named; not named, he stays where he stands, still held. Either way the squad's
// escort ends and its beat order is back. The list rides the save (GOCS v252).
GOC_TEST(squads_r4_weekly_sets_the_command_down_at_the_station_7425E0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int named = 1; named >= 0; --named) {
        auto w = sq_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        sq_tick(*w);
        CmdRig r = sq_command_rig(*w);
        if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
        auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
        const std::uint32_t c1 = static_cast<std::uint32_t>(r.cmd) + 1;
        if (named) {
            goc::core::CrimeEvent ce;
            ce.serial = 0xA5A5;
            ce.order_type = 0x1A;
            ce.owner = 0;
            ce.state = goc::core::CrimeState::Solved;
            ce.grace = 7;   // in its arrest window (0x723FC0 case 4)
            ce.suspects.push_back(c1);
            w->justice().crimes_mutable().push_back(ce);
            all[r.cmd].wanted = true;
        }
        EXPECT(w->debug_police_challenge(r.head, r.cmd));
        const std::uint16_t col = all[r.cmd].fine_col, row = all[r.cmd].fine_row;
        w->set_ticks_per_week(400);
        const std::uint32_t wk = w->week();
        for (int t = 0; t < 2000 && w->week() == wk; ++t) sq_tick(*w);
        EXPECT(w->week() != wk);
        const auto& list = w->justice().police_commands();
        const bool listed = std::find(list.begin(), list.end(), c1) != list.end();
        std::printf("  named %d: listed %d at (%u,%u) from (%u,%u) held %d custody %d\n", named,
                    listed ? 1 : 0, all[r.cmd].fine_col, all[r.cmd].fine_row, col, row,
                    all[r.cmd].held_standing ? 1 : 0, all[r.cmd].custody ? 1 : 0);
        EXPECT_EQ(listed, named != 0);
        EXPECT(!all[r.cmd].custody);
        EXPECT(all[r.cmd].arrested && all[r.cmd].held_standing);
        const auto* hq = w->orders().queue(r.head);
        EXPECT(!(hq && hq->current() && hq->current()->kind == OrderKind::ArrestEscort));
        if (!named) {
            EXPECT_EQ(all[r.cmd].fine_col, col);
            EXPECT_EQ(all[r.cmd].fine_row, row);
        } else {
            EXPECT(all[r.cmd].fine_col != col || all[r.cmd].fine_row != row);   // the station
            const std::string tmp = goctest::temp_fixture("goc_squads_cmdlist");
            EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
            auto w2 = sq_scene1();
            EXPECT(w2.has_value());
            if (!w2) return;
            EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
            const auto& l2 = w2->justice().police_commands();
            EXPECT(l2.size() == 1 && l2.front() == c1);
            std::error_code ec;
            fs::remove(tmp, ec);
        }
    }
}

// ---- Round 5 ---------------------------------------------------------------------------------

namespace {

// A constable standing on a street cell (goal 1: a Patrol order, no walk) and a gang-0 hood
// beside him, not wanted, with no order.
bool sq_latch_rig(World& w, std::size_t& c, std::size_t& g) {
    auto men = sq_constables(w, 1);
    auto hoods = sq_hoods(w, 2);
    int c0 = -1, r0 = -1;
    if (men.empty() || hoods.size() < 2 || !sq_street_run(w, 4, c0, r0)) return false;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    c = men[0];
    g = hoods[0];
    w.orders().clear(c);
    w.orders().clear(g);
    w.orders().assign(c, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    sq_place(all[c], c0, r0);
    sq_place(all[g], c0 + 1, r0);
    all[g].wanted = all[g].arrest_on_sight = false;
    all[c].payroll_flags = 0;
    all[c].threat_count = 0;
    return true;
}

}  // namespace

// 3: the shoot loops' vt+0x88(10, 3, 0, 0) (0x5DD630 -> 0x5DD420 on the
// street cells) reaches a constable through vt+0x60 0x5A40C0: +0x48 := the sender, +0x4C := 0
// (the latch is NOT saved: carry r9). His vt+0x58 0x516A40 plays it on the 16-tick arm
// (vt+0x5C 0x516450, then +0x48 := 0): a non-police sender in sight with the constable on no
// order but his beat -> vt+0xFC 0x516770, the shoot goal on the sender.
GOC_TEST(squads_r5_latched_code0_is_played_and_shot_5A40C0_516A40_516450) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    std::size_t c = 0, g = 0;
    if (!sq_latch_rig(*w, c, g)) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t g1 = static_cast<std::uint32_t>(g) + 1;
    w->debug_police_broadcast(g, 10, 3, 0, false);
    std::uint8_t code = 0xFF;
    EXPECT_EQ(w->debug_police_latch(c, &code), g1);
    EXPECT_EQ(code, 0u);
    {
        const std::string tmp = goctest::temp_fixture("goc_squads_latch");
        EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
        auto w2 = sq_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        // 0x519610 -> 0x5A3440 writes no +0x48 (the sender), so the load has
        // no latch (the code byte +0x4C is dead without it: 0x516A40 plays only on +0x48); the
        // live latch is dropped with the file (a named reduction) and re-latched here.
        EXPECT_EQ(w2->debug_police_latch(c), 0u);
        EXPECT_EQ(w->debug_police_latch(c), 0u);
        std::error_code ec;
        fs::remove(tmp, ec);
        w->debug_police_broadcast(g, 10, 3, 0, false);
        EXPECT_EQ(w->debug_police_latch(c), g1);
    }
    int t = 0;
    for (; t < 80; ++t) {
        sq_place(all[g], all[c].fine_col + 1, all[c].fine_row);
        sq_tick(*w);
        const auto* q = w->orders().queue(c);
        if (q && q->current() && q->current()->kind == OrderKind::KillPerson) break;
    }
    std::printf("  played after %d ticks\n", t);
    const auto* q = w->orders().queue(c);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson &&
           q->current()->target_index1 == g1 &&
           (q->current()->flags & goc::core::kOrderPoliceShoot) != 0);
    EXPECT_EQ(w->debug_police_latch(c), 0u);
}

// 0x516450's payroll arm: the sender a gang man whose shoot goal is on a gang man, and the
// constable on the sender gang's payroll (+0x90 bit g) -> he hears nothing. Off the payroll the
// same shot is answered (vt+0xFC on the sender).
GOC_TEST(squads_r5_paid_constable_ignores_a_gang_gunfight_516450) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int paid = 1; paid >= 0; --paid) {
        auto w = sq_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        sq_tick(*w);
        std::size_t c = 0, g = 0;
        if (!sq_latch_rig(*w, c, g)) { std::printf("  (skipped: no rig)\n"); return; }
        auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
        auto hoods = sq_hoods(*w, 2);
        const std::size_t victim = hoods[1];
        w->orders().assign(g, sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 3,
                                       static_cast<std::uint32_t>(victim) + 1));
        if (paid) all[c].payroll_flags = 1u << all[g].gang;
        w->debug_police_broadcast(g, 10, 3, 0xA, true);   // at once: vt+0x5C
        const auto* q = w->orders().queue(c);
        const bool shot = q && q->current() && q->current()->kind == OrderKind::KillPerson;
        std::printf("  paid %d: shot %d\n", paid, shot ? 1 : 0);
        EXPECT_EQ(shot, paid == 0);
    }
}

// 0x745E70 codes 0 / 3 / 4 on the squad (the head's queue, drained on its 16th tick, or at once):
// a non-police sender -> a kind-26 Kill on him through 0x74A4C0 (the beat order pushed, the
// Kill handed to the men).
GOC_TEST(squads_r5_squad_hears_a_shot_and_takes_a_kill_745E70) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 2);
    auto hoods = sq_hoods(*w, 1);
    int c0 = -1, r0 = -1;
    if (men.size() < 2 || hoods.empty() || !sq_street_run(*w, 4, c0, r0)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    const std::size_t h = men[0], g = hoods[0];
    w->orders().assign(h, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    sq_place(all[h], c0, r0);
    sq_place(all[g], c0 + 2, r0);
    w->orders().clear(g);
    w->debug_police_broadcast(g, 10, 3, 0, true);
    const auto* hq = w->orders().queue(h);
    EXPECT(hq && hq->current() && hq->current()->kind == OrderKind::KillPerson &&
           hq->current()->target_index1 == static_cast<std::uint32_t>(g) + 1);
    EXPECT(hq && hq->pending_count() >= 1 && hq->pending().front().kind == OrderKind::Patrol);
    const auto* mq = w->orders().queue(men[1]);
    EXPECT(mq && mq->current() && (mq->current()->flags & goc::core::kOrderSquadCopy) != 0);
}

// ---- Round 6 ---------------------------------------------------------------------------------

namespace {

// A car (class 12 / 13) of the scenario, or the store size.
std::size_t sq_car(const World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].alive && (all[i].raw_tag == 12 || all[i].raw_tag == 13)) return i;
    return all.size();
}

// A building cell (type 1..11) within `r` of (c0, r0), or false.
bool sq_building_near(const World& w, int c0, int r0, int r, int& bc, int& br, bool door = false) {
    const auto* grid = w.grid();
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx) {
            if (c0 + dx < 0 || r0 + dy < 0) continue;
            const auto* c = grid->at(static_cast<std::uint32_t>(c0 + dx),
                                     static_cast<std::uint32_t>(r0 + dy));
            if (c && c->type >= 1 && c->type <= 11 &&
                (!door || w.movement().door_start(c0 + dx, r0 + dy))) {
                bc = c0 + dx;
                br = r0 + dy;
                return true;
            }
        }
    return false;
}

}  // namespace

// (b): 0x5DD420's street arm hands a car's (class 12 / 13) +0x28
// passengers of class > 0x10 the message too. A constable riding: 0x5A40C0 has no car
// test, so the shoot loops' code 0 (vt+0x60) latches him; vt+0x5C at once (the crime execs' code
// 0xA) is nothing in a car (0x516450's vt+0xA4 0x5DDD60), and his ride's own drain drops the latch.
GOC_TEST(squads_r6_rider_is_latched_not_answered_5DD420_5A40C0_516450) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    std::size_t c = 0, g = 0;
    const std::size_t car = sq_car(*w);
    if (!sq_latch_rig(*w, c, g) || car >= w->entities().all().size()) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t g1 = static_cast<std::uint32_t>(g) + 1;
    sq_place(all[car], all[c].fine_col, all[c].fine_row);
    all[c].aboard = true;
    all[c].vehicle_index1 = static_cast<std::uint32_t>(car) + 1;
    w->debug_police_broadcast(g, 3, 2, 0xA, true);   // at once: vt+0xA4, nothing
    const goc::core::OrderQueue* q = w->orders().queue(c);
    EXPECT(!(q && q->current() && q->current()->kind == OrderKind::KillPerson));
    w->debug_police_broadcast(g, 10, 3, 0, false);   // latched: 0x5A40C0
    EXPECT_EQ(w->debug_police_latch(c), g1);
    // His goal-10 riding arm (0x516A70): ((tick + 8) & 0xF) == 0 -> vt+0x58 plays
    // the latch to vt+0x5C (nothing in a car) and clears it.
    int t = 0;
    for (; t < 400 && w->debug_police_latch(c) != 0; ++t) {
        all[c].aboard = true;
        all[c].vehicle_index1 = static_cast<std::uint32_t>(car) + 1;
        sq_tick(*w);
    }
    std::printf("  dropped after %d ticks\n", t);
    EXPECT_EQ(w->debug_police_latch(c), 0u);
    q = w->orders().queue(c);
    EXPECT(!(q && q->current() && q->current()->kind == OrderKind::KillPerson &&
             q->current()->target_index1 == g1));
}

// 0x5DD420's building arm (mask 1, GetType 1..11): each person of class >= 0x10 on the cell's
// chain. The shoot loops' mask 3 reaches a constable standing in a building; the crime execs'
// mask 2 does not.
GOC_TEST(squads_r6_building_cell_hears_mask_1_only_5DD420) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    std::size_t c = 0, g = 0;
    int bc = -1, br = -1;
    if (!sq_latch_rig(*w, c, g) ||
        !sq_building_near(*w, w->entities().all()[g].fine_col, w->entities().all()[g].fine_row, 6,
                          bc, br)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    sq_place(all[c], bc, br);
    w->debug_police_broadcast(g, 10, 2, 0, false);
    EXPECT_EQ(w->debug_police_latch(c), 0u);
    w->debug_police_broadcast(g, 10, 1, 0, false);
    EXPECT_EQ(w->debug_police_latch(c), static_cast<std::uint32_t>(g) + 1);
}

// The agent's vt+0x5C 0x4255A0 (read): codes 0 / 0xA have no payroll arm (the constable's
// 0x516450), so an agent on the sender gang's payroll still answers a gang gunfight
// (vt+0x100 0x425790, the kind-3 shoot on the sender).
GOC_TEST(squads_r6_agent_has_no_payroll_arm_4255A0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    std::size_t c = 0, g = 0;
    if (!sq_latch_rig(*w, c, g)) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    auto hoods = sq_hoods(*w, 2);
    all[c].raw_tag = 19;   // the F.B.I. agent (class 19)
    w->orders().assign(g, sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 3,
                                   static_cast<std::uint32_t>(hoods[1]) + 1));
    all[c].payroll_flags = 1u << all[g].gang;
    w->debug_police_broadcast(g, 10, 3, 0xA, true);
    const auto* q = w->orders().queue(c);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson &&
           q->current()->target_index1 == static_cast<std::uint32_t>(g) + 1);
}

// The shoot loops' code 0 (0x6F22D0 case 3): the shoot goal in its firing sub-state
// (+0xC == 3, the action-7 row SetPhase writes) on a 16th tick. The recode's Shoot order (kind 3)
// runs that goal as the Kill does: firing (action 7) it broadcasts on one of 16 ticks, aiming
// (action 8) it never does.
GOC_TEST(squads_r6_shoot_order_fires_only_in_sub_state_3_6F22D0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int fire = 1; fire >= 0; --fire) {
        auto w = sq_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        sq_tick(*w);
        std::size_t c = 0, g = 0;
        if (!sq_latch_rig(*w, c, g)) { std::printf("  (skipped: no rig)\n"); return; }
        auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
        auto hoods = sq_hoods(*w, 2);
        w->orders().assign(g, sq_order(OrderKind::Shoot, goc::core::kOrderAutoIssued, 0,
                                       static_cast<std::uint32_t>(hoods[1]) + 1));
        all[g].action = static_cast<std::uint8_t>(fire ? 7 : 8);
        int heard_at = -1;
        for (int t = 0; t < 16 && heard_at < 0; ++t) {
            all[g].look_tick = static_cast<std::uint8_t>(t);
            w->debug_police_gunfire();
            if (w->debug_police_latch(c) == static_cast<std::uint32_t>(g) + 1) heard_at = t;
        }
        std::printf("  action %d: heard at tick %d\n", fire ? 7 : 8, heard_at);
        EXPECT_EQ(heard_at >= 0, fire == 1);
    }
}

// (a) The crime execs' vt+0x88(r, 2, 0xA, 1): the torch's throw arm (0x4D3AB0) speaks
// as it stops to throw. A constable on the street beside the torcher (no payroll, the torcher
// neither wanted nor arrest-on-sight, so his own look never takes him) answers at once
// (0x516450: a non-police sender in sight -> vt+0xFC, the kind-3 shoot on the torcher).
GOC_TEST(squads_r6_torch_throw_broadcasts_code_A_4D3AB0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 1);
    auto hoods = sq_hoods(*w, 1);
    if (men.empty() || hoods.empty()) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::size_t c = men[0], g = hoods[0];
    const auto* grid = w->grid();
    int dc = -1, dr = -1, best = 1 << 20;
    for (std::uint32_t row = 0; row < grid->fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid->fine_width(); ++col) {
            const goc::core::Cell* cl = grid->at(col, row);
            if (!cl || !cl->is_business() || cl->master_col != 0xFFFF ||
                cl->runner_gang == all[g].gang)
                continue;
            const int d = std::max(std::abs(static_cast<int>(col) - all[g].fine_col),
                                   std::abs(static_cast<int>(row) - all[g].fine_row));
            if (d < 6 || d > 25 || d >= best) continue;
            best = d;
            dc = static_cast<int>(col);
            dr = static_cast<int>(row);
        }
    if (dc < 0) { std::printf("  (skipped: no site)\n"); return; }
    all[g].wanted = all[g].arrest_on_sight = false;
    all[c].payroll_flags = 0;
    w->orders().clear(c);
    w->orders().assign(c, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    Order o;
    o.kind = OrderKind::TorchBusiness;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().assign(g, o);
    const std::uint32_t g1 = static_cast<std::uint32_t>(g) + 1;
    const auto stand_by = [&] {   // the constable keeps to the torcher's cell
        // Keep a Patrol walk from stepping the witness behind a wall
        // before the immediate 0x516450 line-of-sight check.
        w->movement().cancel_goto(c);
        w->movement().set_controlled(c, true);
        sq_place(all[c], all[g].fine_col, all[g].fine_row);
        all[c].sub_x = all[g].sub_x;
        all[c].sub_y = all[g].sub_y;
        all[c].threat_count = 0;
    };
    bool thrown = false, shot = false;
    for (int t = 0; t < 6000 && !thrown; ++t) {
        stand_by();
        sq_tick(*w);
        const auto* gq = w->orders().queue(g);
        const Order* cur = gq ? gq->current() : nullptr;
        thrown = !(cur && cur->kind == OrderKind::TorchBusiness && cur->phase() == 0);
        const auto* q = w->orders().queue(c);
        shot = q && q->current() && q->current()->kind == OrderKind::KillPerson &&
               q->current()->target_index1 == g1;
        if (shot && !thrown) {
            std::printf("  shot before the throw arm at tick %d\n", t);
            break;
        }
    }
    std::printf("  thrown %d shot %d\n", thrown ? 1 : 0, shot ? 1 : 0);
    EXPECT(thrown);
    EXPECT(shot);
}

// ---- Round 7 ---------------------------------------------------------------------------------

namespace {

// Scene1 with the app's police wiring (the Economics table, so the formers post their squads),
// as test_police_standing's police_world.
struct SqTables {
    std::optional<goc::data::ActionsTable> actions;
    std::optional<goc::data::EconomicsTable> econ;
    std::optional<goc::assets::PeopleBank> bank;
};

std::optional<World> sq_police_world(SqTables& t) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    t.actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    if (pal)
        t.bank = goc::assets::PeopleBank::load(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal);
    std::ifstream ef(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
    if (ef) {
        const std::vector<std::uint8_t> eraw{std::istreambuf_iterator<char>(ef),
                                             std::istreambuf_iterator<char>()};
        const auto dec = goc::data::xtx_decode(eraw);
        t.econ = goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }
    if (!t.actions || !t.bank || !t.econ) return std::nullopt;
    w.set_actions_table(&*t.actions);
    w.movement().set_actions(&*t.actions);
    w.set_economics_table(&*t.econ);
    goc::core::AnimBankShape shapes(t.bank->anim_count());
    for (std::size_t a = 0; a < t.bank->anim_count(); ++a) {
        const goc::assets::PeopleAnim& anim = t.bank->anim(a);
        shapes[a].resize(anim.size());
        for (std::size_t k = 0; k < anim.size(); ++k) {
            shapes[a][k].n_frames = static_cast<std::uint8_t>(anim[k].frames.size());
            shapes[a][k].strides.assign(anim[k].rates.begin(), anim[k].rates.end());
        }
    }
    w.set_anim_shapes(std::move(shapes));
    wire_app_combat_tables(w);
    return w;
}

}  // namespace

// Goal 1 with +10 = 1 (0x565C30(1, 0)), the post tick 0x747290's wait for its men. 0x743CE0
// while it is on top the squad's update only tests the men (every +0x54 none or of
// kind 4 -> count := 1, then 0x5D2740 case 1 destroys the mode-1 Stop at count 1); the tick runs
// on the squad's NEXT update. So a post head whose men are still walking holds the wait, drops it
// on an update the men all stand, and takes the done bit (phase 1, idle) one update later - never
// on the update the wait goes. Before, the tick re-tested 0x744FE0 every update and set the done
// bit the update the last man stood.
GOC_TEST(squads_r7_post_wait_is_goal_1_until_every_man_stands_743CE0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    SqTables t;
    auto w = sq_police_world(t);
    if (!w) { std::printf("  (skipped: no tables)\n"); return; }
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const auto& all = w->entities().all();
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    // The post heads: a GuardPosition naming the man himself.
    std::vector<std::size_t> heads;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Order* o = cur(i);
        if (o && o->kind == OrderKind::GuardPosition && o->target_index1 == i + 1)
            heads.push_back(i);
    }
    EXPECT(!heads.empty());
    const auto men_free = [&](std::size_t h) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i == h || !all[i].alive) continue;
            const Order* o = cur(i);
            if (!o || o->target_index1 != h + 1) continue;
            if (o->kind != OrderKind::Stand) return false;
        }
        return true;
    };
    const std::uint32_t kWait = goc::core::kOrderSquadWait, kDone = goc::core::kOrderDone;
    std::vector<int> was_wait(all.size(), 0);
    std::vector<std::int64_t> popped_at(all.size(), -1);
    int waits = 0, pops = 0, bad_pop = 0, done_same = 0, done_next = 0, done_late = 0;
    for (int tk = 0; tk < 3000; ++tk) {
        w->advance(w->scheduler().tick_seconds());
        for (const std::size_t h : heads) {
            const Order* o = cur(h);
            if (!o || o->kind != OrderKind::GuardPosition) { was_wait[h] = 0; continue; }
            const bool wt = (o->flags & kWait) != 0;
            if (wt && !was_wait[h]) ++waits;
            if (!wt && was_wait[h]) {
                ++pops;
                if (!men_free(h)) ++bad_pop;           // it ends only with every man free
                if (o->flags & kDone) ++done_same;     // the tick did not run on that update
                popped_at[h] = tk;
            } else if (popped_at[h] >= 0 && (o->flags & kDone)) {
                if (tk - popped_at[h] <= 2) ++done_next;   // the squad's next update
                else ++done_late;
                popped_at[h] = -1;
            } else if (popped_at[h] >= 0 && tk - popped_at[h] > 2) {
                popped_at[h] = -1;   // a man walked off again: phase 1 waits once more
            }
            was_wait[h] = wt ? 1 : 0;
        }
    }
    std::printf("  heads %zu waits %d pops %d done next %d late %d\n", heads.size(), waits, pops,
                done_next, done_late);
    EXPECT(waits >= 1);
    EXPECT(pops >= 1);
    EXPECT_EQ(bad_pop, 0);
    EXPECT_EQ(done_same, 0);
    EXPECT(done_next >= 1);
    EXPECT_EQ(done_late, 0);
}

// Lane squads r8 re-pin (was the r7 "frozen cadence" pin): while the squad's goal 6 is on,
// 0x743CE0 prunes on (tick % 12) == 0 and drains on ((tick + 8) & 0xF) == 0, then
// 0x5DF4C0 runs the goal's children through 0x405312 = 0x5E0160, which calls vt+0x4C with the
// child on top (@0x5E01BD: a walk runs 0x516A70 case 2, ++tick) or, with none, pushes Stop(1, 0)
// and ++tick (@0x5E01F3-@0x5E0203). So the tick moves on every update; r7 read it frozen (it
// missed 0x5E0160; withdrawn). The squad keeps its goal 6 here: the man is far down the
// street (no sight, no reach), and the squad is put back each update so it never arrives.
GOC_TEST(squads_r7_squad_kill_holds_goal_6_with_its_cadence_743CE0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto men = sq_constables(*w, 2);
    auto hoods = sq_hoods(*w, 1);
    int c0 = -1, r0 = -1;
    if (men.size() < 2 || hoods.empty() || !sq_street_run(*w, 16, c0, r0)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    const std::size_t h = men[0], g = hoods[0];
    w->orders().assign(h, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    sq_place(all[h], c0, r0);
    sq_place(all[men[1]], c0, r0);
    sq_place(all[g], c0 + 2, r0);
    w->orders().clear(g);
    w->debug_police_broadcast(g, 10, 3, 0, true);   // 0x745E70 code 0: the squad's Kill
    sq_place(all[g], c0 + 15, r0);                  // out of the ring (10) and the reach (7)
    const std::uint32_t kP = goc::core::kOrderSquadPursuit;
    const auto hcur = [&]() -> const Order* {
        const auto* q = w->orders().queue(h);
        return q ? q->current() : nullptr;
    };
    EXPECT(hcur() && hcur()->kind == OrderKind::KillPerson && (hcur()->flags & kP) == 0);
    for (int k = 0; k < 8 && hcur() && (hcur()->flags & kP) == 0; ++k) sq_tick(*w);
    EXPECT(hcur() && hcur()->kind == OrderKind::KillPerson && (hcur()->flags & kP) != 0);
    const auto* mq = w->orders().queue(men[1]);
    EXPECT(mq && mq->current() && (mq->current()->flags & goc::core::kOrderSquadCopy) != 0 &&
           (mq->current()->flags & kP) != 0);   // the man's goal-6 copy (0x568CF0)
    if (!hcur() || (hcur()->flags & kP) == 0) return;
    const std::uint32_t h1 = static_cast<std::uint32_t>(h) + 1;
    int moved = 0, still = 0, lost = 0, n = 0, prune_due = 0, pruned = 0, drain_due = 0,
        drained = 0, move_due = 0;
    for (int x = 0; x < 256; ++x) {
        const Order* o = hcur();
        if (!o || o->kind != OrderKind::KillPerson || (o->flags & kP) == 0) { ++lost; break; }
        sq_place(all[h], c0, r0);
        sq_place(all[g], c0 + 15, r0);
        all[h].look_tick = static_cast<std::uint8_t>(x);
        const unsigned t = static_cast<std::uint8_t>(x);   // carry r10: look_tick is the byte read as is
        all[h].threat[0] = 0;   // a dead slot: the prune drops it
        all[h].threat_count = 1;
        PoliceSquad* q = sq.find(h1);
        if (!q) { ++lost; break; }
        q->inbox.push_back({h1, 7});   // the squad itself: drained, then nothing (0x745E70 L111)
        // 0x5DF4C0 sub-state 0 with mode 1 returns without 0x405312: no child runs
        // and the tick stays on that one update.
        const bool sub0 = goc::core::squad_goal_sub(o->flags) == 0 &&
                          (o->flags & goc::core::kOrderSquadMode4) == 0;
        sq_tick(*w);
        sq_tick(*w);
        ++n;
        const bool mv = all[h].look_tick != static_cast<std::uint8_t>(x);
        if (!sub0) {
            ++move_due;
            if (mv) ++moved;
        } else if (!mv) {
            ++still;
        }
        q = sq.find(h1);
        bool left = false;
        if (q)
            for (const auto& m : q->inbox) left = left || m.man_index1 == h1;
        if (t % 12 == 0) {
            ++prune_due;
            if ((all[h].threat_count & 3u) == 0) ++pruned;
        }
        if (((t + 8) & 0xF) == 0) {
            ++drain_due;
            if (!left) ++drained;
        }
        if (q) q->inbox.clear();
    }
    std::printf("  updates %d moved %d/%d still %d lost %d prune %d/%d drain %d/%d\n", n, moved,
                move_due, still, lost, pruned, prune_due, drained, drain_due);
    EXPECT_EQ(lost, 0);
    EXPECT_EQ(moved, move_due);
    EXPECT_EQ(still, n - move_due);
    EXPECT(move_due > 200);
    EXPECT_EQ(pruned, prune_due);
    EXPECT_EQ(drained, drain_due);
    EXPECT(prune_due > 0 && drain_due > 0);
    // 0x74A360 -> 0x568F20: suspended, the order keeps no goal.
    w->orders().suspend_install(h, sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 0),
                                OrderSystem::SuspendRule::Squad);
    const auto* hq = w->orders().queue(h);
    EXPECT(hq && hq->pending_count() >= 1 && hq->pending().front().kind == OrderKind::KillPerson &&
           (hq->pending().front().flags & goc::core::kOrderSquadGoals) == 0);
}

// Lane squads r8: 0x747B30 is the squad's own Kill executor. 0x74A4C0 hands the men goal-less
// copies, which their Update parks at once (0x516A70: Stop(1, 0), kind 4). Phase 0:
// a man not idle (vt+0xD0 0x744FE0: here a man on a kind-3 copy) -> the wait (goal 1) until every
// man is none or kind 4 (0x743CE0); then the crew mark (+0x84 |= 0x40 on a class 28 /
// 31 target, or a class 29's +0xBC head, and his +0x114 men), goal 6 with order +0x20 := men + 1
// when the squad sees him (vt+0xBC), and the men's goal-6 copies (vt+0xC8). With him in sight and
// reach the goal ends (sub-state 4: 0x74AC10's vote) and phase 1 with +0x20 > 0 gives the squad
// its goal 3 and the men kind-3 copies (0x568870 case 3, vt+0xC8); the Kill waits under it in
// phase 2. He dies: the done bit, the Kill goes, the copies go.
GOC_TEST(squads_r8_squad_kill_gate_mark_pursuit_and_shoot_747B30) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);   // the shoot goals hold (no strike)
    sq_tick(*w);
    auto men = sq_constables(*w, 3);
    auto hoods = sq_hoods(*w, 1);
    int c0 = -1, r0 = -1;
    if (men.size() < 3 || hoods.empty() || !sq_street_run(*w, 6, c0, r0)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[2]));
    const std::size_t h = men[0], g = hoods[0];
    const std::uint32_t g1 = static_cast<std::uint32_t>(g) + 1;
    w->orders().assign(h, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    sq_place(all[h], c0, r0);
    sq_place(all[men[1]], c0, r0);
    sq_place(all[men[2]], c0 + 1, r0);
    sq_place(all[g], c0 + 3, r0);
    w->orders().clear(g);
    all[g].wanted = false;
    w->debug_police_broadcast(g, 10, 3, 0, true);   // the squad's Kill on him (0x745E70 code 0)
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    EXPECT(cur(h) && cur(h)->kind == OrderKind::KillPerson && cur(h)->target_index1 == g1);
    EXPECT(cur(men[1]) && (cur(men[1])->flags & goc::core::kOrderSquadCopy) != 0);
    // men[2] busy on a kind-3 copy: 0x744FE0 false.
    Order busy = sq_order(OrderKind::KillPerson,
                          goc::core::kOrderAutoIssued | goc::core::kOrderSquadCopy |
                              goc::core::kOrderPoliceShoot,
                          0, g1);
    busy.target_id = all[g].id;
    w->orders().suspend_install(men[2], busy, OrderSystem::SuspendRule::AsIs);
    sq_tick(*w);
    sq_tick(*w);
    EXPECT(cur(men[1]) && cur(men[1])->kind == OrderKind::Stand &&
           (cur(men[1])->flags & goc::core::kOrderSquadCopy) != 0);   // parked: kind 4
    EXPECT(cur(h) && (cur(h)->flags & goc::core::kOrderSquadWait) != 0 && cur(h)->phase() == 0);
    EXPECT(!all[g].wanted);
    w->orders().drop_current(men[2]);   // his goal 3 ends: parked (0x516A70)
    EXPECT(cur(men[2]) && cur(men[2])->kind == OrderKind::Stand);
    int t = 0;
    for (; t < 12 && cur(h) && (cur(h)->flags & goc::core::kOrderSquadPursuit) == 0; ++t)
        sq_tick(*w);
    std::printf("  goal 6 after %d ticks, +0x20 %d\n", t, cur(h) ? cur(h)->money : -1);
    EXPECT(cur(h) && (cur(h)->flags & goc::core::kOrderSquadPursuit) != 0 && cur(h)->phase() == 1);
    EXPECT(cur(h) && (cur(h)->flags & goc::core::kOrderSquadWait) == 0);
    EXPECT(cur(h) && cur(h)->money == 3);   // in the ring: +0xA4 (2) + 1
    const bool marked = all[g].raw_tag == 31 || all[g].raw_tag == 28 || all[g].head_index1 != 0;
    EXPECT_EQ(all[g].wanted, marked);
    for (int k = 1; k <= 2; ++k) {
        const Order* mo = cur(men[static_cast<std::size_t>(k)]);
        EXPECT(mo && mo->kind == OrderKind::KillPerson && mo->target_index1 == g1 &&
               (mo->flags & (goc::core::kOrderSquadCopy | goc::core::kOrderSquadPursuit)) ==
                   (goc::core::kOrderSquadCopy | goc::core::kOrderSquadPursuit));
    }
    // In sight and reach: the goal ends and the squad shoots.
    for (t = 0; t < 40; ++t) {
        sq_place(all[g], c0 + 3, r0);
        if (cur(h) && (cur(h)->flags & goc::core::kOrderPoliceShoot) != 0) break;
        sq_tick(*w);
    }
    std::printf("  goal 3 after %d ticks\n", t);
    const auto* hq = w->orders().queue(h);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::KillPerson &&
           (cur(h)->flags & goc::core::kOrderPoliceShoot) != 0);
    EXPECT(hq && hq->pending_count() >= 1 && hq->pending().front().kind == OrderKind::KillPerson &&
           hq->pending().front().phase() == 2 &&
           (hq->pending().front().flags & goc::core::kOrderSquadGoals) == 0);
    for (int k = 1; k <= 2; ++k) {
        const Order* mo = cur(men[static_cast<std::size_t>(k)]);
        EXPECT(mo && mo->kind == OrderKind::KillPerson &&
               (mo->flags & (goc::core::kOrderSquadCopy | goc::core::kOrderPoliceShoot)) ==
                   (goc::core::kOrderSquadCopy | goc::core::kOrderPoliceShoot));
    }
    // He dies: the shoot goals end, the Kill's phase 2 sets the done bit, the Kill goes.
    all[g].alive = false;
    for (t = 0; t < 200; ++t) {
        sq_tick(*w);
        if (cur(h) && cur(h)->kind == OrderKind::Patrol) break;
    }
    std::printf("  Kill gone after %d ticks\n", t);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::Patrol);
    sq_tick(*w);   // the look pass's first step drops the stale copies (police_squad_copies)
    sq_tick(*w);
    for (int k = 1; k <= 2; ++k) {
        const Order* mo = cur(men[static_cast<std::size_t>(k)]);
        EXPECT(!mo || (mo->flags & goc::core::kOrderSquadCopy) == 0);
    }
}

// Lane squads r9: 0x747B30's done arm (@0x747E7D-@0x747EA9) pops the next order as
// +0x54 and runs vt+0xC8 = 0x747F90, which writes a copy of it over each man's +0x54. A squad Kill
// suspended under the one that ends lost its goals (0x568F20), so each man's copy names its
// target and has no goal (his Update then parks it, kind 4). Before, the men kept their copies of
// the ended Kill. With a non-Kill order next (here the patrol), the men's copies go at once (the
// man's own order stands for the parked goal-less copy, the round-1 reduction).
GOC_TEST(squads_r9_done_arm_hands_the_next_order_to_the_men_747B30_747F90) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto men = sq_constables(*w, 3);
    auto hoods = sq_hoods(*w, 2);
    int c0 = -1, r0 = -1;
    if (men.size() < 3 || hoods.size() < 2 || !sq_street_run(*w, 16, c0, r0)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    for (std::size_t m : men) w->orders().clear(m);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[2]));
    const std::size_t h = men[0], ga = hoods[0], gb = hoods[1];
    const std::uint32_t a1 = static_cast<std::uint32_t>(ga) + 1, b1 = static_cast<std::uint32_t>(gb) + 1;
    for (std::size_t m : men) sq_place(all[m], c0, r0);
    sq_place(all[ga], c0 + 15, r0);   // out of the ring and the reach: no shoot
    sq_place(all[gb], c0 + 15, r0);
    w->orders().clear(ga);
    w->orders().clear(gb);
    w->orders().assign(h, sq_order(OrderKind::Patrol, goc::core::kOrderAutoIssued, 0));
    const auto kill = [&](std::size_t g) {
        Order k = sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0,
                           static_cast<std::uint32_t>(g) + 1);
        k.target_id = all[g].id;
        k.dest_col = all[g].fine_col;
        k.dest_row = all[g].fine_row;
        return k;
    };
    // 0x74A4C0 twice: Kill A, then Kill B over it (A suspended, phase 0, no goals).
    w->orders().suspend_install(h, kill(ga), OrderSystem::SuspendRule::Squad);
    w->orders().suspend_install(h, kill(gb), OrderSystem::SuspendRule::Squad);
    for (std::size_t k = 1; k < 3; ++k) {
        Order c = kill(gb);
        c.flags |= goc::core::kOrderSquadCopy;
        w->orders().suspend_install(men[k], c, OrderSystem::SuspendRule::AsIs);
    }
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    EXPECT(cur(h) && cur(h)->target_index1 == b1);
    all[gb].alive = false;   // the done bit
    int t = 0;
    for (; t < 20 && cur(h) && cur(h)->target_index1 == b1; ++t) sq_tick(*w);
    std::printf("  Kill B done after %d ticks\n", t);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::KillPerson && cur(h)->target_index1 == a1);
    for (std::size_t k = 1; k < 3; ++k) {
        const Order* mo = cur(men[k]);
        EXPECT(mo && (mo->flags & goc::core::kOrderSquadCopy) != 0 && mo->target_index1 == a1);
    }
    // Kill A ends with the patrol next: the copies go on that same update.
    all[ga].alive = false;
    for (t = 0; t < 20 && cur(h) && cur(h)->kind != OrderKind::Patrol; ++t) sq_tick(*w);
    std::printf("  Kill A done after %d ticks\n", t);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::Patrol);
    for (std::size_t k = 1; k < 3; ++k) {
        const Order* mo = cur(men[k]);
        EXPECT(!mo || (mo->flags & goc::core::kOrderSquadCopy) == 0);
    }
}

// Lane squads r9: 0x747B30 phase 1 (@0x747D7D-@0x747DB2): the target's cell a building
// (0x4080C6 = 0x6064C0) and the squad on that cell -> `call [eax+30h]` on the target, his class
// Die (class 29 / 31 / 28: 0x6F84B0 / 0x496FF0 / 0x4C7700), then phase 2; phase 2 sees him dying
// and sets the done bit. Before, the squad only went to phase 2 and he lived.
GOC_TEST(squads_r9_squad_on_the_targets_building_cell_runs_his_die_747B30) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto men = sq_constables(*w, 1);
    auto hoods = sq_hoods(*w, 1);
    int c0 = -1, r0 = -1, bc = -1, br = -1;
    if (men.empty() || hoods.empty() || !sq_street_run(*w, 6, c0, r0) ||
        !sq_building_near(*w, c0, r0, 6, bc, br)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    w->orders().clear(men[0]);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    const std::size_t h = men[0], g = hoods[0];
    w->orders().clear(g);
    sq_place(all[h], bc, br);
    sq_place(all[g], bc, br);
    Order k = sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 1,
                       static_cast<std::uint32_t>(g) + 1);
    k.target_id = all[g].id;
    k.money = 2;   // +0x20 > 0: without the building arm this would be the shoot
    w->orders().assign(h, k);
    const auto before = w->police_look_stats().squad_dies;
    int t = 0;
    for (; t < 8 && all[g].alive; ++t) {
        sq_place(all[h], bc, br);
        sq_tick(*w);
    }
    std::printf("  Die after %d ticks (stats %llu)\n", t,
                static_cast<unsigned long long>(w->police_look_stats().squad_dies - before));
    EXPECT(!all[g].alive);
    EXPECT_EQ(w->police_look_stats().squad_dies - before, 1u);
    const auto* q = w->orders().queue(h);
    const Order* o = q ? q->current() : nullptr;
    EXPECT(!o || o->kind != OrderKind::KillPerson || (o->flags & goc::core::kOrderPoliceShoot) == 0);
}

// Lane squads r9: the in-car switch. A backup squad riding its car (goal 10 sub-state 2, the
// journey's Drive): 0x743CE0 runs 0x516A70's case-10 riding arm on the squad (++tick,
// ((tick + 8) & 0xF) == 0 -> vt+0x58 = 0x745DE0, the squad's drain) and puts the squad on the
// car's Pos. The drained message meets 0x745E70's in-car switch (vt+0xA4 = 0x5DDD60): codes 0 /
// 3 / 4 -> the car's vt+0x40 = 0x615730 (L113), anything else -> nothing (no Kill on the street
// switch). The car pulls in, parks and calls its riders; they alight, and the squad walks the rest
// of the way to the ride's dest (sub-state 3).
static void check_squad_ride_message(bool at_door, bool nested = false) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    SqTables tb;
    auto w = sq_police_world(tb);
    if (!w) { std::printf("  (skipped: no tables)\n"); return; }
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const auto& all = w->entities().all();
    std::size_t k = SIZE_MAX, head = 0;
    std::uint32_t car1 = 0;
    for (int tk = 0; tk < 6000 && k == SIZE_MAX; ++tk) {
        w->advance(w->scheduler().tick_seconds());
        for (std::size_t s = 0; s < w->debug_backup_squads(); ++s) {
            const std::size_t hh = w->debug_backup_squad(s).head;
            std::uint32_t c1 = 0;
            if (w->driving().car_goal_sub_state(hh, &c1) == 2 && c1 != 0 &&
                w->police_squads().find(static_cast<std::uint32_t>(hh) + 1)) {
                k = s;
                head = hh;
                car1 = c1;
                break;
            }
        }
    }
    if (at_door) EXPECT(k != SIZE_MAX);
    if (k == SIZE_MAX) { std::printf("  (skipped: no squad rode)\n"); return; }
    const std::uint32_t h1 = static_cast<std::uint32_t>(head) + 1;
    // Lane gaptraffic r25: the squad's car stands where 0x576F50 the vt+0x3C sets it down, on the
    // spiral from the department's Pos6 (a column of lane cells the other squads' routes cross), not beside
    // the men. The car's pull-out waits (0x6121F0 case 2: the cell's counters 0x614400 set by
    // the cars routed through it must be zero) with only its park node on the list, and 0x615730 returns at
    // once while the head node is that kind-2 node (sub_404250(0) -> +0 == 2): a shot sent in the goal's
    // sub-state 2 before the car has pulled out does nothing. The pull-in this pin reads is the car with its
    // route, so stage the shots from there.
    const auto pulled_out = [&]() {
        const auto* m = const_cast<goc::core::TrafficSystem&>(w->traffic()).truck_mover(car1 - 1);
        return m && !m->nodes.empty() && m->nodes.front().kind != 2;
    };
    int pull_wait = 0;
    for (; pull_wait < 3000 && !pulled_out(); ++pull_wait) w->advance(w->scheduler().tick_seconds());
    std::printf("  the car pulled out after %d ticks\n", pull_wait);
    EXPECT(pulled_out());
    auto hoods = sq_hoods(*w, 1);
    if (at_door) EXPECT(!hoods.empty());
    if (hoods.empty()) { std::printf("  (skipped: no hood)\n"); return; }
    const std::uint32_t g1 = static_cast<std::uint32_t>(hoods[0]) + 1;
    const auto stops0 = w->police_look_stats().squad_car_stops;
    const auto cur = [&]() -> const Order* {
        const auto* q = w->orders().queue(head);
        return q ? q->current() : nullptr;
    };
    if (nested) {
        // The real journey is moving. Stage its parent goal 6 losing
        // the target, the vt+EC call at 0x5DEA26.
        auto* hunt = w->orders().current_mutable(head);
        EXPECT(hunt != nullptr);
        if (!hunt) return;
        hunt->kind = OrderKind::KillPerson;
        hunt->flags = goc::core::kOrderAutoIssued | goc::core::kOrderSquadPursuit;
        hunt->target_index1 = 0;
        const auto parent = w->orders().walk_parents(head);
        EXPECT_EQ(parent[0], 6);
        for (int tick = 0; tick < 10 && w->police_look_stats().squad_car_stops == stops0; ++tick)
            w->advance(w->scheduler().tick_seconds());
        EXPECT_EQ(w->police_look_stats().squad_car_stops, stops0 + 1);
        const auto after = w->orders().walk_parents(head);
        EXPECT_EQ(after[0], 10);
        EXPECT_EQ(after[1], 6);
        for (int tick = 0; tick < 3000 && w->driving().car_goal_sub_state(head); ++tick)
            w->advance(w->scheduler().tick_seconds());
        EXPECT_EQ(w->driving().car_goal_sub_state(head), 0);
        EXPECT_EQ(w->police_look_stats().squad_car_stops, stops0 + 1);
        return;
    }
    // Code 7 and code 0xA in the car: the in-car switch has no arm for them.
    w->police_squads().find(h1)->inbox.push_back({g1, 7});
    w->police_squads().find(h1)->inbox.push_back({g1, 0xA});
    int t = 0;
    for (; t < 40 && !w->police_squads().find(h1)->inbox.empty() &&
           w->driving().car_goal_sub_state(head) == 2;
         ++t)
        w->advance(w->scheduler().tick_seconds());
    if (at_door) EXPECT_EQ(w->driving().car_goal_sub_state(head), 2);
    if (w->driving().car_goal_sub_state(head) != 2) { std::printf("  (skipped: ride ended)\n"); return; }
    EXPECT(w->police_squads().find(h1)->inbox.empty());
    EXPECT_EQ(w->police_look_stats().squad_car_stops, stops0);
    EXPECT(cur() && cur()->kind == OrderKind::Patrol);
    // The squad rides on the car's Pos.
    EXPECT(all[head].fine_col == all[car1 - 1].fine_col && all[head].fine_row == all[car1 - 1].fine_row);
    // Code 0: drained on the riding arm's cadence, the car pulls in.
    w->police_squads().find(h1)->inbox.push_back({g1, 0});
    for (t = 0; t < 40 && w->police_look_stats().squad_car_stops == stops0; ++t)
        w->advance(w->scheduler().tick_seconds());
    std::printf("  code 0 drained after %d ticks\n", t);
    EXPECT_EQ(w->police_look_stats().squad_car_stops, stops0 + 1);
    EXPECT(cur() && cur()->kind == OrderKind::Patrol);   // no Kill: the in-car switch only
    if (at_door) {
        // 0x5DDD60 0x745E70: the same sender now
        // causes a Kill even though the head is still physically aboard.
        for (t = 0; t < 3000 && w->driving().car_goal_sub_state(head) == 2; ++t)
            w->advance(w->scheduler().tick_seconds());
        EXPECT_EQ(w->driving().car_goal_sub_state(head), 3);
        EXPECT(all[head].aboard);
        w->person_message(head, hoods[0], 0);
        EXPECT(cur() && cur()->kind == OrderKind::KillPerson && cur()->target_index1 == g1);
        // 0x74A4C0,39-42 retains goal 10 on the new order.
        std::uint32_t kept = 0;
        EXPECT_EQ(w->driving().car_goal_sub_state(head, &kept), 3);
        EXPECT_EQ(kept, car1);
        EXPECT_EQ(w->police_look_stats().squad_car_stops, stops0 + 2);
    }
    for (t = 0; t < 3000 && w->driving().car_goal_sub_state(head) != 0; ++t)
        w->advance(w->scheduler().tick_seconds());
    std::printf("  ride over after %d ticks, squad phase %u\n", t,
                static_cast<unsigned>(w->debug_backup_squad(k).phase));
    EXPECT_EQ(w->driving().car_goal_sub_state(head), 0);
    EXPECT(!all[head].aboard);
}

GOC_TEST(squads_r9_riding_squad_pulls_its_car_in_on_a_shot_745E70_615730) {
    check_squad_ride_message(false);
}

GOC_TEST(r7_nested_car_goal_promotes_once_on_lost_target) {
    check_squad_ride_message(true, true);
}

GOC_TEST(ext61_alighting_squad_takes_kill_and_keeps_goal10_745E70) {
    check_squad_ride_message(true);
}

// ---- Round 10 ----------------------------------------------------------------------------------

namespace {

// A squad of `n_men` men of the Guard list (head first) standing on (c0, r0), its kind-1 order as
// the former books it (0x575330): the head's GuardLocation naming himself, flags clear, the men on
// a Stand naming him.
struct GuardRig {
    std::vector<std::size_t> men;   // [0] the head
    bool ok = false;
};

GuardRig sq_guard_rig(World& w, std::size_t n, int c0, int r0) {
    GuardRig g;
    g.men = sq_constables(w, n);
    if (g.men.size() < n) return g;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    for (std::size_t m : g.men) w.orders().clear(m);
    PoliceSquads& sq = w.police_squads();
    if (!goc::core::promote_to_squad_head(ents, sq, g.men[0], SquadList::Guard)) return g;
    for (std::size_t k = 1; k < n; ++k) goc::core::squad_add_member(ents, sq, g.men[0], g.men[k]);
    const std::uint32_t h1 = static_cast<std::uint32_t>(g.men[0]) + 1;
    for (std::size_t m : g.men) {
        sq_place(all[m], c0, r0);
        w.movement().ensure_agent(m);
    }
    Order head = sq_order(OrderKind::GuardLocation, goc::core::kOrderAutoIssued, 0, h1);
    head.dest_col = static_cast<std::uint16_t>(c0);
    head.dest_row = static_cast<std::uint16_t>(r0);
    head.dest_sub_x = head.dest_sub_y = 48;
    w.orders().assign(g.men[0], head);
    for (std::size_t k = 1; k < n; ++k)
        w.orders().assign(g.men[k], sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 0, h1));
    g.ok = true;
    return g;
}

}  // namespace

// Lane squads r10: the class-18 guard squad's kind-1 tick 0x747A30. Phases 0 / 1 are 0x747290's
// (idle -> phase 1 and the route home 0x744A70; phase 1 idle -> the done bit). The done arm
// (@0x747ADF-@0x747B1E) tests the head alone: on the order's cell -> Stop(0, 12000) (the hold, no
// hand-off); off it -> the done bit and the phase cleared, and the next tick walks the squad
// home. Before, the recode's guard head ran the gang man's guard (0x4CBD00): no phases, no done
// bit, a walk back by ring cell.
GOC_TEST(squads_r10_guard_head_holds_then_walks_home_747A30) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    int c0 = -1, r0 = -1, bc = -1, br = -1;
    if (!sq_street_run(*w, 12, c0, r0) || !sq_building_near(*w, c0, r0, 6, bc, br, true)) {
        std::printf("  (skipped: no rig)\n");
        return;
    }
    // The squad stands inside a building (the former sets it down on the anchor cell).
    GuardRig g = sq_guard_rig(*w, 1, bc, br);
    if (!g.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::size_t h = g.men[0];
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    const std::uint32_t kDone = goc::core::kOrderDone;
    // Phases 0 and 1 on the cell: the done bit comes.
    int t = 0;
    for (; t < 60 && !(cur(h) && (cur(h)->flags & kDone)); ++t) sq_tick(*w);
    std::printf("  done bit after %d ticks\n", t);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::GuardLocation && (cur(h)->flags & kDone) != 0);
    // The done arm on the cell holds (Stop(0, 12000)); the order stays and the head stays.
    for (int k = 0; k < 60; ++k) sq_tick(*w);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::GuardLocation && (cur(h)->flags & kDone) != 0);
    EXPECT(all[h].fine_col == bc && all[h].fine_row == br);
    // The pull: a squad Kill over the guard (0x74A360 clears the bit and the phase; the hold goes),
    // the squad moved off, the Kill gone (suspend_install / drop_current).
    w->orders().suspend_install(h, sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0),
                                OrderSystem::SuspendRule::Squad);
    // Use the actual exterior door returned by 0x564060.
    // An arbitrary distant pavement also tests unrelated intermediate
    // traffic and may have no route into this neighbourhood.
    goc::core::Msvc1998Rng probe;
    probe.restore_state(w->debug_rng_state());
    goc::core::CivilianDirector::DoorPoint door;
    const bool valid = w->civilians().door_exit_5c4610(bc, br, w->movement(), probe, door);
    EXPECT(valid);
    if (!valid) return;
    EXPECT(door.col != bc || door.row != br);
    sq_place(all[h], door.col, door.row);
    w->movement().cancel_goto(h);
    w->orders().drop_current(h);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::GuardLocation && (cur(h)->flags & kDone) == 0 &&
           cur(h)->phase() == 0);
    // 0x747A30: the guard has to return to the cell
    // itself. Stopping on a neighbouring door cell is insufficient.
    for (t = 0; t < 4; ++t) sq_tick(*w);
    EXPECT(cur(h) && cur(h)->phase() == 1);
    const auto on_post = [&] { return all[h].fine_col == bc && all[h].fine_row == br; };
    for (t = 0; t < 600; ++t) {
        sq_tick(*w);
        if (on_post() && cur(h) && (cur(h)->flags & kDone)) break;
    }
    std::printf("  guard from door %d,%d to %d,%d now %d,%d after %d ticks\n",
                door.col, door.row, bc, br, all[h].fine_col, all[h].fine_row, t);
    EXPECT(on_post());
    EXPECT(cur(h) && cur(h)->kind == OrderKind::GuardLocation && (cur(h)->flags & kDone) != 0);
    // The done arm itself: the bit set with the head off the post clears the bit and the phase.
    w->orders().suspend_install(h, sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0),
                                OrderSystem::SuspendRule::Squad);
    w->orders().drop_current(h);
    sq_place(all[h], c0 + 5, r0);
    w->movement().cancel_goto(h);
    w->orders().current_mutable(h)->flags |= kDone;
    w->orders().current_mutable(h)->set_phase(1);
    bool cleared = false;
    for (t = 0; t < 4 && !cleared; ++t) {
        sq_tick(*w);
        cleared = cur(h) && (cur(h)->flags & kDone) == 0;
    }
    EXPECT(cleared);
}

// Lane squads r10: 0x747A30 phase 0 / 1 wait on vt+0xD0 (0x744FE0): a man still walking (his copy
// of the order, kind 1) is not idle, so the squad's Stop(1, 0) holds the order in phase 0 with no
// done bit until he stands.
GOC_TEST(squads_r10_guard_waits_for_a_walking_man_747A30_744FE0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    int c0 = -1, r0 = -1;
    if (!sq_street_run(*w, 14, c0, r0)) { std::printf("  (skipped: no rig)\n"); return; }
    GuardRig g = sq_guard_rig(*w, 2, c0, r0);
    if (!g.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const std::size_t h = g.men[0], m = g.men[1];
    const std::uint32_t h1 = static_cast<std::uint32_t>(h) + 1;
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    // The man holds a walking copy to a cell ten away (phase 1, the done bit clear).
    Order walk = sq_order(OrderKind::GuardLocation, goc::core::kOrderAutoIssued, 1, h1);
    walk.dest_col = static_cast<std::uint16_t>(c0 + 10);
    walk.dest_row = static_cast<std::uint16_t>(r0);
    walk.dest_sub_x = walk.dest_sub_y = 48;
    w->orders().suspend_install(m, walk, OrderSystem::SuspendRule::AsIs);
    for (int t = 0; t < 8; ++t) sq_tick(*w);
    EXPECT(cur(m) && cur(m)->kind != OrderKind::Stand);
    EXPECT(cur(h) && cur(h)->kind == OrderKind::GuardLocation &&
           (cur(h)->flags & goc::core::kOrderDone) == 0 && cur(h)->phase() == 0);
    // He stands: the squad goes on to phase 1 and the done bit.
    w->movement().cancel_goto(m);
    w->orders().clear(m);
    w->orders().assign(m, sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 0, h1));
    int t = 0;
    for (; t < 80 && !(cur(h) && (cur(h)->flags & goc::core::kOrderDone)); ++t) sq_tick(*w);
    std::printf("  done after %d ticks\n", t);
    EXPECT(cur(h) && (cur(h)->flags & goc::core::kOrderDone) != 0);
}

// Lane squads r10: 0x7496F0 (the goal-32 push) ends in vt+0xC8 0x747F90: the escort record is new
// and has no goal list yet, so each man's copy has none and his Update parks it (0x516A70 L334-
// L341: Stop(1, 0), kind := 4). The recode's copy is the kind-4 Stand with the copy mark; it lasts
// while the squad's current order is the escort, and 0x746950 case 3 reads the men through
// vt+0xD0 at the station. Before, the escort was not handed to the men.
GOC_TEST(squads_r10_escort_is_handed_to_the_men_as_a_parked_copy_7496F0_747F90) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto* sqd = w->police_squads().find(static_cast<std::uint32_t>(r.head) + 1);
    EXPECT(sqd && sqd->members.size() == 1);
    if (!sqd || sqd->members.empty()) return;
    const std::size_t man = sqd->members[0] - 1;
    EXPECT(w->debug_police_challenge(r.head, r.cmd));
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    EXPECT(cur(r.head) && cur(r.head)->kind == OrderKind::ArrestEscort);
    EXPECT(cur(man) && cur(man)->kind == OrderKind::Stand &&
           (cur(man)->flags & goc::core::kOrderSquadCopy) != 0);
    for (int t = 0; t < 40; ++t) sq_tick(*w);   // the look pass's copy sweep keeps it
    EXPECT(cur(r.head) && cur(r.head)->kind == OrderKind::ArrestEscort);
    // Lane squads r12 re-pin (was: the copy is still the parked Stand after 40 ticks): the squad's
    // phase 1 routes each man after the head (0x746950 0x40131B + vt+0xC8, squads_r12_escort_men_
    // walk_after_the_head_746950), so he holds the squad's copy still, parked or on his walk.
    EXPECT(cur(man) && (cur(man)->kind == OrderKind::Stand || cur(man)->kind == OrderKind::GoTo) &&
           (cur(man)->flags & goc::core::kOrderSquadCopy) != 0);
    // ... and once his walk is over he is parked again, a Stop with no count: idle for vt+0xD0
    // (0x744FE0).
    for (int t = 0; t < 800 && !(cur(man) && cur(man)->kind == OrderKind::Stand); ++t) sq_tick(*w);
    EXPECT(cur(man) && cur(man)->kind == OrderKind::Stand &&
           (cur(man)->flags & goc::core::kOrderSquadCopy) != 0);
    EXPECT(cur(man)->money <= 0);
}

// Lane squads r10: 0x746950 case 3 (@0x746EC3-@0x746F4B), at the station: the squad's vt+0xD0
// (every +0x98 man idle) must hold before the captive is handed in; else Stop(1, 0) and the squad
// asks again. A man still walking keeps the squad at the station with its prisoner; once he
// stands the prisoner is banked.
GOC_TEST(squads_r10_escort_banks_at_the_station_only_when_the_men_are_idle_746950) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto men = sq_constables(*w, 2);
    auto hoods = sq_hoods(*w, 1);
    if (men.size() < 2 || hoods.empty()) { std::printf("  (skipped: no rig)\n"); return; }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    const std::size_t h = men[0], m = men[1], g = hoods[0];
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    // Stage near the officer's spawn as before. The return trip uses
    // force+0xEE8, independent of the spawn (0x746950,364-369).
    int station_col = -1, station_row = -1;
    EXPECT(w->debug_police_dept_pos6(station_col, station_row));
    EXPECT(station_col == 96 && station_row == 52);  // Scene1
    const int ac = all[h].fine_col, ar = all[h].fine_row;
    int sc = -1, sr = -1;
    const auto* grid = w->grid();
    for (int d = 2; d <= 4 && sc < 0; ++d)
        for (int dy = -d; dy <= d && sc < 0; ++dy)
            for (int dx = -d; dx <= d && sc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != d) continue;
                const auto* cl = grid ? grid->at(static_cast<std::uint32_t>(ac + dx),
                                                 static_cast<std::uint32_t>(ar + dy))
                                      : nullptr;
                if (cl && cl->type == 0 && w->movement().walkable(ac + dx, ar + dy)) {
                    sc = ac + dx;
                    sr = ar + dy;
                }
            }
    if (sc < 0) { std::printf("  (skipped: no street by the station)\n"); return; }
    for (std::size_t x : men) w->orders().clear(x);
    w->orders().clear(g);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, h, SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, h, m));
    sq_place(all[h], sc, sr);
    sq_place(all[g], sc, sr);
    sq_place(all[m], sc, sr);
    w->movement().ensure_agent(h);
    all[g].arrested = all[g].custody = all[g].held_standing = false;
    // The man walks off (a GoTo ten cells away: not idle for a long while).
    Order go = sq_order(OrderKind::GoTo, goc::core::kOrderAutoIssued, 0);
    go.dest_col = static_cast<std::uint16_t>(sc + 12);
    go.dest_row = static_cast<std::uint16_t>(sr);
    w->orders().assign(m, go);
    Order esc = sq_order(OrderKind::ArrestEscort,
                         goc::core::kOrderAutoIssued | goc::core::kOrderPoliceSquad, 0,
                         static_cast<std::uint32_t>(g) + 1);
    esc.target_id = all[g].id;
    w->orders().assign(h, esc);
    EXPECT(cur(m) && cur(m)->kind != OrderKind::Stand);   // not idle for vt+0xD0
    // The man stays on his walk while the squad takes the prisoner to the station (it takes a
    // while: the captive is led at the officer's pace); the prisoner is not banked at the door.
    int t = 0;
    bool flip = false;
    // Lane squads r15 re-pin (was 500 ticks): the squad first waits for its escort car (0x746950 case 1,
    // squads_r15_escort_squad_waits_for_its_car_746950_5737D0); the walk to the station is after it.
    int t_at = -1, at_col = -1, at_row = -1;
    bool walked = false;
    for (; t < 12000; ++t) {
        const Order* mo = cur(m);
        if (!mo || mo->kind == OrderKind::Stand) {
            go.dest_col = static_cast<std::uint16_t>(sc + (flip ? 0 : 12));   // there and back
            flip = !flip;
            w->orders().assign(m, go);
        }
        sq_tick(*w);
        if (all[g].custody) break;
        int sc12 = 0;
        std::uint32_t st12 = 0;
        if (t > 0 && !w->orders().stop12_of(h, sc12, st12)) {   // the car came: the station walk
            if (w->movement().goto_active(h)) walked = true;
            else if (walked && t_at < 0) {   // and it is over
                t_at = t;
                at_col = all[h].fine_col;
                at_row = all[h].fine_row;
            }
        }
        if (t_at >= 0 && t - t_at >= 100) break;   // at the station, the man still walks
    }
    std::printf("  after %d ticks: head (%d,%d), station (%d,%d), spawn (%d,%d), banked %d\n",
                t, all[h].fine_col, all[h].fine_row, station_col, station_row, ac, ar,
                all[g].custody ? 1 : 0);
    EXPECT(t_at >= 0 && t - t_at >= 100);
    // 0x746950 case 3 compares both station coordinates
    // before the squad idle test. The station itself is a built cell.
    // Read when his walk ends: while he waits for his man he may stroll a few steps (the recode's
    // idle walk; retail's Stop(1, 0) keeps him standing).
    EXPECT_EQ(at_col, station_col);
    EXPECT_EQ(at_row, station_row);
    EXPECT(!all[g].custody);   // at the station, the man still walks: the squad waits
    EXPECT(all[g].arrested);
    w->orders().clear(m);
    w->movement().cancel_goto(m);
    for (t = 0; t < 120 && !all[g].custody; ++t) sq_tick(*w);
    std::printf("  banked after %d ticks\n", t);
    EXPECT(all[g].custody);
}

// Lane squads r10: the investigation squad's kind-33 tick 0x747080. With no case (+0xC0) the done
// bit is set; with one, phase 0 on an idle squad rolls rand(0x2D2) % 3: 0 the done bit, 1 the
// case's point through 0x408C33's gate, 2 one of the case's witnesses at rand(0x2D3) % n, his
// home (+0x3E / +0x3F); phase 1 -> 2 and the walk back to the station; the done bit stays set
// (nothing clears it) and the order is never completed, the squad waits at the station. Before,
// every squad's order was a GoTo the crime then a Stand there.
GOC_TEST(squads_r10_investigation_squad_rolls_its_outing_747080) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    constexpr std::size_t kHeads = 24;
    auto men = sq_constables(*w, kHeads);
    if (men.size() < kHeads) { std::printf("  (skipped: no rig)\n"); return; }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    const auto* grid = w->grid();
    // A witness whose home is a street cell near the heads' station.
    const int ac = all[men[0]].fine_col, ar = all[men[0]].fine_row;
    int hc = -1, hr = -1;
    for (int d = 2; d <= 5 && hc < 0; ++d)
        for (int dy = -d; dy <= d && hc < 0; ++dy)
            for (int dx = -d; dx <= d && hc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != d) continue;
                const auto* cl = grid ? grid->at(static_cast<std::uint32_t>(ac + dx),
                                                 static_cast<std::uint32_t>(ar + dy))
                                      : nullptr;
                if (cl && cl->type == 0 && w->movement().walkable(ac + dx, ar + dy)) {
                    hc = ac + dx;
                    hr = ar + dy;
                }
            }
    auto hoods = sq_hoods(*w, 1);
    if (hc < 0 || hoods.empty()) { std::printf("  (skipped: no street by the station)\n"); return; }
    all[hoods[0]].home_col = static_cast<std::uint8_t>(hc);
    all[hoods[0]].home_row = static_cast<std::uint8_t>(hr);
    goc::core::CrimeEvent ce;
    ce.serial = 0xB0B0;
    ce.order_type = 0x1A;
    ce.owner = 0;
    ce.state = goc::core::CrimeState::Investigating;
    ce.col = static_cast<std::uint16_t>(hc);   // a street cell: 0x408C33's gate (type 1..10) fails
    ce.row = static_cast<std::uint16_t>(hr);
    ce.witnesses.push_back(static_cast<std::uint32_t>(hoods[0]) + 1);
    w->justice().crimes_mutable().push_back(ce);
    PoliceSquads& sq = w->police_squads();
    for (std::size_t k = 0; k < kHeads; ++k) {
        w->orders().clear(men[k]);
        EXPECT(goc::core::promote_to_squad_head(ents, sq, men[k], SquadList::Investigation));
        // The first head has no case: the done bit at once.
        if (k != 0) sq.find(static_cast<std::uint32_t>(men[k]) + 1)->crime_serial = 0xB0B0;
        w->orders().assign(men[k], sq_order(OrderKind::Investigate, goc::core::kOrderAutoIssued, 0));
    }
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    int went = 0;
    std::vector<int> visited(kHeads, 0);
    int first_done = -1;
    for (int t = 0; t < 900; ++t) {
        sq_tick(*w);
        if (first_done < 0 && cur(men[0]) && (cur(men[0])->flags & goc::core::kOrderDone))
            first_done = t;
        for (std::size_t k = 1; k < kHeads; ++k) {
            const Entity& e = all[men[k]];
            if (std::abs(static_cast<int>(e.fine_col) - hc) <= 1 &&
                std::abs(static_cast<int>(e.fine_row) - hr) <= 1)
                visited[k] = 1;
        }
    }
    for (std::size_t k = 1; k < kHeads; ++k) went += visited[k];
    int done = 0, kept = 0;
    for (std::size_t k = 0; k < kHeads; ++k) {
        const Order* o = cur(men[k]);
        if (o && o->kind == OrderKind::Investigate) ++kept;
        if (o && (o->flags & goc::core::kOrderDone)) ++done;
    }
    std::printf("  no-case done at tick %d; %d of %zu went to the witness; done %d, order kept %d\n",
                first_done, went, kHeads - 1, done, kept);
    EXPECT(first_done >= 0 && first_done <= 6);
    EXPECT(went >= 1 && went < static_cast<int>(kHeads) - 1);   // a roll of 0 / 1 stays home
    EXPECT_EQ(done, static_cast<int>(kHeads));
    EXPECT_EQ(kept, static_cast<int>(kHeads));
}

// ---- Round 11 ----------------------------------------------------------------------------------

namespace {

// A head and two men of the precinct beat, set down around a free fleet car: the head and man A a
// few cells off, man B far (a long walk), every order cleared. The head's ride is started and each
// man gets his own car goal (0x744B60: the squad's goal 10 and one per man).
struct RideRig {
    std::size_t head = 0, a = 0, b = 0, car = 0;
    bool ok = false;
};

RideRig sq_ride_rig(World& w, int far_cells) {
    RideRig r;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    for (std::size_t i = 0; i < all.size() && r.car == 0; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Vehicle && (e.id >> 24) == 0xFCu && e.alive &&
            e.driver_index1 == 0)
            r.car = i;
    }
    auto men = sq_constables(w, 3);
    if (r.car == 0 || men.size() < 3) return r;
    const Entity& c = all[r.car];
    const auto spot = [&](int ring, int skip, int& oc, int& orow) {
        for (int dy = -ring; dy <= ring; ++dy)
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != ring) continue;
                if (!w.movement().walkable(c.fine_col + dx, c.fine_row + dy) ||
                    !w.movement().reachable(c.fine_col + dx, c.fine_row + dy, c.fine_col, c.fine_row))
                    continue;
                if (skip-- > 0) continue;
                oc = c.fine_col + dx;
                orow = c.fine_row + dy;
                return true;
            }
        return false;
    };
    int hc = 0, hr = 0, ac = 0, ar = 0, bc = 0, br = 0;
    if (!spot(3, 0, hc, hr) || !spot(3, 4, ac, ar) || !spot(far_cells, 0, bc, br)) return r;
    r.head = men[0];
    r.a = men[1];
    r.b = men[2];
    sq_place(all[r.head], hc, hr);
    sq_place(all[r.a], ac, ar);
    sq_place(all[r.b], bc, br);
    for (std::size_t m : men) {
        w.orders().clear(m);
        w.movement().ensure_agent(m);
        w.movement().set_controlled(m, true);
    }
    if (!w.driving().start_squad_ride(ents, r.head, r.car, 179, 50, w.movement())) return r;
    if (!w.driving().start_squad_man_ride(ents, r.a, r.head, w.movement())) return r;
    if (!w.driving().start_squad_man_ride(ents, r.b, r.head, w.movement())) return r;
    r.ok = true;
    return r;
}

}  // namespace

// 0x516450 and. The officer's response to being shot
// at switches on the top car goal, even at the two door waits.
GOC_TEST(ext61_constable_code4_uses_goal10_state_5DDD60) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    const RideRig r = sq_ride_rig(*w, 12);
    const auto hoods = sq_hoods(*w, 1);
    EXPECT(r.ok && !hoods.empty());
    if (!r.ok || hoods.empty()) return;
    auto& all = w->entities_mutable().all_mutable();
    const auto man = r.head;
    EXPECT_EQ(int(all[man].raw_tag), 17);
    for (int phase : {1, 2, 3}) {
        for (int n = 0; n < 8000 && w->driving().car_goal_sub_state(man) < phase; ++n)
            w->debug_run_ticks(1);
        EXPECT_EQ(w->driving().car_goal_sub_state(man), phase);
        if (w->driving().car_goal_sub_state(man) != phase) return;
        if (phase == 3) EXPECT(all[man].aboard);
        // 0x516A70: only state 2 increments +44.
        const auto tick = all[man].look_tick;
        w->debug_run_ticks(2);
        EXPECT_EQ(w->driving().car_goal_sub_state(man), phase);
        EXPECT_EQ(all[man].look_tick != tick, phase == 2);
        sq_place(all[hoods[0]], all[man].fine_col, all[man].fine_row);
        const auto before = w->police_look_stats().heard_acted;
        w->person_message(man, hoods[0], 4);
        EXPECT_EQ(w->police_look_stats().heard_acted, before + (phase == 3 ? 1u : 0u));
    }
}

// Lane squads r11: goal 10 per man. 0x744B60 gives each man a car goal of his own (his door, his
// walk) and the squad's 0x743CE0 sub-state 1 waits until every man's top goal is 10
// and not in sub-state 1 before it shuts the doors (0x6152B0), leaves the cell chain, and starts
// the car (0x617010). The men then ride hidden (sub-state 2) and each is set down by his own goal
// (sub-state 3: door wait, setPos at his door point 0x615140). Before, the men were seated aboard
// at the head's first step, whatever their distance, and put at the head's Pos by the World.
GOC_TEST(squads_r11_head_waits_for_every_man_743CE0_516A70) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    const RideRig r = sq_ride_rig(*w, 12);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto& all = w->entities().all();
    EXPECT(w->driving().riding(r.a) && w->driving().riding(r.b));
    EXPECT(!all[r.a].aboard && !all[r.b].aboard);   // not seated at once any more
    int t_head_board = -1, t_a = -1, t_b = -1, t_drive = -1;
    int left_behind = 0;
    for (int t = 0; t < 4000 && t_drive < 0; ++t) {
        w->debug_run_ticks(1);
        const int hs = w->driving().car_goal_sub_state(r.head);
        if (hs == 1 && t_head_board < 0) t_head_board = t;
        if (all[r.a].aboard && t_a < 0) t_a = t;
        if (all[r.b].aboard && t_b < 0) t_b = t;
        if (hs == 2) {
            t_drive = t;
            if (!all[r.a].aboard || !all[r.b].aboard) ++left_behind;
        }
    }
    std::printf("  head at his door tick %d, A aboard %d, B aboard %d, car goes %d\n",
                t_head_board, t_a, t_b, t_drive);
    EXPECT(t_head_board >= 0 && t_a >= 0 && t_b >= 0 && t_drive >= 0);
    EXPECT_EQ(left_behind, 0);
    EXPECT(t_head_board < t_b);   // the head stood at his door and waited for the far man
    EXPECT(t_drive >= t_b);       // the car left only once every man was in
    EXPECT_EQ(w->driving().car_goal_sub_state(r.a), 2);   // his own goal 10, sub-state 2
    EXPECT_EQ(w->driving().car_goal_sub_state(r.b), 2);
    // The ride ends: each man's own goal is off and he stands on the street, nobody left aboard.
    int t = 0;
    for (; t < 8000 && (w->driving().riding(r.head) || w->driving().riding(r.a) ||
                        w->driving().riding(r.b));
         ++t)
        w->debug_run_ticks(1);
    std::printf("  ride over %d ticks later\n", t);
    EXPECT(t < 8000);
    for (const std::size_t m : {r.head, r.a, r.b}) {
        EXPECT(!all[m].aboard && all[m].on_map() && all[m].vehicle_index1 == 0);
    }
    EXPECT_EQ(all[r.car].driver_index1, 0u);
}

// The man's goal rides in the save (the v264 tail: each journey's head), so a squad loaded with a
// man still on his way keeps the head waiting for him.
GOC_TEST(squads_r11_man_goal_survives_a_save_and_the_head_still_waits) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    const RideRig r = sq_ride_rig(*w, 12);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto& all = w->entities().all();
    // Until the head stands at his door with the far man still walking.
    int t = 0;
    for (; t < 3000 && !(w->driving().car_goal_sub_state(r.head) == 1 && !all[r.b].aboard); ++t)
        w->debug_run_ticks(1);
    if (!(w->driving().car_goal_sub_state(r.head) == 1 && !all[r.b].aboard)) {
        std::printf("  (skipped: head never waited)\n");
        return;
    }
    const std::string tmp = goctest::temp_fixture("goc_squads_r11_goal");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = sq_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->set_combat_tables(nullptr);
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    const auto& all2 = w2->entities().all();
    EXPECT(w2->driving().riding(r.b));
    EXPECT_EQ(w2->driving().car_goal_sub_state(r.head), 1);
    int t_drive = -1;
    int left_behind = 0;
    for (int k = 0; k < 4000 && t_drive < 0; ++k) {
        w2->debug_run_ticks(1);
        if (w2->driving().car_goal_sub_state(r.head) == 2) {
            t_drive = k;
            if (!all2[r.b].aboard || !all2[r.a].aboard) ++left_behind;
        }
    }
    std::printf("  after the load the car goes %d ticks on\n", t_drive);
    EXPECT(t_drive >= 0);
    EXPECT_EQ(left_behind, 0);
}

// ---- Round 12 ----------------------------------------------------------------------------------

namespace {

constexpr int kSqInvCars = 40;   // World::kPoliceInvestigationCars (0x576B30 L37)
bool sq_inv_car(const Entity& e) { return e.kind == EntityKind::Vehicle && (e.id >> 24) == 0xFAu; }

// A street cell at least `min_d` cells from (c0, r0) (Chebyshev), walkable and reachable from it.
bool sq_far_street(World& w, int c0, int r0, int min_d, int& oc, int& orow) {
    const auto* grid = w.grid();
    if (!grid) return false;
    for (int d = min_d; d <= min_d + 40; ++d)
        for (int dy = -d; dy <= d; ++dy)
            for (int dx = -d; dx <= d; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != d) continue;
                const int c = c0 + dx, r = r0 + dy;
                if (c < 0 || r < 0 || c > 250 || r > 250) continue;
                const auto* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
                if (!cl || cl->type != 0 || !w.movement().walkable(c, r) ||
                    !w.movement().reachable(c0, r0, c, r))
                    continue;
                oc = c;
                orow = r;
                return true;
            }
    return false;
}

}  // namespace

// Lane squads r12: 0x576B30, the investigation former. Each squad it drafts gets
// `new 0x168` (0x403B9D), vt+0x3C onto the department's Pos6 (+3816) and +0x54 |= 4 (mounted),
// stored on the squad's +0xB8; L37 caps the list at 40 squads (room = 40 - count), so 40 cars.
GOC_TEST(squads_r12_each_investigation_squad_gets_its_car_576B30_L111) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto hoods = sq_hoods(*w, 1);
    if (hoods.empty()) { std::printf("  (skipped: no suspect)\n"); return; }
    for (int k = 0; k < 6; ++k) {
        goc::core::CrimeEvent c;
        c.serial = w->justice().next_serial();
        w->justice().set_next_serial(c.serial + 1);
        c.order_type = 0x12;
        c.state = goc::core::CrimeState::Pending;
        c.gang = 1;
        c.suspicion = 100;
        c.col = static_cast<std::uint16_t>(w->gangs()[1].hq_col + k);
        c.row = static_cast<std::uint16_t>(w->gangs()[1].hq_row);
        c.suspects.push_back(static_cast<std::uint32_t>(hoods[0]) + 1);
        w->justice().crimes_mutable().push_back(c);
    }
    const auto& all = w->entities().all();
    int cars = 0, dead = 0;
    for (const Entity& e : all)
        if (sq_inv_car(e)) (e.alive ? ++cars : ++dead);
    EXPECT_EQ(cars, 0);
    EXPECT_EQ(dead, kSqInvCars);   // made on demand: 0x576B30 L37's cap
    w->debug_run_police_upkeep();
    const auto& inv = w->police_squads().squads(SquadList::Investigation);
    std::vector<std::uint32_t> seen;
    int with_car = 0;
    for (const PoliceSquad& sq : inv) {
        if (sq.crime_serial == 0) continue;
        EXPECT(sq.car_index1 != 0 && sq.car_index1 <= all.size());
        if (sq.car_index1 == 0 || sq.car_index1 > all.size()) continue;
        const Entity& car = all[sq.car_index1 - 1];
        EXPECT(sq_inv_car(car) && car.alive && car.driver_index1 == 0);
        EXPECT(std::find(seen.begin(), seen.end(), sq.car_index1) == seen.end());   // one each
        seen.push_back(sq.car_index1);
        // On the HQ ring (vt+0x3C onto the station): the cars stand within a few cells of each other.
        if (!seen.empty()) {
            const Entity& first = all[seen.front() - 1];
            EXPECT(std::max(std::abs(static_cast<int>(car.fine_col) - first.fine_col),
                            std::abs(static_cast<int>(car.fine_row) - first.fine_row)) <= 14);
        }
        ++with_car;
    }
    std::printf("  %zu investigation squads, %d with a car\n", inv.size(), with_car);
    EXPECT(with_car >= 1);
    int alive_cars = 0;
    for (const Entity& e : all)
        if (sq_inv_car(e) && e.alive) ++alive_cars;
    EXPECT_EQ(alive_cars, with_car);   // the rest of the cohort stands unmade
}

// Lane squads r12: the squad's move 0x744A70 (0x40131B, 0x747080's outings): with its car the
// squad takes a car goal when 0x4BFE00's gate wants one (the car more than 1800 fine units from
// the point on an axis); else it walks. Heads with a car ride to a far witness's home; heads
// without one walk the same outing.
GOC_TEST(squads_r12_investigation_squad_rides_a_far_outing_744A70_747080) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    constexpr std::size_t kHeads = 24, kWithCar = 18;
    auto men = sq_constables(*w, kHeads);
    auto hoods = sq_hoods(*w, 1);
    if (men.size() < kHeads || hoods.empty()) { std::printf("  (skipped: no rig)\n"); return; }
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    int fc = -1, fr = -1;
    int sc = all[men[0]].fine_col, sr = all[men[0]].fine_row;
    for (int d = 0; d <= 4 && !w->movement().walkable(sc, sr); ++d)
        for (int dy = -d; dy <= d; ++dy)
            for (int dx = -d; dx <= d; ++dx)
                if (std::max(std::abs(dx), std::abs(dy)) == d &&
                    w->movement().walkable(all[men[0]].fine_col + dx, all[men[0]].fine_row + dy)) {
                    sc = all[men[0]].fine_col + dx;
                    sr = all[men[0]].fine_row + dy;
                }
    // Lane gaptraffic r25: the cars are set down on the spiral from the department's Pos6 (0x576B30:
    // vt+0x3C onto +3816), not beside the men, and the gate 0x4BFE00 / 0x744A70 wants a car goal only for a point
    // more than 1800 fine units (18.75 cells) from the CAR on an axis: so the witness's street is 26+ cells from
    // the men and 30+ from Pos6 (the cars stand within ~12 cells of it), and the heads first walk to their cars.
    int pc6 = 0, pr6 = 0;
    const bool have6 = w->debug_police_dept_pos6(pc6, pr6);
    bool far_ok = false;
    for (int md = 26; md <= 66 && !far_ok && sq_far_street(*w, sc, sr, md, fc, fr);
         md = std::max(std::abs(fc - sc), std::abs(fr - sr)) + 1)
        far_ok = !have6 || std::max(std::abs(fc - pc6), std::abs(fr - pr6)) >= 30;
    if (!far_ok) {
        std::printf("  (skipped: no far street)\n");
        return;
    }
    all[hoods[0]].home_col = static_cast<std::uint8_t>(fc);
    all[hoods[0]].home_row = static_cast<std::uint8_t>(fr);
    goc::core::CrimeEvent ce;
    ce.serial = 0xB0B1;
    ce.order_type = 0x1A;
    ce.owner = 0;
    ce.state = goc::core::CrimeState::Investigating;
    ce.col = static_cast<std::uint16_t>(fc);
    ce.row = static_cast<std::uint16_t>(fr);
    ce.witnesses.push_back(static_cast<std::uint32_t>(hoods[0]) + 1);
    w->justice().crimes_mutable().push_back(ce);
    PoliceSquads& sq = w->police_squads();
    for (std::size_t k = 0; k < kHeads; ++k) {
        w->orders().clear(men[k]);
        EXPECT(goc::core::promote_to_squad_head(ents, sq, men[k], SquadList::Investigation));
        sq.find(static_cast<std::uint32_t>(men[k]) + 1)->crime_serial = 0xB0B1;
        if (k < kWithCar) w->debug_issue_investigation_car(static_cast<std::uint32_t>(men[k]) + 1);
        w->orders().assign(men[k], sq_order(OrderKind::Investigate, goc::core::kOrderAutoIssued, 0));
    }
    std::vector<int> rode(kHeads, 0), arrived(kHeads, 0), car_far(kHeads, 0);
    for (int t = 0; t < 7000; ++t) {
        sq_tick(*w);
        for (std::size_t k = 0; k < kHeads; ++k) {
            if (w->driving().riding(men[k])) rode[k] = 1;
            const Entity& e = all[men[k]];
            if (std::abs(static_cast<int>(e.fine_col) - fc) <= 2 &&
                std::abs(static_cast<int>(e.fine_row) - fr) <= 2)
                arrived[k] = 1;
            const auto* s = sq.find(static_cast<std::uint32_t>(men[k]) + 1);
            if (s && s->car_index1 != 0) {
                const Entity& c = all[s->car_index1 - 1];
                if (std::abs(static_cast<int>(c.fine_col) - fc) <= 6 &&
                    std::abs(static_cast<int>(c.fine_row) - fr) <= 6)
                    car_far[k] = 1;
            }
        }
    }
    int rode_car = 0, rode_walk = 0, got_there_by_car = 0, got_there_walking = 0;
    for (std::size_t k = 0; k < kHeads; ++k) {
        if (k < kWithCar) {
            rode_car += rode[k];
            got_there_by_car += rode[k] && arrived[k] && car_far[k];
        } else {
            rode_walk += rode[k];
            got_there_walking += arrived[k];
        }
    }
    std::printf("  with a car: %d rode, %d of them reached the witness's street by car; without: "
                "%d rode, %d walked there\n",
                rode_car, got_there_by_car, rode_walk, got_there_walking);
    EXPECT(rode_car >= 1);                  // the gate wants a car for a point 26+ cells off
    EXPECT_EQ(got_there_by_car, rode_car);  // drove there, then walked the rest
    EXPECT_EQ(rode_walk, 0);                // no car, no car goal: the squad walks
}

// The investigation squad's car rides in the save: the squad's +0xB8 (already in the squad
// registry), the car's place and the cohort's size (v267).
GOC_TEST(squads_r12_investigation_car_survives_a_save) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    auto men = sq_constables(*w, 1);
    if (men.empty()) { std::printf("  (skipped: no rig)\n"); return; }
    auto& ents = const_cast<EntityStore&>(w->entities());
    EXPECT(goc::core::promote_to_squad_head(ents, w->police_squads(), men[0], SquadList::Investigation));
    w->debug_issue_investigation_car(static_cast<std::uint32_t>(men[0]) + 1);
    const PoliceSquad* s0 = w->police_squads().find(static_cast<std::uint32_t>(men[0]) + 1);
    EXPECT(s0 && s0->car_index1 != 0);
    if (!s0 || s0->car_index1 == 0) return;
    const std::uint32_t car1 = s0->car_index1;
    const Entity before = w->entities().all()[car1 - 1];
    const std::string tmp = goctest::temp_fixture("goc_squads_r12_car");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = sq_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->set_combat_tables(nullptr);
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    const PoliceSquad* s2 = w2->police_squads().find(static_cast<std::uint32_t>(men[0]) + 1);
    EXPECT(s2 && s2->car_index1 == car1);
    const Entity& after = w2->entities().all()[car1 - 1];
    EXPECT(sq_inv_car(after) && after.alive);
    EXPECT(after.fine_col == before.fine_col && after.fine_row == before.fine_row);
    int dead = 0;
    for (const Entity& e : w2->entities().all())
        if (sq_inv_car(e) && !e.alive) ++dead;
    EXPECT_EQ(dead, kSqInvCars - 1);
}

// Lane squads r12: 0x746950 phase 0 (@0x746A..-@0x746C..: 0x401B5E per man) and phases 1 / 2 (0x40131B,
// then vt+0xC8 copies the head's goals): each man walks to the cell the head walks to, after
// him, and parks when his goals are out (0x516A70). The head's bank waits for him.
GOC_TEST(squads_r12_escort_men_walk_after_the_head_746950) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto* sqd = w->police_squads().find(static_cast<std::uint32_t>(r.head) + 1);
    EXPECT(sqd && sqd->members.size() == 1);
    if (!sqd || sqd->members.empty()) return;
    const std::size_t man = sqd->members[0] - 1;
    const auto& all = w->entities().all();
    const auto cur = [&](std::size_t i) -> const Order* {
        const auto* q = w->orders().queue(i);
        return q ? q->current() : nullptr;
    };
    // 0x744A70: exercise the station WALK branch of
    // 0x746950. The ordinary HQ is too far and takes goal 10,
    // separately pinned in the r15 case below. sq_command_rig
    // chose four consecutive street cells.
    auto& force = const_cast<goc::data::ScenarioExtras&>(w->scenario_extras()).force;
    force.police_hq_col = all[r.head].fine_col + 3;
    force.police_hq_row = all[r.head].fine_row;
    sq_place(w->entities_mutable().all_mutable()[man], all[r.head].fine_col + 1, all[r.head].fine_row);
    EXPECT(w->debug_police_challenge(r.head, r.cmd));
    const int c0 = all[man].fine_col, r0 = all[man].fine_row;
    int t_walk = -1, t_park = -1, t_head = -1;
    int dest_c = -1, dest_r = -1;
    const std::uint32_t both = goc::core::kOrderSquadCopy | goc::core::kOrderPoliceSquad;
    // Lane squads r15 re-pin (was 900 ticks): 0x746950 case 1 with the squad's car (the escort car, @0x746DBB) stands the head until the car arrives (squads_r15_escort_squad_waits_for_its_car_746950_5737D0), then phase 1 walks him and the men.
    for (int t = 0; t < 12000 && t_park < 0; ++t) {
        sq_tick(*w);
        if (t_head < 0 && w->movement().goto_active(r.head)) t_head = t;
        const Order* mo = cur(man);
        if (t_walk < 0 && mo && mo->kind == OrderKind::GoTo && (mo->flags & both) == both) {
            t_walk = t;
            dest_c = mo->dest_col;
            dest_r = mo->dest_row;
            EXPECT(!w->driving().riding(r.head));
            EXPECT_EQ(dest_c, static_cast<int>(force.police_hq_col));
            EXPECT_EQ(dest_r, static_cast<int>(force.police_hq_row));
        }
        if (t_walk >= 0 && mo && mo->kind == OrderKind::Stand &&
            (mo->flags & goc::core::kOrderSquadCopy) != 0)
            t_park = t;
    }
    std::printf("  head walks from tick %d, man's walking copy at %d (to %d,%d from %d,%d), parked "
                "again at %d\n", t_head, t_walk, dest_c, dest_r, c0, r0, t_park);
    EXPECT(t_walk >= 0);                  // routed (before: parked on the spot)
    EXPECT(t_head >= 0 && t_head <= t_walk);   // after the head: his walk starts with or behind it
    EXPECT(t_park > t_walk);              // parked when the walk is over
    EXPECT(std::abs(static_cast<int>(all[man].fine_col) - dest_c) <= 3 &&
           std::abs(static_cast<int>(all[man].fine_row) - dest_r) <= 3);   // and stands there
    EXPECT(cur(r.head) && cur(r.head)->kind == OrderKind::ArrestEscort);
}

// Lane squads r12 (sim6_no_police_officer_stuck_over_two_weeks): a class-18 head's own squad Kill
// (goal 26, 0x747B30 / 0x743CE0 goal 6, run by the look pass) holds no shoot pin. A shoot goal
// (0x516770 kind 3) the head had on top of it pins him in the aim pose (action 8); when the Kill
// replaces it the pin must go, or his pursuit walk is directed and never stepped (retail's walk
// goal is stepped by his 0x5D2740 every update, and the shoot goal's pop 0x5D2740 case 3 gives
// the walk back). Before: one head stood pinned 8800 ticks.
GOC_TEST(squads_r12_squad_kill_releases_the_shoot_pin_747B30_5D2740) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    w->debug_police_shoot(r.head, r.cmd);
    bool pinned = false;
    for (int t = 0; t < 40 && !pinned; ++t) {
        sq_tick(*w);
        pinned = w->movement().pinned(r.head);
    }
    if (!pinned) { std::printf("  (skipped: the shoot goal never pinned him)\n"); return; }
    // The squad's own Kill replaces the shoot goal (0x74A4C0 / 0x747B30).
    Order kill = sq_order(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0,
                          static_cast<std::uint32_t>(r.cmd) + 1);
    kill.target_id = all[r.cmd].id;
    w->orders().clear(r.head);
    w->orders().assign(r.head, kill);
    for (int t = 0; t < 4; ++t) sq_tick(*w);
    EXPECT(!w->movement().pinned(r.head));
}

// ---- Round 13: goal 12 in the squad follows; the class-16 kidnap stand-in; the on-the-spot bank ----
namespace {

// A gang hood `head` with a squad of two (form_squad: cloned orders, squad_leader1 set) standing on
// a walkable cell, and a victim hood of another gang 3..8 cells from him. `kind` is the order.
struct R13Rig {
    bool ok = false;
    std::size_t head = SIZE_MAX, vic = SIZE_MAX;
    std::vector<std::uint32_t> party;   // index + 1
};

R13Rig r13_rig(World& w, OrderKind kind, bool civilian_victim) {
    R13Rig r;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (std::size_t i = 0; i < all.size() && r.head == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang < 4 && all[i].squad.empty() &&
            all[i].squad_leader1 == 0)
            r.head = i;
    if (r.head == SIZE_MAX) { std::printf("  rig fail head"); return r; }
    const int hg = all[r.head].gang;
    for (std::size_t i = 0; i < all.size() && r.party.size() < 2; ++i) {
        const Entity& p = all[i];
        if (i == r.head || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (p.gang != hg || p.raw_tag != 29 || !p.squad.empty() || p.squad_leader1 != 0) continue;
        if (w.designated_boss_index1(static_cast<std::size_t>(hg)) == i + 1) continue;
        r.party.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    if (r.party.size() != 2) { std::printf("  rig fail party"); return r; }
    // The victim: a hood of another gang (made an accountant: 0x462DB0, no bout, no contest) or a
    // walking civilian, moved onto a walkable cell 3..8 cells from the head.
    if (civilian_victim) {
        for (std::size_t k = 0; k < w.civilians().civilian_count() && r.vic == SIZE_MAX; ++k) {
            const auto p = w.civilians().probe(k);
            if (!p.walking || p.entity >= all.size() || !all[p.entity].alive) continue;
            if (all[p.entity].marker1 != 0 || !all[p.entity].on_map()) continue;
            r.vic = p.entity;
        }
    } else {
        for (std::size_t i = 0; i < all.size() && r.vic == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
                all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != hg &&
                !all[i].arrested && !all[i].custody && i != r.head)
                r.vic = i;    }
    if (r.vic == SIZE_MAX) { std::printf("  rig fail victim"); return r; }
    if (!civilian_victim) {
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].head_index1 == r.vic + 1 || all[i].head_index1 == r.head + 1)
                all[i].head_index1 = 0;
        w.orders().clear(r.vic);
        all[r.vic].raw_tag = 26;
        all[r.vic].type_index = 26;
        all[r.vic].weapon = 0;
        all[r.vic].identity_known_mask = 0;
        all[r.vic].squad.clear();
    }
    bool placed = false;
    for (int rad = 3; rad <= 8 && !placed; ++rad)
        for (int dy = -rad; dy <= rad && !placed; ++dy)
            for (int dx = -rad; dx <= rad && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int c = all[r.vic].fine_col + dx, rr = all[r.vic].fine_row + dy;
                if (!w.movement().walkable(c, rr)) continue;
                all[r.head].fine_col = static_cast<std::uint16_t>(c);
                all[r.head].fine_row = static_cast<std::uint16_t>(rr);                placed = true;
            }
    if (!placed) { std::printf("  rig fail placed"); return r; }
    all[r.head].identity_known_mask = 0;
    all[r.head].weapon = 0;
    all[r.head].head_index1 = 0;
    for (const std::uint32_t m1 : r.party) {
        w.orders().clear(m1 - 1);
        all[m1 - 1].fine_col = all[r.head].fine_col;
        all[m1 - 1].fine_row = all[r.head].fine_row;
        all[m1 - 1].weapon = 0;
        all[m1 - 1].head_index1 = 0;
    }
    w.reanchor_systems();
    Order o;
    o.kind = kind;
    o.crew = 3;
    o.money = 10;
    o.target_index1 = static_cast<std::uint32_t>(r.vic) + 1;
    o.target_id = all[r.vic].id;
    w.orders().clear(r.head);
    w.orders().assign(r.head, o);
    w.orders().form_squad(r.head, r.party, w.entities_mutable());
    r.ok = true;
    return r;
}

}  // namespace

// 0x4D45B0 (@0x4D4D49): after the captor's own Stop(0, 80, victim) (L510) every +0x114
// man gets his own spot off the grab record's ring, the run bit, Stop(0, 80, victim) on his goals
// (L618, 0x402DB0) and the walk to the spot over it (0x401B5E), then vt+0x80. So each man of the
// squad holds a goal-12 Stop of his own, count 80, aimed at the order's victim, and spends it
// (face + idle draws at each loop start, 0x5D2740 case 0xC) once his walk is over.
GOC_TEST(squads_r13_kidnap_men_stand_their_own_stop_80_4D45B0_L618) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    for (int i = 0; i < 300; ++i) sq_tick(*w);
    R13Rig r = r13_rig(*w, OrderKind::Kidnap, false);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t vic1 = static_cast<std::uint32_t>(r.vic) + 1;
    bool seen[2] = {false, false}, popped[2] = {false, false};
    int first[2] = {-1, -1}, faced_ok = 0, loops = 0;
    bool walked_first = false;
    for (int t = 0; t < 6000; ++t) {
        Entity before[2] = {all[r.party[0] - 1], all[r.party[1] - 1]};
        const Entity vic0 = all[r.vic];
        bool on0[2];
        int c0[2] = {0, 0};
        for (int k = 0; k < 2; ++k) {
            int c = 0;
            std::uint32_t tg = 0;
            on0[k] = w->orders().stop12_of(r.party[k] - 1, c, tg);
            c0[k] = c;
        }
        sq_tick(*w);
        for (int k = 0; k < 2; ++k) {
            int c = 0;
            std::uint32_t tg = 0;
            const bool on = w->orders().stop12_of(r.party[k] - 1, c, tg);
            if (on && !seen[k]) {
                seen[k] = true;
                first[k] = c;
                EXPECT_EQ(tg, vic1);
                if (w->movement().goto_active(r.party[k] - 1)) walked_first = true;
            }
            if (seen[k] && !on && on0[k]) popped[k] = true;
            const Entity& m = all[r.party[k] - 1];
            if (on0[k] && on && c != c0[k] && before[k].frame == 0 && m.fine_col == before[k].fine_col &&
                m.fine_row == before[k].fine_row) {
                ++loops;
                // Where the victim stood at that moment: the one with the higher index moves later.
                const Entity& v = r.vic > r.party[k] - 1 ? vic0 : all[r.vic];
                const int dx = (static_cast<int>(v.fine_col) - before[k].fine_col) * 96 + v.sub_x -
                               before[k].sub_x;
                const int dy = (static_cast<int>(v.fine_row) - before[k].fine_row) * 96 + v.sub_y -
                               before[k].sub_y;
                std::uint8_t f = before[k].facing, flip = 0;
                goc::core::MovementSystem::face_toward(dx, dy, w->movement().row_facings(before[k]),
                                                       f, flip);
                if (m.facing == f) ++faced_ok;
            }
        }
        if (popped[0] && popped[1]) break;
    }
    std::printf("  kidnap men's Stops: first counts %d / %d, walked first %d, loops %d faced %d, "
                "popped %d / %d\n", first[0], first[1], walked_first ? 1 : 0, loops, faced_ok,
                popped[0] ? 1 : 0, popped[1] ? 1 : 0);
    for (int k = 0; k < 2; ++k) {
        EXPECT(seen[k]);
        EXPECT(first[k] <= 80 && first[k] > 0);
        EXPECT(popped[k]);
    }
    EXPECT(loops > 0);
    EXPECT_EQ(faced_ok, loops);
}

// 0x4D0060 L552: after the Bribe man's own Stop(0, 166, target) (L543) each +0x114 man gets
// Stop(0, 166, the same target) on his own goals, on top of whatever he was walking: he halts
// where he stands and stands it out.
GOC_TEST(squads_r13_bribe_men_stand_a_stop_166_on_top_4D0060_L552) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    for (int i = 0; i < 300; ++i) sq_tick(*w);
    R13Rig r = r13_rig(*w, OrderKind::BribePerson, true);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const int g = all[r.head].gang;
    all[r.head].intelligence = 250;
    all[r.head].intimidation = 250;
    all[r.vic].attitude_hostility[static_cast<std::size_t>(g)] = 0;
    all[r.vic].attitude_fear[static_cast<std::size_t>(g)] = 255;
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    const std::uint32_t vic1 = static_cast<std::uint32_t>(r.vic) + 1;
    bool head_seen = false, men_seen[2] = {false, false}, men_popped[2] = {false, false};
    int men_first[2] = {-1, -1};
    bool halted = true;
    for (int t = 0; t < 5000; ++t) {
        bool prev[2];
        for (int k = 0; k < 2; ++k) {
            int c = 0;
            std::uint32_t tg = 0;
            prev[k] = w->orders().stop12_of(r.party[k] - 1, c, tg);
        }
        sq_tick(*w);
        int hc = 0;
        std::uint32_t ht = 0;
        const bool head_on = w->orders().stop12_of(r.head, hc, ht);
        if (head_on && ht == vic1 && hc > 0) head_seen = true;
        for (int k = 0; k < 2; ++k) {
            int c = 0;
            std::uint32_t tg = 0;
            const bool on = w->orders().stop12_of(r.party[k] - 1, c, tg);
            if (on && !prev[k]) {
                men_seen[k] = true;
                if (men_first[k] < 0) men_first[k] = c;
                EXPECT_EQ(tg, vic1);
                if (w->movement().goto_active(r.party[k] - 1)) halted = false;
            }
            if (!on && prev[k] && men_seen[k]) men_popped[k] = true;
        }
        if (!w->orders().queue(r.head)->has_current()) break;
    }
    std::printf("  bribe men's Stops: head %d, men first %d / %d, halted %d, popped %d / %d\n",
                head_seen ? 1 : 0, men_first[0], men_first[1], halted ? 1 : 0,
                men_popped[0] ? 1 : 0, men_popped[1] ? 1 : 0);
    EXPECT(head_seen);
    for (int k = 0; k < 2; ++k) {
        EXPECT(men_seen[k]);
        EXPECT(men_first[k] <= 166 && men_first[k] > 0);
    }
    EXPECT(halted);
}

// 0x4D45B0 L477 calls the victim's vt+0x130; the civilian vtable 0x7803C0 ends at +0xF8, so retail
// never kidnaps a class-16 person. The recode's stand-in (seize, surround, register) is gone: the
// order ends with the bark and touches him not at all (no hold, no grab record).
GOC_TEST(squads_r13_kidnap_of_a_civilian_ends_untouched_4D45B0_7803C0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    for (int i = 0; i < 300; ++i) sq_tick(*w);
    R13Rig r = r13_rig(*w, OrderKind::Kidnap, true);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const std::size_t recs = w->movement().records().size();
    for (int t = 0; t < 3000 && w->orders().queue(r.head)->has_current(); ++t) {
        sq_tick(*w);
        EXPECT(!all[r.vic].arrested);
        EXPECT(!all[r.vic].custody);
    }
    EXPECT(!w->orders().queue(r.head)->has_current());
    EXPECT_EQ(w->movement().records().size(), recs);
}

// Lane squads r15 (the escort car): 0x746950 phase 0 (@0x7469C7-@0x746C14)
// sends the squad's car to the captive's point (the squad's +0xB8, else 0x5737D0's new one at the
// station: new 0x168, vt+0x3C onto city+0xEE8, 0x617010 to the captive) and case 1 with a car
// is Stop(0, 12000, captive) + vt+0x80 every update (@0x746DBB-@0x746DD9): the head stands. The
// car's arrival is code 6 on the squad (0x745E70: the kind-32 goal's phase := 2); case 2
// (@0x746E2E) then walks the squad to the station. Before: the squad walked off at once.
GOC_TEST(squads_r15_escort_squad_waits_for_its_car_746950_5737D0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto& all = w->entities().all();
    const std::uint32_t c1 = static_cast<std::uint32_t>(r.cmd) + 1;
    EXPECT(w->debug_police_challenge(r.head, r.cmd));
    int t_wait = -1, t_go = -1;
    int cc0 = -1, cr0 = -1, cc1 = -1, cr1 = -1;
    for (int t = 0; t < 20000 && t_go < 0; ++t) {
        sq_tick(*w);
        int cnt = 0;
        std::uint32_t tg = 0;
        const bool stopped = w->orders().stop12_of(r.head, cnt, tg) && tg == c1;
        const auto* sqd = w->police_squads().find(static_cast<std::uint32_t>(r.head) + 1);
        if (t % 2000 == 0 && sqd && sqd->car_index1 != 0)
            std::printf("    t=%d car (%d,%d) alive %d driver %u stopped %d\n", t,
                        all[sqd->car_index1 - 1].fine_col, all[sqd->car_index1 - 1].fine_row,
                        all[sqd->car_index1 - 1].alive ? 1 : 0,
                        all[sqd->car_index1 - 1].driver_index1, stopped ? 1 : 0);
        if (t_wait < 0 && stopped) {
            t_wait = t;
            EXPECT(sqd && sqd->car_index1 != 0);   // the squad got a car (0x5737D0)
            if (sqd && sqd->car_index1 != 0) {
                const Entity& car = all[sqd->car_index1 - 1];
                EXPECT(car.alive);
                cc0 = car.fine_col;
                cr0 = car.fine_row;
            }
        }
        if (t_wait >= 0 && t > t_wait && !stopped && w->movement().goto_active(r.head)) {
            t_go = t;   // case 2: distant station, walk to the car
            EXPECT(w->driving().riding(r.head));
            EXPECT(!w->driving().riding(r.cmd));
            if (sqd && !sqd->members.empty()) EXPECT(w->driving().riding(sqd->members.front() - 1));
            if (sqd && sqd->car_index1 != 0) {
                cc1 = all[sqd->car_index1 - 1].fine_col;
                cr1 = all[sqd->car_index1 - 1].fine_row;
            }
        }
        if (t_wait >= 0 && t_go < 0) EXPECT(!w->movement().goto_active(r.head));   // he stands
    }
    std::printf("  head waits from tick %d, walks off at %d; car (%d,%d) -> (%d,%d), command at "
                "(%d,%d)\n", t_wait, t_go, cc0, cr0, cc1, cr1, all[r.cmd].fine_col,
                all[r.cmd].fine_row);
    EXPECT(t_wait >= 0);
    EXPECT(t_go > t_wait);                    // the car had to arrive first
    const int d0 = std::max(std::abs(cc0 - all[r.cmd].fine_col), std::abs(cr0 - all[r.cmd].fine_row));
    const int d1 = std::max(std::abs(cc1 - all[r.cmd].fine_col), std::abs(cr1 - all[r.cmd].fine_row));
    EXPECT(d1 < d0 || d0 <= 3);               // it drove to him
}

// 1.9, a player's report ("arrested gangsters get no trial"): 0x4DA9D0 lets a held leader go when his holder's
// life state is not normal. Ours let him go as soon as the officer sat in the car to the station, so the leader came to
// the cell without bit 0x80 (Entity::arrested) and the court (0x485030) closed his case: nobody held.
GOC_TEST(h181_a_prisoner_stays_arrested_in_the_police_car_4DA9D0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 2);
    const std::size_t g = sq_hood(*w, 1, 1);
    auto& ents = w->entities_mutable();
    auto& all = ents.all_mutable();
    int sc = -1, sr = -1, pc = -1, pr = -1;
    EXPECT(w->debug_police_dept_pos6(sc, sr));
    for (const Entity& at : all) {   // somebody's place in the street, too far from the station to walk (1800 units)
        if (at.kind != EntityKind::Person || !at.on_map()) continue;
        const int d = std::max(std::abs(at.fine_col - sc), std::abs(at.fine_row - sr));
        const auto* cell = w->grid()->at(at.fine_col, at.fine_row);
        if (d < 25 || d > 60 || !cell || cell->type != 0 || !w->movement().walkable(at.fine_col, at.fine_row)) continue;
        pc = at.fine_col;
        pr = at.fine_row;
        break;
    }
    EXPECT(men.size() == 2 && g < all.size() && pc >= 0);
    if (men.size() != 2 || g >= all.size() || pc < 0) return;
    const std::size_t h = men[0];
    const auto g1 = static_cast<std::uint32_t>(g) + 1;
    for (const std::size_t x : men) w->orders().clear(x);
    w->orders().clear(g);
    EXPECT(goc::core::promote_to_squad_head(ents, w->police_squads(), h, SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, w->police_squads(), h, men[1]));
    for (const std::size_t x : {h, men[1], g}) sq_place(all[x], pc, pr);
    all[g].type_index = 28;
    all[g].raw_tag = 28;   // a crew leader, wanted for a solved murder
    all[g].arrested = all[g].custody = all[g].held_standing = false;
    all[g].wanted = true;
    goc::core::CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 26;
    c.state = goc::core::CrimeState::Solved;
    c.grace = 8;
    c.gang = all[g].gang;
    c.suspicion = 300;
    c.col = static_cast<std::uint16_t>(pc);
    c.row = static_cast<std::uint16_t>(pr);
    c.suspects.push_back(g1);
    w->justice().crimes_mutable().push_back(c);
    Order esc = sq_order(OrderKind::ArrestEscort, goc::core::kOrderAutoIssued | goc::core::kOrderPoliceSquad, 0, g1);
    esc.target_id = all[g].id;
    w->orders().assign(h, esc);
    int cuffed = -1, rode = 0, lost = -1, t = 0;
    for (; t < 20000 && !all[g].custody; ++t) {
        sq_tick(*w);
        if (cuffed < 0 && all[g].arrested) cuffed = t;
        if (cuffed >= 0 && all[h].aboard) ++rode;
        if (cuffed >= 0 && lost < 0 && !all[g].arrested) lost = t;
    }
    std::printf("  arrested at tick %d, %d ticks in the car, mark lost at %d, in the cell at %d\n", cuffed, rode, lost, t);
    EXPECT(cuffed >= 0);
    EXPECT(rode > 0);
    EXPECT_EQ(lost, -1);
    EXPECT(all[g].custody);
    EXPECT(all[g].arrested);
    // The court: open this week, and still open a week later because he sits there.
    const auto state = [&] {
        for (const auto& k : w->justice().crimes())
            if (k.serial == c.serial) return k.state;
        return goc::core::CrimeState::Deleting;
    };
    w->debug_run_justice_weekly();
    EXPECT_EQ(static_cast<int>(state()), static_cast<int>(goc::core::CrimeState::InCourt));
    w->debug_run_justice_weekly();
    EXPECT_EQ(static_cast<int>(state()), static_cast<int>(goc::core::CrimeState::InCourt));
    EXPECT(all[g].custody && all[g].arrested);
}

// 0x74A360 and 0x5871C0. A Kill over a station
// escort does not release the prisoner. A timed goal 1 is above
// the earlier cuff, only the captive head needs pavement.
GOC_TEST(ext5_suspended_station_escort_stops_prisoner_and_crew) {
    if (!sq_install()) { std::puts("  (skipped: no install)"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto& store = w->entities_mutable();
    auto& all = store.all_mutable();
    auto& mv = w->movement();
    auto& os = w->orders();
    auto men = sq_constables(*w, 4);
    EXPECT_EQ(men.size(), 4u);
    const auto a = sq_hood(*w, 0, 1);
    EXPECT(a < all.size());
    if (men.size() != 4 || a >= all.size()) return;
    const auto h = men[0], v = men[1], m = men[2];
    const auto h1 = static_cast<std::uint32_t>(h + 1);
    const auto v1 = static_cast<std::uint32_t>(v + 1);
    auto& t = all[v];
    bool pavement = false;
    for (const auto& at : all) {
        if (!at.on_map() || !mv.quad_walkable(at.fine_col, at.fine_row, 48, 48)) continue;
        t.fine_col = at.fine_col;
        t.fine_row = at.fine_row;
        t.sub_x = t.sub_y = 48;
        pavement = true;
        break;
    }
    EXPECT(pavement);
    t.gang = all[m].gang = 1;
    t.raw_tag = 28;
    all[m].raw_tag = 29;
    all[m].head_index1 = v1;
    goc::core::Msvc1998Rng rng;
    for (unsigned j = 0; j < 3; ++j) {
        all[h].raw_tag = j == 1 ? 20 : 18;
        t.arrested = true;
        t.escort_officer = h1;
        for (auto i : men) os.clear(i);
        os.hold_stop12(v, h1);
        os.assign(h, sq_order(OrderKind::ArrestEscort, goc::core::kOrderAutoIssued |
            (j == 1 ? goc::core::kOrderFbiDetail : goc::core::kOrderPoliceSquad), j == 2 ? 1 : 3, v1));
        EXPECT_EQ(w->debug_bout_target_reacts(h, a), 2);
        const auto* q = os.queue(h);
        EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson);
        EXPECT(q && q->pending_count() == 1 && q->pending().front().phase() == 0);
        const unsigned n = j == 2 ? 0u : 12000u;
        EXPECT_EQ(os.lead_stop(v), n);
        EXPECT_EQ(os.lead_stop(m), n);
        EXPECT_EQ(os.lead_stop(men[3]), 0u);
        os.set_person_update(true);
        os.tick_prelude(mv, store, rng);
        EXPECT(t.arrested && t.escort_officer == h1);
        if (n) {
            os.step_person(v, mv, store, rng);
            EXPECT_EQ(os.lead_stop(v), 11999u);
            int count = 0;
            std::uint32_t face = 0;
            EXPECT(os.stop12_of(v, count, face) && count == 12000 && face == h1);
        }
        os.clear(h);
        os.tick_prelude(mv, store, rng);
        EXPECT(!t.arrested && !t.escort_officer);
        EXPECT_EQ(os.lead_stop(v), 0u);
    }
}

// 0x74A960 and 0x587400 remove the current and all
// suspended escorts without consuming an unrelated order.
GOC_TEST(ext5_done_arrest_marker_prunes_only_escorts) {
    if (!sq_install()) { std::puts("  (skipped: no install)"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    auto men = sq_constables(*w, 4);
    EXPECT_EQ(men.size(), 4u);
    if (men.size() != 4) return;
    auto& store = w->entities_mutable();
    auto& mv = w->movement();
    auto& os = w->orders();
    goc::core::Msvc1998Rng rng;
    for (unsigned j = 0; j < 4; ++j) {
        const auto i = men[j];
        auto& e = store.all_mutable()[i];
        e.raw_tag = j == 0 ? 18 : j == 1 ? 19 : j == 2 ? 20 : 17;
        os.clear(i);
        const Order escort = sq_order(OrderKind::ArrestEscort,
            goc::core::kOrderAutoIssued | (j == 1 ? goc::core::kOrderFbiDetail : goc::core::kOrderPoliceSquad), 0);
        const Order stand = sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 0);
        const Order back = sq_order(OrderKind::GoTo, goc::core::kOrderAutoIssued, 0);
        os.assign(i, stand);
        os.assign(i, escort);
        os.assign(i, back);
        os.assign(i, escort);
        const auto r = mv.record_new(goc::core::MovementSystem::kRecordOrder, 12, 17, 48, 48, rng);
        e.marker1 = r;
        mv.record_add(r, static_cast<std::uint32_t>(i) + 1);
        // sq_tick can end on the light half of 0x663EF0. These direct
        // dispatches represent real vt+0x4C updates (World::run_person_updates).
        os.set_person_update(true);
        auto update = [&] { os.step_person(i, mv, store, rng); };
        e.look_tick = 32;
        update();
        EXPECT_EQ(e.marker1, r);  // still live
        mv.record_set_done(r);
        e.look_tick = 63;
        update();
        EXPECT_EQ(e.marker1, r);
        EXPECT_EQ(os.queue(i)->pending_count(), 3u);
        if (j == 0) {
            os.clear(i);
            os.assign(i, escort);
            os.assign(i, back);
            os.assign(i, escort);
        }
        e.look_tick = 64;
        update();
        const auto* q = os.queue(i);
        EXPECT_EQ(e.marker1, j == 3 ? r : 0u);
        EXPECT_EQ(mv.records()[r - 1].people.size(), j == 3 ? 1u : 0u);
        EXPECT_EQ(q->pending_count(), j == 3 ? 3u : 1u);
        if (j != 3) EXPECT(!q->pending().empty() && q->pending().front().kind == OrderKind::GoTo);
        EXPECT(j == 0 ? !q->current() : q->current() && q->current()->kind == OrderKind::Stand);
    }
}

GOC_TEST(ext_agent_visits_all_territories_before_tick_429690) {
    if (!sq_install()) return;
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    sq_tick(*w);
    std::size_t c = 0, g = 0;
    EXPECT(sq_latch_rig(*w, c, g));
    auto& e = const_cast<EntityStore&>(w->entities()).all_mutable()[c];
    auto* claims = const_cast<goc::core::CityGrid*>(w->grid())->block_claims_mutable(
        e.fine_col / 5u, e.fine_row / 5u);
    EXPECT(claims != nullptr);
    if (!claims) return;
    *claims = {1, 0, 2, 0};
    e.raw_tag = 19;
    e.look_tick = 32;
    e.payroll_flags = 2;   // earlier visit
    w->orders().assign(c, sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 1, 0));
    sq_tick(*w);
    EXPECT_EQ(w->entities().all()[c].payroll_flags, 7);

    // 0x425A90 checks turf before selecting the riding arm.
    const auto car = sq_car(*w);
    EXPECT(car < w->entities().all().size());
    if (car >= w->entities().all().size()) return;
    auto& rider = w->entities_mutable().all_mutable()[c];
    rider.aboard = true;
    rider.vehicle_index1 = static_cast<std::uint32_t>(car) + 1;
    rider.look_tick = 64;
    auto* next = const_cast<goc::core::CityGrid*>(w->grid())->block_claims_mutable(
        rider.fine_col / 5u, rider.fine_row / 5u);
    EXPECT(next != nullptr);
    if (!next) return;
    *next = {0, 0, 0, 1};
    w->orders().assign(c, sq_order(OrderKind::Stand, goc::core::kOrderAutoIssued, 1, 0));
    // world.cpp's light frame does not run police looks. The next
    // heavy frame reads the pre-increment value (0x425A90 L212).
    sq_tick(*w);
    EXPECT_EQ(w->entities().all()[c].payroll_flags, 7);
    EXPECT_EQ(int(w->entities().all()[c].look_tick), 64);
    sq_tick(*w);
    EXPECT(w->entities().all()[c].aboard);
    EXPECT_EQ(int(w->entities().all()[c].look_tick), 65);
    EXPECT_EQ(w->entities().all()[c].payroll_flags, 15);
}

// Placement (lane gaptraffic r25): the formers' cars are set down by vt+0x3C onto the
// department's Pos6 (0x576B30 -> 0x5FA380 -> 0x614E10 -> 0x6161E0): the parking spiral from (96,52), one car
// after another, so the cars stand on distinct lane cells and their distance from Pos6 never falls from one car to
// the next (the spiral's rings): nothing like the old ring round the 301-man stack at (101,72). The first two are the
// places the round-12 live capture of the retail former recorded, (95,53) and (95,52).
GOC_TEST(squads_r25_the_formers_cars_are_set_down_on_the_spiral_from_pos6_614E10_6161E0) {
    if (!sq_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sq_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(nullptr);
    sq_tick(*w);
    constexpr std::size_t kHeads = 8;
    auto men = sq_constables(*w, kHeads);
    if (men.size() < kHeads) { std::printf("  (skipped: no rig)\n"); return; }
    int hc = -1, hr = -1;
    EXPECT(w->debug_police_dept_pos6(hc, hr));
    EXPECT(hc == 96 && hr == 52);
    // 0x6161E0 checks +0x2C bits 5..7. Scene1 already
    // reserves both cells in the capture. Exercise the recorded empty
    // spiral explicitly, without disturbing any other claim bits.
    auto* claims = w->traffic_mutable().retail_mover_world_mutable();
    EXPECT(claims != nullptr);
    if (!claims) return;
    for (int row : {53, 52}) {
        std::uint8_t type = 0;
        auto* bits = claims->claims_at(95, row, type);
        EXPECT(bits && (*bits & 0xE0u));
        if (bits) *bits &= ~0xE0u;
    }
    auto& ents = const_cast<EntityStore&>(w->entities());
    const auto& all = ents.all();
    int prev = 0, worst = 0;
    std::vector<std::pair<int, int>> cells;
    for (std::size_t k = 0; k < kHeads; ++k) {
        w->orders().clear(men[k]);
        EXPECT(goc::core::promote_to_squad_head(ents, w->police_squads(), men[k], SquadList::Investigation));
        w->debug_issue_investigation_car(static_cast<std::uint32_t>(men[k]) + 1);
        const auto* s = w->police_squads().find(static_cast<std::uint32_t>(men[k]) + 1);
        EXPECT(s && s->car_index1 != 0);
        if (!s || s->car_index1 == 0) return;
        const auto& e = all[s->car_index1 - 1];
        const int d = std::max(std::abs(static_cast<int>(e.fine_col) - hc), std::abs(static_cast<int>(e.fine_row) - hr));
        std::printf("  car %zu at (%u,%u), %d from Pos6\n", k, e.fine_col, e.fine_row, d);
        EXPECT(d >= prev);
        prev = d;
        worst = std::max(worst, d);
        const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
        EXPECT(c && c->type == 0);
        const std::pair<int, int> at{e.fine_col, e.fine_row};
        EXPECT(std::find(cells.begin(), cells.end(), at) == cells.end());
        cells.push_back(at);
        if (k == 0) EXPECT(e.fine_col == 95 && e.fine_row == 53);
        if (k == 1) EXPECT(e.fine_col == 95 && e.fine_row == 52);
    }
    EXPECT(worst <= 8);
}

// 0x582060. Controlled +94 ordered active, falling, active.
// Original child endpoints in pixel coordinates after 0x565F00 and
// 0x563670. The pose callback consumes a draw per live pursuit.
GOC_TEST(r7_detail_pursuit_preserves_order_and_cuts_last) {
    using namespace goc::core;
    struct One final : IRng {
        int n = 0;
        std::uint32_t next_u32() override { ++n; return 1; }
        void seed(std::uint32_t) override { n = 0; }
    } rng;
    std::vector<Cell> cells;
    for (std::uint16_t y = 0; y < 25; ++y) {
        for (std::uint16_t x = 0; x < 25; ++x) {
            Cell cell{};
            cell.fine_col = x;
            cell.fine_row = y;
            cell.type = 0;
            cell.attr = 1;
            cell.shape = 20;
            cells.push_back(cell);
        }
    }
    const auto grid = CityGrid::from_generated(5, 5, std::move(cells),
                                               std::vector<std::uint32_t>(25, 58), {});
    EntityStore people;
    for (int i = 0; i < 4; ++i) {
        Entity e{};
        e.id = static_cast<std::uint32_t>(10 + i);
        e.kind = EntityKind::Person;
        e.raw_tag = i == 0 ? 20 : 19;
        e.gang = -1;
        e.fine_col = static_cast<std::uint16_t>(3 + i);
        e.fine_row = static_cast<std::uint16_t>(i ? 1 + i : 3);
        e.sub_x = static_cast<std::int8_t>(24 + i);
        e.sub_y = 30;
        people.add(e);
    }
    MovementSystem move;
    move.set_grid(&grid);
    move.bind(people);
    OrderSystem commands;
    commands.bind(people);
    const std::vector<std::uint32_t> ids{1, 2, 3, 4};
    const auto& a = people.all();
    for (std::size_t i = 0; i < 4; ++i) move.ensure_agent(i);
    using G = MovementSystem::WorldGoal;
    const std::vector<G> goals{{816,318,1,0}, {816,499,0,1}};
    EXPECT(move.order_goto(0, 8, 5));
    EXPECT(move.order_goto(2, 8, 9));
    move.set_goals(2, a[2], {{782,882,1,0}}, false);
    people.all_mutable()[2].falling = true;
    Order hunt;
    hunt.kind = OrderKind::KillPerson;
    hunt.flags = kOrderAutoIssued | kOrderFbiDetail;
    hunt.target_index1 = 123;
    commands.assign(0, hunt);
    Order parked;
    parked.kind = OrderKind::Stand;
    parked.flags = kOrderAutoIssued | kOrderSquadCopy | kOrderFbiDetail;
    commands.assign(1, parked);
    commands.assign(2, parked);
    copy_detail_pursuit(ids, hunt, goals, people, commands, move, nullptr, rng);
    EXPECT_EQ(rng.n, 34);
    move.set_goals(0, a[0], goals, true);
    const auto check = [&](std::size_t i, const std::vector<G>& expected) {
        int col = a[i].fine_col, row = a[i].fine_row;
        std::size_t n = 0;
        for (const auto& g : move.lane_of(i)) {
            col += g.dc;
            row += g.dr;
            if (g.pass) continue;

            if (n < expected.size()) {
                EXPECT_EQ(col * 96 + g.sx, expected[n].x);
                EXPECT_EQ(row * 96 + g.sy, expected[n].y);
                EXPECT_EQ(g.gx, expected[n].gx);
                EXPECT_EQ(g.gy, expected[n].gy);
            }
            ++n;
        }
        EXPECT_EQ(n, expected.size());
    };
    check(0, {{808,318,1,0}, {816,326,1,1}, {816,499,0,1}});
    check(1, {{411,224,1,1}, {411,318,0,1}, {419,326,1,1}, {816,326,1,0},
              {824,334,1,1}, {824,507,0,1}});
    check(2, {{782,882,1,0}});
    check(3, {{603,334,0,-1}, {611,326,1,-1}, {816,326,1,0},
              {824,334,1,1}, {824,507,0,1}});
    const auto* first = commands.current_mutable(1);
    EXPECT(first && (first->flags & kOrderSquadPursuit));
    if (!first) return;
    const auto serial = first->serial;
    hunt.target_index1 = 124;
    copy_detail_pursuit(ids, hunt, {}, people, commands, move, nullptr, rng);
    EXPECT_EQ(rng.n, 36);
    EXPECT(commands.current_mutable(1) && commands.current_mutable(1)->target_index1 == 124);
    EXPECT(move.lane_of(1).empty() && move.lane_of(3).empty());
    EXPECT(!move.lane_of(2).empty());
    EXPECT(commands.current_mutable(1) && commands.current_mutable(1)->serial == serial);
    PoliceRaidSquads raids;
    RaidSquad squad;
    squad.phase = RaidSquadPhase::Return;
    squad.station_col = 3;
    squad.station_row = 3;
    for (auto id : ids) squad.members.push_back({id});
    raids.squads_mutable().push_back(squad);
    raids.tick(people, commands, 10000, 1);
    EXPECT(raids.any_live());
    commands.clear(0);
    for (int tick = 0; tick < 32; ++tick) raids.tick(people, commands, 10000, 1);
    EXPECT(commands.current_mutable(1) && commands.current_mutable(1)->kind == OrderKind::GoTo);
    EXPECT(commands.current_mutable(2) && commands.current_mutable(2)->kind == OrderKind::Stand);
    EXPECT(commands.current_mutable(3) && commands.current_mutable(3)->kind == OrderKind::GoTo);
}

GOC_TEST(r7_force_pass_uses_live_successors_and_later_transfers) {
    goc::core::World w;
    auto& ents = w.entities_mutable();
    for (unsigned i = 0; i < 16; ++i) {
        Entity p;
        p.kind = goc::core::EntityKind::Person;
        p.raw_tag = 17;
        p.alive = true;
        ents.add(p);
    }
    auto& book = w.police_squads();
    const auto add = [&](SquadList l, std::uint32_t h, std::vector<std::uint32_t> men) {
        goc::core::PoliceSquad sq;
        sq.head_index1 = h;
        sq.list = l;
        sq.members = men;
        book.squads(l).push_back(sq);
        ents.all_mutable()[h - 1].raw_tag = 18;
        for (auto id : men) ents.all_mutable()[id - 1].squad_index1 = h;
    };
    add(SquadList::Guard, 8, {1, 3, 2, 4});
    add(SquadList::Patrol, 7, {});
    add(SquadList::Investigation, 9, {6});
    add(SquadList::Backup, 5, {10, 11, 12});
    add(SquadList::Post, 13, {});
    auto& detail = w.justice().fbi().details.emplace_back();
    detail.bodies = {16, 15, 14};
    detail.men.resize(2);
    ents.all_mutable()[14].alive = false;
    std::vector<std::size_t> trace;
    w.debug_walk_force_updates([&](std::size_t i) {
        const auto id = static_cast<std::uint32_t>(i + 1);
        trace.push_back(id);
        if (id == 8) ents.all_mutable()[2].alive = false;
        if (id == 1 && ents.all()[i].squad_index1 == 8) {
            auto& m = book.find(8)->members;
            m.erase(m.begin());
            book.find(9)->members.push_back(id);
            ents.all_mutable()[i].squad_index1 = 9;
        }
        if (id == 2) ents.all_mutable()[3].alive = false;
        if (id == 7) ents.all_mutable()[4].alive = false;
    });
    const std::vector<std::size_t> want{8, 1, 2, 7, 9, 6, 1, 10, 11, 12, 13, 16, 14};
    EXPECT(trace == want);
    EXPECT_EQ(book.find(8)->members.size(), 1u);
    EXPECT_EQ(ents.all()[2].squad_index1, 0u);
    EXPECT_EQ(ents.all()[3].squad_index1, 0u);
    EXPECT_EQ(ents.all()[11].squad_index1, 10u);
    EXPECT_EQ(detail.bodies.size(), 2u);
    EXPECT_EQ(detail.men.size(), 1u);
}
