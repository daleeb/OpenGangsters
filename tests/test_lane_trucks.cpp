// Lane trucks (1.4), the rest. Static reads of (no retail
// run); -TRUCKS, decompiles
//
// The Export order 0x4CB340 phase 1 puts the goods ledger's truck (0x41FBD0) in the man's car slot
// +0x154 (@0x4CB54B), sets its +0x54 |= 4 (@0x4CB551) and calls vt+0xE8 = 0x4C5940 (@0x4CB558): the
// walk to the van and a type-10 car goal on it. The car goal (0x4C3DD0 case 10) closes the van's
// doors (0x6152B0, L611, ecx = +0x154) and calls 0x617010 on it: errand 4 pops the van's kind-2 wait
// node and hands its +0x12C back as the destination. The van is on no list: 0x41DFA0 steps it (vt+0x38)
// while he drives. Phase 2: +0x54 &= ~4 (@0x4CB620), 0x618C50 (@0x4CB631), 0x41FD70 (@0x4CB665).

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/move/driving.h"
#include "core/move/traffic.h"
#include "core/move/vehicle_aux.h"
#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/hire_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::GangDef;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::SupplyContract;
using goc::core::TrafficSystem;
using goc::core::World;

namespace {

std::unique_ptr<World> trucks_scene(const char* name) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) return nullptr;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

int order_phase(const World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    const Order* o = q ? q->current() : nullptr;
    return o ? o->phase() : -1;
}

}  // namespace

