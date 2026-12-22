// Lane squads r17: the F.B.I. detail's twin 0x583DC0 of r15's arrest squad.
// Anchors: 0x583DC0 case 0 @0x583E37-@0x583E4F (the detail's car +0xB4: 0x617010 to the captive, the detail on
// its rider list 0x406B0E), case 1 (Stop(0, 12000, captive) + vt+0x80 with a car, else the station
// walk, phase 3), case 2 (the captive's car word := +0xB4, 0x40189D), 0x583400 case 6 (code 6, goal
// kind 32 -> phase 2), 0x4F6ED0 (the car made with the detail, +0x54 |= 4).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::RaidSquadPhase;

namespace {

bool s17_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> s17_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int s17_human(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

std::uint32_t s17_i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

Cell* s17_premises(goc::core::World& w, int gang) {
    std::vector<std::pair<int, int>> stacks;
    std::vector<int> counts;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20) continue;
        const std::pair<int, int> key{e.fine_col, e.fine_row};
        const auto it = std::find(stacks.begin(), stacks.end(), key);
        if (it == stacks.end()) {
            stacks.push_back(key);
            counts.push_back(1);
        } else {
            ++counts[static_cast<std::size_t>(it - stacks.begin())];
        }
    }
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (int pass = 0; pass < 2; ++pass)
        for (Cell& c : grid.cells_mutable()) {
            if (!c.is_business() || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.closed_weeks != 0) continue;
            bool near = false;
            for (std::size_t i = 0; i < stacks.size(); ++i) {
                if (counts[i] < 4) continue;
                const int d = std::max(std::abs(stacks[i].first - static_cast<int>(c.fine_col)),
                                       std::abs(stacks[i].second - static_cast<int>(c.fine_row)));
                if (d >= 8 && d <= 24) near = true;
            }
            if (pass == 0 && !near) continue;
            if (!w.install_premises(c.fine_col, c.fine_row, 12, gang, 500)) continue;
            c.premises->status = 0;
            return &c;
        }
    return nullptr;
}

struct S17Rig {
    std::size_t man = 0;
    std::uint32_t officer1 = 0;
    bool ok = false;
};

// t3's rig: a class-28 head of the human gang alone on a raided site; the detail's escort order
// goes to its first live member the tick the raid executes.
S17Rig s17_raid(goc::core::World& w) {
    S17Rig r;
    const int hg = s17_human(w);
    Cell* host = s17_premises(w, hg);
    if (!host) return r;
    w.debug_run_ticks(2);
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = hg;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host->fine_col);
    c.row = static_cast<std::uint16_t>(host->fine_row);
    w.justice().crimes_mutable().push_back(c);
    w.debug_run_police_raids();
    if (w.raid_squads().squads().size() != 1) return r;
    for (int t = 0; t < 12000; ++t) {
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Travel) break;
    }
    const auto& sqs0 = w.raid_squads().squads();
    if (sqs0.empty() || sqs0.front().phase != RaidSquadPhase::Execute) return r;
    const auto& all0 = w.entities().all();
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all0.size() && man == SIZE_MAX; ++i) {
        const Entity& e = all0[i];
        if (e.kind == EntityKind::Person && e.on_map() && e.gang == hg && e.raw_tag != 31 &&
            e.raw_tag >= 28 && !e.arrested)
            man = i;
    }
    if (man == SIZE_MAX) return r;
    auto& all = w.entities_mutable().all_mutable();
    all[man].raw_tag = 28;
    all[man].type_index = 28;
    all[man].weapon = 0;
    all[man].squad.clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang < 0 || i == man) continue;
        if (e.fine_col == host->fine_col && e.fine_row == host->fine_row)
            e.fine_col = static_cast<std::uint16_t>(e.fine_col + 3);
    }
    for (int t = 0; t < 3000; ++t) {
        all[man].fine_col = static_cast<std::uint16_t>(host->fine_col);
        all[man].fine_row = static_cast<std::uint16_t>(host->fine_row);
        w.orders().clear(man);
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) {
            r.man = man;
            r.ok = true;
            break;
        }
    }
    if (!r.ok) return r;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort)
            r.officer1 = s17_i1(i);
    }
    r.ok = r.officer1 != 0;
    return r;
}

}  // namespace

