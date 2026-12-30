// Issue 16. Standalone Scene1 tests. Fixture helpers from tests/test_lane_squads.cpp.
#include <algorithm>
#include <cstdint>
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
using namespace goc::core;

const Order* current(World& w, std::size_t i) {
    auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}

struct Detail {
    std::size_t h, a, b, car;
    int x, y;
    std::uint32_t id() const { return static_cast<std::uint32_t>(h + 1); }
    bool make(World& w, SquadList list) {
        sq_tick(w);
        auto& store = const_cast<EntityStore&>(w.entities());
        auto& all = store.all_mutable();
        auto men = sq_constables(w, 3);
        if (men.size() != 3 || !sq_street_run(w, 12, x, y)) return false;
        h = men[0]; a = men[1]; b = men[2];
        for (car = 0; car < all.size(); ++car)
            if (all[car].kind == EntityKind::Vehicle && all[car].alive &&
                !all[car].driver_index1 && all[car].on_map()) break;
        if (car == all.size()) return false;
        for (auto m : men) {
            w.orders().clear(m);
            sq_place(all[m], x, y);
            w.movement().ensure_agent(m);
            w.movement().cancel_goto(m);
        }
        auto& sq = w.police_squads();
        if (!promote_to_squad_head(store, sq, h, list) ||
            !squad_add_member(store, sq, h, a) || !squad_add_member(store, sq, h, b)) return false;
        const bool post = list == SquadList::Post;
        Order lead = sq_order(post ? OrderKind::GuardPosition : OrderKind::Patrol,
                              kOrderAutoIssued, 0, post ? id() : 0);
        lead.dest_col = static_cast<std::uint16_t>(x);
        lead.dest_row = static_cast<std::uint16_t>(y);
        if (post) lead.flags |= kOrderDone;
        if (list == SquadList::Backup) {
            const auto car1 = static_cast<std::uint32_t>(car + 1);
            sq.find(id())->car_index1 = car1;
            lead.money = static_cast<std::int32_t>(car1);
            slot = w.debug_backup_squads();
            w.debug_plant_backup_squad(id()-1, car1, {static_cast<std::uint32_t>(a),
                                                      static_cast<std::uint32_t>(b)});
            w.debug_set_backup_dirty(false);
            w.debug_set_backup_squad_leg(slot, 2, 0, lead.dest_col, lead.dest_row);
        }
        w.orders().assign(h, lead);
        for (auto m : {a, b})
            w.orders().assign(m, sq_order(post ? OrderKind::Stand : OrderKind::Patrol,
                                          kOrderAutoIssued, 0, id()));
        return true;
    }
    std::size_t slot = 0;
};