// 0x4CB340 ph1 -> 0x4C5940 -> 0x4C3DD0 case 10 -> 0x617010, the van driven by the Export man:
//  - phase 1 leaves him on a car goal on THE truck (no gang car: 0x4C5940's +8 is this[85], the
//    van 0x41FBD0 gave), the van mounted (+0x54 bit 2);
//  - boarding closes every door of the van (0x6152B0, a man of class 29: +0x84 bit 7 clear) and
//    0x617010's errand-4 arm pops its kind-2 wait node (the van leaves the warehouse);
//  - while he drives, the van is on no list's step order (0x41DFA0 steps it) and moves;
//  - phase 2 unmounts it (+0x54 &= ~4) and 0x41FD70 counts: a station end books the goods and
//    releases the van to the tail of +0x23C.
GOC_TEST(trucks_export_man_drives_the_ledger_van_0x4CB340_0x4C5940) {
    auto w = trucks_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid() || !w->traffic().retail_mover()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    int g = 0;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) g = static_cast<int>(i);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = nullptr;
    int door_c = -1, door_r = -1;
    for (Cell& c : grid->cells_mutable()) {
        if (c.type != 6) continue;
        for (int dy = -1; dy <= 1 && door_c < 0; ++dy)
            for (int dx = -1; dx <= 1 && door_c < 0; ++dx)
                if (w->movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    door_c = c.fine_col + dx;
                    door_r = c.fine_row + dy;
                }
        if (door_c >= 0) {
            wh = &c;
            break;
        }
    }
    EXPECT(wh != nullptr);
    if (!wh) return;
    wh->biz_stock_liquor = 200;
    wh->biz_stock_stolen = 0;
    wh->biz_stock_cfeit = 0;
    auto& gd = const_cast<GangDef&>(w->gangs()[static_cast<std::size_t>(g)]);
    gd.depot.contracts.clear();
    w->debug_export_week_start(static_cast<std::size_t>(g), wh->fine_col, wh->fine_row);
    w->debug_ledger_flush(static_cast<std::size_t>(g));
    EXPECT_EQ(gd.depot.contracts.size(), std::size_t{1});
    if (gd.depot.contracts.size() != 1) return;
    const SupplyContract item = gd.depot.contracts[0];
    const std::size_t van = item.truck1 - 1;
    auto& tr = const_cast<TrafficSystem&>(w->traffic());
    {
        const goc::core::VehicleMoverState* m = tr.truck_mover(van);
        EXPECT(m != nullptr);
        if (!m) return;
        EXPECT((m->flags54 & 4u) == 0);   // a van is not mounted until the Export takes it
        EXPECT(!m->nodes.empty() && m->nodes.front().kind == 2 && m->nodes.front().word8 == 0);
    }
    const Cell* to = grid->at(item.col, item.row);
    const bool sells = to && to->type == 8;

    auto& ents = const_cast<EntityStore&>(w->entities());
    Entity e;
    e.id = 0xEE7B0000u;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = g;
    e.loyalty = 200;
    e.fine_col = static_cast<std::uint16_t>(door_c);
    e.fine_row = static_cast<std::uint16_t>(door_r);
    e.sub_x = 48;
    e.sub_y = 48;
    ents.add(e);
    w->movement().bind(ents);
    w->orders().bind(ents, /*preserve=*/true);
    const std::size_t hood = ents.size() - 1;
    Order o;
    o.kind = OrderKind::ExportGoods;
    o.dest_col = wh->fine_col;
    o.dest_row = wh->fine_row;
    w->orders().assign(hood, o);

    bool saw_ride = false, mounted_in_ride = false, on_van = true, closed_at_drive = false;
    bool saw_drive = false, wait_popped = false, listed_while_driven = false;
    int van_moves = 0, t = 0;
    for (; t < 20000 && w->orders().queue(hood)->has_current(); ++t) {
        const Entity before = w->entities().all()[van];
        w->debug_run_ticks(1);
        const Entity& v = w->entities().all()[van];
        if (w->driving().riding(hood)) {
            saw_ride = true;
            std::uint32_t car1 = 0;
            const int sub = w->driving().car_goal_sub_state(hood, &car1);
            if (car1 != 0 && car1 != item.truck1) on_van = false;
            if (const auto* m = tr.truck_mover(van)) {
                if ((m->flags54 & 4u) != 0) mounted_in_ride = true;
                if (sub == 2 && (m->nodes.empty() || m->nodes.front().kind != 2 ||
                                 m->nodes.front().word8 != 0))
                    wait_popped = true;
            }
            if (sub == 2 && !saw_drive) {
                saw_drive = true;
                closed_at_drive = true;
                if (v.aux_n != 0xFF)
                    for (std::size_t p = 0; p < v.aux_n && p < v.aux_dir.size(); ++p)
                        if (v.aux_dir[p] != -1) closed_at_drive = false;
            }
            if (sub == 2) {
                if (v.fine_col != before.fine_col || v.fine_row != before.fine_row) ++van_moves;
                for (std::size_t k = 0; k < tr.vehicle_count(); ++k)
                    if (tr.car_entity(k) == van &&
                        std::find(tr.step_order().begin(), tr.step_order().end(),
                                  static_cast<std::uint32_t>(k)) != tr.step_order().end())
                        listed_while_driven = true;
            }
        }
    }
    std::printf("  van %zu (%u,%u)->(%u,%u) sells %d: done after %d ticks, ride %d drive %d, "
                "van cell moves %d\n",
                van, item.from_col, item.from_row, item.col, item.row, sells ? 1 : 0, t,
                saw_ride ? 1 : 0, saw_drive ? 1 : 0, van_moves);
    EXPECT(!w->orders().queue(hood)->has_current());
    EXPECT(saw_ride);
    EXPECT(on_van);
    EXPECT(mounted_in_ride);
    EXPECT(saw_drive);
    EXPECT(closed_at_drive);
    EXPECT(wait_popped);
    EXPECT(!listed_while_driven);
    EXPECT(van_moves > 0);
    EXPECT(!w->driving().riding(hood));
    if (const auto* m = tr.truck_mover(van)) EXPECT((m->flags54 & 4u) == 0);   // ph2 @0x4CB620
    EXPECT_EQ(gd.depot.contracts.size(), std::size_t{1});
    if (gd.depot.contracts.size() != 1) return;
    const SupplyContract& after = gd.depot.contracts[0];
    if (sells) {
        EXPECT(after.released);
        EXPECT(!tr.van_list().empty() && tr.van_list().back() == van);
    } else {
        EXPECT(!after.released);
        EXPECT(after.turned);
    }
    // He got out at the van, which stopped at its +0x12C near the item's `to`.
    const Entity& man = w->entities().all()[hood];
    const int dto = std::max(std::abs(static_cast<int>(man.fine_col) - static_cast<int>(item.col)),
                             std::abs(static_cast<int>(man.fine_row) - static_cast<int>(item.row)));
    std::printf("  man at (%u,%u), %d cells from the item's end\n", man.fine_col, man.fine_row, dto);
    EXPECT(dto <= 12);
}

