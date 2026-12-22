// Lane gapmisc round 12: (" round 12").
// The gangster person tick 0x4C3DD0 (vt+0x4C of class 28, 0x77EF60 +0x4C = 0x405FB5; class 31 through
// 0x496DF0) with no current order: not held (+0x84 & 0x80), +0x150 & 0xC == 0, not posted
// (+0x150 bit 0): 0x4C5D70 pops the next order, and with none
//  - a man with a gang whose cell differs from 0x6E1350's spot, +0xB8 bit 0 clear: a NEW order of kind
//    0x10 to the spot, then vt+0xC8 / vt+0x80; bit 0 set: only the team's +0x179 (L123);
//  - a man with no gang whose cell differs from +0x3E / +0x3F: the same order there.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool g12_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> g12_scene1() {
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

// A class-28 man of the human gang, alive, free, with a slot, not a row man; the schedules cleared
// so no man is one unless a test makes him so.
std::size_t g12_man(World& w, std::uint8_t tag = 28) {
    w.team_schedules_mutable().clear();
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != tag) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (!w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (e.custody || e.arrested || e.aboard || !e.squad.empty() || e.squad_leader1 != 0) continue;
        if (!w.orders().queue(i) || !goctest::link_test_man(w, i)) continue;
        return i;
    }
    return SIZE_MAX;
}

// Stand him `off` cells east of (col,row), unposted, with an empty queue.
void g12_stand(World& w, std::size_t i, int col, int row, int off) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    Entity& e = all[i];
    e.fine_col = static_cast<std::uint16_t>(col + off);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    e.post_cleared = true;   // not posted: the cell naming him (if any) does not hold him
    w.orders().clear(i);
}

// The current order after up to `ticks` ticks, or nullptr.
const goc::core::Order* g12_run(World& w, std::size_t i, int ticks) {
    for (int t = 0; t < ticks; ++t) {
        w.debug_run_ticks(1);
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current()) return q->current();
    }
    return nullptr;
}

bool g12_stage(std::optional<World>& w, std::size_t& man, int& bc, int& br, std::uint8_t tag = 28) {
    w = g12_scene1();
    if (!w) return false;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    man = g12_man(*w, tag);
    if (man == SIZE_MAX) return false;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    if (!w->orders().gang_base_of(all[man], bc, br)) return false;
    return true;
}

}  // namespace

// A man with a gang, no order, off the spot: the idle arm gives him the kind-0x10 order home.
GOC_TEST(gapmisc12_an_idle_gang_man_off_the_base_gets_the_order_home_4C3DD0) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    g12_stand(*w, man, bc, br, 4);
    const goc::core::Order* o = g12_run(*w, man, 8);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == OrderKind::ReturnToBase);
    EXPECT((o->flags & goc::core::kOrderAutoIssued) != 0);
    EXPECT(o->dest_col == bc && o->dest_row == br);
}

// On the spot he gets none.
GOC_TEST(gapmisc12_an_idle_man_on_the_spot_gets_no_order_4C3DD0) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    g12_stand(*w, man, bc, br, 0);
    EXPECT(g12_run(*w, man, 8) == nullptr);
}

// Whatever order ended (here one that completes at once), the next update takes the idle arm.
GOC_TEST(gapmisc12_the_order_that_just_ended_is_followed_by_the_walk_home_4C3DD0) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    g12_stand(*w, man, bc, br, 5);
    goc::core::Order o;
    o.kind = OrderKind::WithdrawCampaign;   // 0x75E0E0's completes-at-once arm
    w->orders().assign(man, o);
    bool saw_home = false;
    for (int t = 0; t < 8 && !saw_home; ++t) {
        w->debug_run_ticks(1);
        const goc::core::Order* c = w->orders().queue(man)->current();
        saw_home = c && c->kind == OrderKind::ReturnToBase;
    }
    EXPECT(saw_home);
}

// +0xB8 bit 0 (a row man): no order, the team's +0x179 instead (the pump).
GOC_TEST(gapmisc12_a_row_man_gets_no_order_of_his_own_4C3DD0_B8_bit0) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    g12_stand(*w, man, bc, br, 4);
    goc::core::TeamSchedule ts;
    // A schedule of another gang: the man is a row man (+0xB8 bit 0) but the pump (0x496DF0's +0x179
    // hand-out, which would hand HIS own Return-to-Base through 0x496310) does not read him, so any
    // order he gets is the idle arm's.
    ts.gang = (w->entities().all()[man].gang + 1) % 4;
    ts.head1 = 0;
    goc::core::TeamRow row;
    row.man1 = static_cast<std::uint32_t>(man) + 1;
    ts.rows.push_back(row);
    w->team_schedules_mutable().push_back(ts);
    EXPECT(w->team_row_man(man));
    const goc::core::Order* o = g12_run(*w, man, 8);
    const bool own_return = o && o->kind == OrderKind::ReturnToBase &&
                            (o->flags & goc::core::kOrderAutoIssued) != 0 && o->dest_col == bc;
    EXPECT(!own_return);
}

// A posted manager (+0x150 bit 0: a cell names him, nothing cleared it) takes no idle arm.
GOC_TEST(gapmisc12_a_posted_manager_does_not_walk_home_4C3DD0_L51) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    g12_stand(*w, man, bc, br, 4);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[man].post_cleared = false;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    goc::core::Cell* host = nullptr;
    for (goc::core::Cell& c : grid.cells_mutable())
        if (c.is_business() && c.runner_entity == 0) { host = &c; break; }
    EXPECT(host != nullptr);
    if (!host) return;
    host->runner_entity = static_cast<std::uint32_t>(man) + 1;
    EXPECT(g12_run(*w, man, 8) == nullptr);
}

// A man with no gang walks to +0x3E / +0x3F.
GOC_TEST(gapmisc12_a_gangless_man_walks_to_his_home_cell_4C3DD0_L78) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[man].gang = -1;
    all[man].has_home = true;
    all[man].home_col = static_cast<std::uint8_t>(bc);
    all[man].home_row = static_cast<std::uint8_t>(br);
    g12_stand(*w, man, bc, br, 6);
    const goc::core::Order* o = g12_run(*w, man, 8);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == OrderKind::ReturnToBase);
    EXPECT(o->dest_col == bc && o->dest_row == br);
}

// 0x4C3DD0 is the class 28 / 31 tick only: a hood (29) off his base gets none from it.
GOC_TEST(gapmisc12_a_hood_is_not_covered_by_the_gangster_tick_4C3DD0) {
    if (!g12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<World> w;
    std::size_t man = SIZE_MAX;
    int bc = -1, br = -1;
    // A class-28 man to read the base from, then a gang hood (29) stood off it.
    EXPECT(g12_stage(w, man, bc, br));
    if (man == SIZE_MAX || bc < 0) return;
    std::size_t hood = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 29 &&
            e.gang == all[man].gang && !e.custody && !e.arrested && !e.aboard && w->orders().queue(i)) {
            hood = i;
            break;
        }
    }
    if (hood == SIZE_MAX) { std::printf("  (no gang hood in Scene1)\n"); return; }
    g12_stand(*w, hood, bc, br, 4);
    const goc::core::Order* o = g12_run(*w, hood, 8);
    const bool own_return = o && o->kind == OrderKind::ReturnToBase &&
                            (o->flags & goc::core::kOrderAutoIssued) != 0;
    EXPECT(!own_return);
}