void handover(SquadList list) {
    auto w = sq_scene1();
    Detail d{};
    if (!w) { goctest::skip("no Scene1"); return; }
    if (!d.make(*w, list)) { EXPECT(false); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    // The new head may pick a new leg immediately. A stale countdown would
    // show the previous head's interrupted journey survived the transfer.
    if (list == SquadList::Backup) w->debug_set_backup_squad_leg(d.slot, 2, 45, 1, 1);
    all[d.h].alive = false;
    sq_tick(*w);
    const auto heir = static_cast<std::uint32_t>(d.a + 1);
    const auto* sq = w->police_squads().find(heir);
    EXPECT(sq && sq->members.size() == 1 && sq->members[0] == d.b+1);
    const Order* lead = current(*w, d.a);
    const Order* man = current(*w, d.b);
    EXPECT(man && man->target_index1 == heir);
    if (list == SquadList::Post) {
        EXPECT(lead && lead->kind == OrderKind::GuardPosition && lead->target_index1 == heir);
        EXPECT(man && man->kind == OrderKind::Stand);
    } else {
        EXPECT(lead && lead->kind == OrderKind::Patrol && !lead->target_index1);
        EXPECT(man && man->kind == OrderKind::Patrol);
        EXPECT(w->debug_backup_squads() > d.slot);
        if (w->debug_backup_squads() <= d.slot) return;
        const auto& b = w->debug_backup_squad(d.slot);
        EXPECT(b.head == d.a && b.retry == 0 && b.car1 == d.car+1);
        EXPECT(b.phase == 0 || b.dest_col != 1 || b.dest_row != 1);
        EXPECT(b.men.size() == 1 && b.men.front() == d.b);
    }
}

GOC_TEST(issue16_2_cancelled_backup_walk_leaves_phase_two) {
    auto w = sq_scene1();
    Detail d{};
    if (!w) { goctest::skip("no Scene1"); return; }
    if (!d.make(*w, SquadList::Backup)) { EXPECT(false); return; }
    EXPECT(w->movement().order_goto(d.h, d.x + 3, d.y));
    sq_tick(*w);
    EXPECT(w->movement().goto_active(d.h));
    w->movement().cancel_goto(d.h);
    EXPECT(!w->movement().goto_active(d.h) && !w->movement().goto_done(d.h));
    // Empty area so the patrol cannot immediately start another phase-two leg.
    sq_tick(*w);
    EXPECT(w->debug_backup_squads() > d.slot &&
           w->debug_backup_squad(d.slot).phase == 0);
}

GOC_TEST(issue16_3_backup_handover) { handover(SquadList::Backup); }
GOC_TEST(issue16_4_post_handover) { handover(SquadList::Post); }

GOC_TEST(issue16_5_arrest_closes_stranded_door) {
    auto w = sq_scene1();
    if (!w) { goctest::skip("no Scene1"); return; }
    sq_tick(*w);
    CmdRig r = sq_command_rig(*w);
    if (!r.ok) { EXPECT(false); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    std::size_t car = 0;
    for (; car < all.size(); ++car)
        if (all[car].kind == EntityKind::Vehicle && all[car].alive &&
            !all[car].driver_index1 && all[car].on_map()) break;
    if (car == all.size()) { EXPECT(false); return; }
    auto* sq = w->police_squads().find(static_cast<std::uint32_t>(r.head + 1));
    sq->car_index1 = static_cast<std::uint32_t>(car + 1);
    all[car].aux_n = 1;
    all[car].aux_phase[0] = 1;
    all[car].aux_dir[0] = 0;
    EXPECT(w->debug_police_challenge(r.head, r.cmd));
    int count = 0;
    std::uint32_t target = 0;
    for (int i = 0; i < 40 && !w->orders().stop12_of(r.head, count, target); ++i) sq_tick(*w);
    EXPECT(target == r.cmd + 1);
    EXPECT(all[car].aux_dir[0] == -1 || all[car].aux_phase[0] == -1);
}

void chase(bool same) {
    auto w = sq_scene1();
    Detail d{};
    if (!w) { goctest::skip("no Scene1"); return; }
    if (!d.make(*w, SquadList::Patrol)) { EXPECT(false); return; }
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    const auto g = sq_hood(*w, 0, 0);
    if (g >= all.size()) { EXPECT(false); return; }
    w->orders().clear(g);
    w->movement().cancel_goto(g);
    sq_place(all[g], d.x + (same ? 0 : 3), d.y);
    Order k = sq_order(OrderKind::KillPerson, kOrderAutoIssued, same ? 1 : 0,
                       static_cast<std::uint32_t>(g+1));
    k.target_id = all[g].id;
    k.dest_col = all[g].fine_col;
    k.dest_row = all[g].fine_row;
    if (same) {
        // Two distant voters defeat C4 even though the head is at the target.
        for (auto m : {d.a,d.b}) sq_place(all[m], d.x + 11, d.y);
        k.flags = with_squad_goal_sub(k.flags | kOrderSquadPursuit, 4);
        k.money = 1;
        EXPECT(w->movement().order_goto(d.h, d.x, d.y));
    } else {
        // Start while waiting so free() must pass first, then idle() at phase zero.
        k.flags |= kOrderSquadWait;
    }
    w->orders().clear(d.h);
    w->orders().assign(d.h, k);
    EXPECT(current(*w, d.h) && current(*w, d.h)->kind == OrderKind::KillPerson);
    for (int i = 0; i < 12; ++i) {
        sq_tick(*w);
        const auto* o = current(*w, d.h);
        if (!o || o->kind != OrderKind::KillPerson) break;
        if (same && !(o->flags & kOrderSquadPursuit)) {
            EXPECT(all[d.h].fine_col == all[g].fine_col && all[d.h].fine_row == all[g].fine_row);
            return;
        }
        if (!same && (o->flags & kOrderSquadPursuit) && !(o->flags & kOrderSquadWait)) return;
    }
    const auto* final_order = current(*w, d.h);
    EXPECT(final_order && final_order->kind == OrderKind::KillPerson);
    if (same) EXPECT(final_order && !(final_order->flags & kOrderSquadPursuit));
    else EXPECT(final_order && (final_order->flags & kOrderSquadPursuit) &&
                !(final_order->flags & kOrderSquadWait));
}

GOC_TEST(issue16_7_parked_followers_release_both_waits) { chase(false); }
GOC_TEST(issue16_8_same_cell_ends_pursuit_despite_failed_vote) { chase(true); }
}  // namespace