// 0x4CB340 ph1 with nothing to drive: the tile's items have no live truck. Retail writes +0x54
// through the NULL 0x41FBD0 returns (a crash, OpenGOC GD1); the recode fails the order (CHOICE,
// named in execute_export) and mounts nothing, starting no ride.
GOC_TEST(trucks_export_with_no_truck_starts_no_ride) {
    auto w = trucks_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    int g = 0;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) g = static_cast<int>(i);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = nullptr;
    int door_c = -1, door_r = -1;
    for (Cell& c : grid->cells_mutable()) {
        if (c.type != 6) continue;
        for (int dy = -1; dy <= 1 && door_c < 0; ++dy)
            for (int dx = -1; dx <= 1 && door_c < 0; ++dx)
                if (w->movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    door_c = c.fine_col + dx;
                    door_r = c.fine_row + dy;
                }
        if (door_c >= 0) {
            wh = &c;
            break;
        }
    }
    if (!wh) { EXPECT(false); return; }
    auto& gd = const_cast<GangDef&>(w->gangs()[static_cast<std::size_t>(g)]);
    gd.depot.contracts.clear();
    auto& ents = const_cast<EntityStore&>(w->entities());
    Entity e;
    e.id = 0xEE7B0001u;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = g;
    e.loyalty = 200;
    e.fine_col = static_cast<std::uint16_t>(door_c);
    e.fine_row = static_cast<std::uint16_t>(door_r);
    e.sub_x = 48;
    e.sub_y = 48;
    ents.add(e);
    w->movement().bind(ents);
    w->orders().bind(ents, /*preserve=*/true);
    const std::size_t hood = ents.size() - 1;
    Order o;
    o.kind = OrderKind::ExportGoods;
    o.dest_col = wh->fine_col;
    o.dest_row = wh->fine_row;
    w->orders().assign(hood, o);
    bool rode = false;
    int t = 0;
    for (; t < 3000 && w->orders().queue(hood)->has_current(); ++t) {
        w->debug_run_ticks(1);
        if (order_phase(*w, hood) >= 1 && w->driving().riding(hood)) rode = true;
    }
    EXPECT(!w->orders().queue(hood)->has_current());
    EXPECT(!rode);
}