// 0x583DC0 phase 0 sends the detail's car (+0xB4, the one its squad rode) to the captive and case 1
// with it is Stop(0, 12000, captive) every update (@0x5841EF): the officer stands until the car's
// code 6 (0x583400: goal kind 32 -> phase := 2); case 2 (@0x58424D) walks him to the station and
// seats the captive's car word (+0x154, class 28) := the car. Before: the officer walked off at the
// cuff.
GOC_TEST(squads_r17_fbi_detail_waits_for_its_car_583DC0_4F6ED0) {
    if (!s17_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s17_world();
    EXPECT(w.has_value());
    if (!w) return;
    const S17Rig r = s17_raid(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    const auto it = w->fbi_detail_cars().find(r.officer1);
    if (it == w->fbi_detail_cars().end()) {
        std::printf("  (skipped: the squad rode no car)\n");
        return;
    }
    const std::size_t car = it->second - 1;
    const auto& all = w->entities().all();
    const std::uint32_t cap1 = s17_i1(r.man);
    int t_wait = -1, t_go = -1;
    int cc0 = -1, cr0 = -1, cc1 = -1, cr1 = -1;
    for (int t = 0; t < 20000 && t_go < 0; ++t) {
        w->debug_run_ticks(1);
        int cnt = 0;
        std::uint32_t tg = 0;
        const bool stopped = w->orders().stop12_of(r.officer1 - 1, cnt, tg) && tg == cap1;
        if (t_wait < 0 && stopped) {
            t_wait = t;
            cc0 = all[car].fine_col;
            cr0 = all[car].fine_row;
            // 0x5821A0: force the homeward leg outside
            // the 1800-unit box even when this raid is near HQ.
            auto& force = const_cast<goc::data::ScenarioExtras&>(w->scenario_extras()).force;
            force.fbi_hq_col = all[r.man].fine_col < 40 ? 75 : 5;
            force.fbi_hq_row = all[r.man].fine_row < 40 ? 75 : 5;
        }
        if (t_wait >= 0 && t > t_wait && !stopped && w->driving().riding(r.officer1 - 1)) {
            t_go = t;
            cc1 = all[car].fine_col;
            cr1 = all[car].fine_row;
        }
        if (t_wait >= 0 && t_go < 0) EXPECT(!w->movement().goto_active(r.officer1 - 1));
        if (all[r.man].custody) break;
    }
    std::printf("  officer waits from tick %d, walks off at %d; car (%d,%d) -> (%d,%d), captive at "
                "(%d,%d)\n", t_wait, t_go, cc0, cr0, cc1, cr1, all[r.man].fine_col,
                all[r.man].fine_row);
    EXPECT(t_wait >= 0);
    EXPECT(t_go > t_wait);   // the car had to arrive first
    const int d0 = std::max(std::abs(cc0 - all[r.man].fine_col), std::abs(cr0 - all[r.man].fine_row));
    const int d1 = std::max(std::abs(cc1 - all[r.man].fine_col), std::abs(cr1 - all[r.man].fine_row));
    EXPECT(d1 < d0 || d0 <= 3);   // it drove to him
    EXPECT_EQ(all[r.man].car_slot1, it->second);   // case 2's seat
    EXPECT(w->driving().riding(r.man));   // 0x584EF0 copies goal 10 to him
    // The car's list includes that captive. The weekly release
    // must drop his journey before the slot can be reused.
    for (auto& c : w->justice().crimes_mutable())
        if (c.owner == 1) c.state = goc::core::CrimeState::InCourt;
    w->debug_run_justice_weekly();
    EXPECT(!w->driving().riding(r.man));
    EXPECT(!all[r.man].aboard);
    EXPECT_EQ(all[r.man].vehicle_index1, 0u);
}

// 0x583DC0: case 1 without a live officer-car link takes the station walk.
GOC_TEST(squads_r17_fbi_detail_with_no_car_walks_at_once_583DC0_case1) {
    if (!s17_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s17_world();
    EXPECT(w.has_value());
    if (!w) return;
    const S17Rig r = s17_raid(*w);
    if (!r.ok) { std::printf("  (skipped: no rig)\n"); return; }
    // The detail's car is gone (the squad's car note dropped).
    w->fbi_detail_cars_mutable().clear();
    const std::uint32_t cap1 = s17_i1(r.man);
    bool stopped_ever = false;
    for (int t = 0; t < 20000 && !w->entities().all()[r.man].custody; ++t) {
        w->debug_run_ticks(1);
        int cnt = 0;
        std::uint32_t tg = 0;
        if (w->orders().stop12_of(r.officer1 - 1, cnt, tg) && tg == cap1 &&
            !w->entities().all()[r.man].arrested)
            stopped_ever = true;
    }
    EXPECT(!stopped_ever);
    EXPECT(w->entities().all()[r.man].custody);
}

// 0x583DC0 0x4F73D0: a detail with +0xB4 null
// in case 0 first calls for a model-zero car.
GOC_TEST(squads_r17_fbi_detail_without_a_car_issues_a_sedan_4F73D0) {
    if (!s17_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s17_world();
    EXPECT(w.has_value());
    if (!w) return;
    const S17Rig r = s17_raid(*w);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& details = w->justice().fbi().details;
    EXPECT(!details.empty());
    if (details.empty()) return;
    auto& d = details.back();
    const auto van1 = d.car_index1;
    EXPECT(van1 != 0);
    d.car_index1 = 0;
    w->fbi_detail_cars_mutable().clear();
    for (int t = 0; t < 16 && !d.car_index1; ++t) w->debug_run_ticks(1);
    EXPECT(d.car_index1 != 0 && d.car_index1 != van1);
    if (!d.car_index1 || d.car_index1 > w->entities().size()) return;
    const auto& sedan = w->entities().all()[d.car_index1 - 1];
    EXPECT_EQ(static_cast<int>(sedan.raw_tag), 13);
    EXPECT_EQ(static_cast<int>(sedan.sprite_row), 9);
    EXPECT_EQ(static_cast<int>(sedan.type_index), 0);
    const auto it = w->fbi_detail_cars().find(r.officer1);
    EXPECT(it != w->fbi_detail_cars().end() && it->second == d.car_index1);
}

// GOCS v275: the detail's car per officer rides a save; a pre-v275 file keeps none.
GOC_TEST(squads_r17_fbi_detail_car_survives_a_save) {
    if (!s17_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s17_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->fbi_detail_cars_mutable()[7] = 11;
    w->fbi_detail_cars_mutable()[9] = 13;
    const std::string path = goctest::temp_fixture("goc_squads_r17_car");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = s17_world();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->fbi_detail_cars().size(), 2u);
    const auto a = w2->fbi_detail_cars().find(7);
    const auto b = w2->fbi_detail_cars().find(9);
    EXPECT(a != w2->fbi_detail_cars().end() && a->second == 11u);
    EXPECT(b != w2->fbi_detail_cars().end() && b->second == 13u);
    std::error_code ec;
    fs::remove(path, ec);
}