// The long run ((c)): neither standard soak's gangs make a ledger item, so the
// trucks never run there. Scene1 with AI gang 1 holding a working still (premises 8, topped up each
// week as a producing still would be) and a speakeasy (12): four weeks of the full sim. Each week's
// phase 8 (0x41A1D0 -> 0x41DB30) books items and 0x41FA80 -> 0x618A20 sends their vans; 0x41DFA0 steps
// them to delivery (0x41E140, 0x422100 back to the +0x23C tail). The rule held at every sample: a
// truck of an unreleased item is off +0x23C and on the mover; +0x23C holds no truck and no van twice;
// the trucks are exactly the unreleased items' vans (0x41E260 LABEL_311 frees every item at the
// rollover and sends a still-bound van to limbo, OB-84).
GOC_TEST(trucks_ledger_vans_run_a_four_week_scene1_with_an_ai_still) {
    auto w = trucks_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid() || !w->traffic().retail_mover() || !w->econ_state()) { EXPECT(false); return; }
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);   // the soaks' 10X (gangai_soak_scene1_25wk_war_and_solvency)
    w->debug_run_ticks(1);
    const int g = 1;
    if (w->gangs().size() < 2 || w->gangs()[g].human) { EXPECT(false); return; }
    auto& grid = *const_cast<CityGrid*>(w->grid());
    Cell* still = nullptr;
    Cell* spk = nullptr;
    for (auto& c : grid.cells_mutable())
        if (c.premises && c.premises->owner_gang == g) c.premises->status = 1;
    for (auto& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.is_business()) continue;
        if (c.premises || c.fine_col < 20 || c.fine_row < 20) continue;
        if (!still) still = &c;
        else if (!spk && c.fine_col > still->fine_col + 8) spk = &c;
    }
    if (!still || !spk) { EXPECT(false); return; }
    goc::core::CellPremises a;
    a.ill_type = 8;
    a.owner_gang = static_cast<std::int8_t>(g);
    still->premises = a;
    still->runner_entity = 1;
    goc::core::CellPremises b;
    b.ill_type = 12;
    b.owner_gang = static_cast<std::int8_t>(g);
    spk->premises = b;
    spk->runner_entity = 1;
    auto& gd = const_cast<GangDef&>(w->gangs()[g]);
    auto& tr = const_cast<TrafficSystem&>(w->traffic());
    std::vector<std::uint32_t> trucks_seen;
    int delivered = 0, bad = 0, samples = 0, items_made = 0, lost = 0;
    std::vector<std::uint32_t> prev_live;
    const std::uint32_t wk0 = w->week();
    while (w->week() < wk0 + 4) {
        // The still's run (liquor in hundredths; 30 crates) before each Begin.
        still->premises->liquor = 3000;
        still->premises->status = 0;
        still->order_flags |= 0x100;
        spk->premises->status = 0;
        spk->order_flags |= 0x100;
        const std::uint32_t wk = w->week();
        // The weeks roll by advance() (the Begin's planners and phase 8 run there), as step_week.
        for (int t = 0; t < 30000 && w->week() == wk; ++t) {
            w->advance(0.25);
            ++samples;
            const auto& vl = tr.van_list();
            std::size_t live = 0;
            for (const SupplyContract& sc : gd.depot.contracts) {
                if (sc.released || sc.truck1 == 0) continue;
                ++live;
                const std::uint32_t ti = sc.truck1 - 1;
                if (std::find(trucks_seen.begin(), trucks_seen.end(), ti) == trucks_seen.end())
                    trucks_seen.push_back(ti);
                if (std::find(vl.begin(), vl.end(), ti) != vl.end()) ++bad;
                if (tr.truck_mover(ti) == nullptr) ++bad;
            }
            std::vector<std::uint32_t> sorted = vl;
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) ++bad;
            std::size_t other_live = 0;
            for (std::size_t og = 0; og < w->gangs().size() && og < 4; ++og)
                if (static_cast<int>(og) != g)
                    for (const SupplyContract& sc : w->gangs()[og].depot.contracts)
                        if (!sc.released && sc.truck1 != 0) ++other_live;
            if (tr.truck_count() != live + other_live) ++bad;
            // A van's item ends delivered (0x41DFA0 / 0x41FD70 -> 0x422100: back on +0x23C) or at the
            // rollover (0x41E260 LABEL_311: limbo).
            std::vector<std::uint32_t> now;
            for (const SupplyContract& sc : gd.depot.contracts)
                if (!sc.released && sc.truck1 != 0) now.push_back(sc.truck1 - 1);
            for (const std::uint32_t ti : now)
                if (std::find(prev_live.begin(), prev_live.end(), ti) == prev_live.end()) ++items_made;
            for (const std::uint32_t ti : prev_live)
                if (std::find(now.begin(), now.end(), ti) == now.end()) {
                    if (std::find(vl.begin(), vl.end(), ti) != vl.end()) ++delivered;
                    else ++lost;
                }
            prev_live = now;
        }
    }
    std::printf("  weeks %u..%u: %d items, %zu vans used, %d delivered, %d to limbo, %d samples, "
                "%d rule breaks\n",
                wk0, w->week(), items_made, trucks_seen.size(), delivered, lost, samples, bad);
    EXPECT(items_made >= 3);
    EXPECT(delivered >= 3);
    EXPECT(samples > 100);
    EXPECT_EQ(bad, 0);
}

// reproduced: after the Export the man's +0x154 still names the van, by then a city van on
// +0x23C (0x41FD70 -> 0x422100). His next travel 0x4C5810 boards that slot (no gang list, no
// class test): 0x4C3DD0 case 10 closes its doors (0x6152B0) and calls 0x617010 on it, an unmounted
// city van whose arrival 0x6121F0 does not report to its riders (only a mounted car does).
GOC_TEST(trucks_ob41_a_later_trip_boards_the_city_van_left_in_the_car_slot) {
    auto w = trucks_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid() || !w->traffic().retail_mover()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    int g = 0;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) g = static_cast<int>(i);
    auto& tr = const_cast<TrafficSystem&>(w->traffic());
    auto& ents = const_cast<EntityStore&>(w->entities());
    const std::vector<std::uint32_t> vans = tr.van_list();
    EXPECT(!vans.empty());
    bool boarded = false;
    std::size_t tried = 0;
    for (const std::uint32_t van : vans) {
        if (++tried > 40) break;
        const Entity& v = ents.all()[van];
        if (v.fine_col == 0xFFFF || !w->movement().walkable(v.fine_col, v.fine_row)) continue;
        // A destination well over kDriveDistUnits (1800 = 18 cells) from the van.
        int dc = -1, dr = -1;
        for (int d = 40; d < 80 && dc < 0; d += 4)
            for (int sx : {-1, 1})
                if (w->movement().walkable(v.fine_col + sx * d, v.fine_row)) {
                    dc = v.fine_col + sx * d;
                    dr = v.fine_row;
                    break;
                }
        if (dc < 0) continue;
        Entity e;
        e.id = 0xEE7B0100u + static_cast<std::uint32_t>(tried);
        e.kind = EntityKind::Person;
        e.raw_tag = 28;
        e.source_section = 0xFF;
        e.gang = g;
        e.loyalty = 200;
        e.fine_col = v.fine_col;
        e.fine_row = v.fine_row;
        e.sub_x = 48;
        e.sub_y = 48;
        e.car_slot1 = van + 1;
        ents.add(e);
        w->movement().bind(ents);
        w->orders().bind(ents, /*preserve=*/true);
        const std::size_t man = ents.size() - 1;
        if (!w->driving().maybe_start_journey(ents, man, static_cast<std::uint16_t>(dc),
                                              static_cast<std::uint16_t>(dr), w->movement()))
            continue;
        std::uint32_t car1 = 0;
        int sub = 0;
        for (int t = 0; t < 4000 && sub != 2; ++t) {
            w->debug_run_ticks(1);
            sub = w->driving().car_goal_sub_state(man, &car1);
        }
        EXPECT_EQ(car1, van + 1);
        EXPECT_EQ(sub, 2);                       // the Drive stage: 0x617010 ran on the van
        const auto* m = tr.truck_mover(van);
        EXPECT(m != nullptr);
        if (m) {
            EXPECT((m->flags54 & 4u) == 0);      // a city van is not mounted
            // 0x617010 stores the destination in +0x15C and 0x617090 turns it into +0x12C
            // unless it returns early (a car already on a script / a head of another kind: the
            // ambient van keeps wandering), so either the target is near the destination or the
            // +0x15C still holds it.
            const int dt = std::max(std::abs(static_cast<int>(m->target.col) - dc),
                                    std::abs(static_cast<int>(m->target.row) - dr));
            const int d15 = std::max(std::abs(static_cast<int>(m->dest15C.col) - dc),
                                     std::abs(static_cast<int>(m->dest15C.row) - dr));
            std::printf("  van %u boarded by man %zu: target (%u,%u), +0x15C (%u,%u), dest (%d,%d), "
                        "flags54 %x flags158 %x head %d errand %d\n", van,
                        man, m->target.col, m->target.row, m->dest15C.col, m->dest15C.row, dc, dr,
                        m->flags54, m->flags158, m->nodes.empty() ? -1 : m->nodes.front().kind,
                        m->errand_present ? m->errand_tag : -1);
            EXPECT(dt <= 16 || d15 <= 16);
        }
        EXPECT(ents.all()[van].driver_index1 == man + 1);
        EXPECT(std::find(tr.van_list().begin(), tr.van_list().end(), van) != tr.van_list().end());
        boarded = true;
        break;
    }
    EXPECT(boarded);
}

// 0x501C80 gives the colour lists' members (the lists +0xFC / +0x11C with the
// teams, +0x13C, +0x15C, +0x1BC) the known test alone; only the command has the life test
// (@0x501D8A-@0x501DAE). A man leaves those lists when the weekly purge 0x6DF710 (0x6CFB30 L669 /
// L1338) unlinks and deletes him, so:
//  - a man who died is on his gang's colour list until the weekly;
//  - the weekly (World::purge_dead_members_6DF710, Entity::purged) takes him off;
//  - one who dies after it is listed again, and a dead command is not listed at all.
GOC_TEST(trucks_clipboard_colour_list_keeps_the_dead_until_the_weekly_purge_0x501C80_0x6DF710) {
    rev3::BookRig rig{"trucks_clip_dead"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    World& w = rig.world;
    const int h = rig.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    namespace bk = goc::game::ui::book;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const std::vector<std::size_t> pool = bk::pool_hoods(w);
    EXPECT(pool.size() >= 3);
    if (pool.size() < 3) return;
    const int list = 13 + w.gangs()[static_cast<std::size_t>(h)].colour_index;
    for (const std::size_t i : {pool[0], pool[1], pool[2]})
        all[i].identity_known_mask |= static_cast<std::uint8_t>(1u << h);
    const auto listed = [&](std::size_t i) {
        for (const auto& r : bk::clipboard_people(rig.bx(), list))
            if (r.ent == i) return true;
        return false;
    };
    const std::size_t a = pool[0], b = pool[1], c = pool[2];
    EXPECT(listed(a) && listed(b) && listed(c));
    // They die: the Die writes no gang list, so they stay on it.
    w.debug_kill_person(static_cast<std::uint32_t>(a) + 1, 2);
    w.debug_kill_person(static_cast<std::uint32_t>(b) + 1, 2);
    w.debug_run_ticks(2);
    EXPECT(all[a].died && all[b].died);
    EXPECT(!all[a].purged && !all[b].purged);
    EXPECT(listed(a));
    EXPECT(listed(b));
    EXPECT(listed(c));
    // The save keeps the marks (GOCS v271): dead and listed, then purged.
    const std::string tmp = (std::filesystem::temp_directory_path() / "goc_trucks_purged.sav").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    // The rollover's gang weekly purges them.
    w.debug_run_weekly_crew_morale();
    EXPECT(all[a].purged && all[b].purged);
    EXPECT(!all[c].purged);
    EXPECT(!listed(a));
    EXPECT(!listed(b));
    EXPECT(listed(c));
    const std::string tmp2 = (std::filesystem::temp_directory_path() / "goc_trucks_purged2.sav").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp2));
    // A man who dies after the purge is listed until the next one.
    w.debug_kill_person(static_cast<std::uint32_t>(c) + 1, 2);
    w.debug_run_ticks(2);
    EXPECT(all[c].died && !all[c].purged);
    EXPECT(listed(c));
    EXPECT(!listed(a));
    // The saves round-trip the marks.
    {
        auto w2 = trucks_scene("Scene1");
        if (w2) {
            EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
            const auto& e2 = w2->entities().all();
            EXPECT(e2[a].died && !e2[a].purged);
            EXPECT(e2[b].died && !e2[b].purged);
            auto w3 = trucks_scene("Scene1");
            if (w3) {
                EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp2));
                const auto& e3 = w3->entities().all();
                EXPECT(e3[a].purged && e3[b].purged && !e3[c].purged);
            }
        }
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    std::filesystem::remove(tmp2, ec);
}

// Rest (door point): 0x4C5940 picks the Export man's door (0x403C65 on his own
// Pos, the cursor moving on) when the car goal is made and walks him to its point (0x402F54 -> 0x407068 =
// 0x615140), not to the van's cell or kerb ring; his Board starts when that walk is spent. The door point
// of a parked van is one cell east or west of it (the part's offset at the facing), so the man stands
// there, not on the van's cell, when the Board stage opens.
GOC_TEST(trucks_r23_export_man_walks_to_the_vans_door_point_0x4C5940_0x615140) {
    auto w = trucks_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid() || !w->traffic().retail_mover()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    int g = 0;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) g = static_cast<int>(i);
    auto& tr = const_cast<TrafficSystem&>(w->traffic());
    auto& ents = const_cast<EntityStore&>(w->entities());
    const std::vector<std::uint32_t> vans = tr.van_list();
    EXPECT(!vans.empty());
    bool checked = false;
    std::size_t tried = 0;
    for (const std::uint32_t van : vans) {
        if (++tried > 40) break;
        const Entity& v = ents.all()[van];
        if (v.fine_col == 0xFFFF || !w->movement().walkable(v.fine_col, v.fine_row)) continue;
        if (!w->movement().walkable(v.fine_col + 1, v.fine_row) &&
            !w->movement().walkable(v.fine_col - 1, v.fine_row))
            continue;
        int sc = -1, dc = -1;
        for (int d = 4; d < 12 && sc < 0; ++d)
            for (int sx : {-1, 1})
                if (w->movement().walkable(v.fine_col + sx * d, v.fine_row)) {
                    sc = v.fine_col + sx * d;
                    break;
                }
        for (int d = 40; d < 80 && dc < 0; d += 4)
            for (int sx : {-1, 1})
                if (w->movement().walkable(v.fine_col + sx * d, v.fine_row)) {
                    dc = v.fine_col + sx * d;
                    break;
                }
        if (sc < 0 || dc < 0) continue;
        Entity e;
        e.id = 0xEE7B0200u + static_cast<std::uint32_t>(tried);
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.source_section = 0xFF;
        e.gang = g;
        e.loyalty = 200;
        e.fine_col = static_cast<std::uint16_t>(sc);
        e.fine_row = v.fine_row;
        e.sub_x = 48;
        e.sub_y = 48;
        ents.add(e);
        w->movement().bind(ents);
        w->orders().bind(ents, /*preserve=*/true);
        const std::size_t man = ents.size() - 1;
        if (!w->driving().start_export_ride(ents, man, van, static_cast<std::uint16_t>(dc), v.fine_row,
                                            w->movement()))
            continue;
        int sub = 0;
        std::uint32_t car1 = 0;
        for (int t = 0; t < 4000 && sub != 1; ++t) {
            w->debug_run_ticks(1);
            sub = w->driving().car_goal_sub_state(man, &car1);
        }
        EXPECT_EQ(sub, 1);   // the Board stage opened (the walk is spent)
        const Entity& m = ents.all()[man];
        const int vc = ents.all()[van].fine_col, vr = ents.all()[van].fine_row;
        const bool at_door = std::max(std::abs(m.fine_col - vc), std::abs(m.fine_row - vr)) == 1;   // beside it
        std::printf("  van %u at (%d,%d), man at (%d,%d) when the Board opened\n", van, vc, vr,
                    m.fine_col, m.fine_row);
        EXPECT(at_door);
        checked = true;
        break;
    }
    EXPECT(checked);
}
