// Lane TEAMSCHED round 21 (2026-12-17): the street Stop's 0x100 back-off arm (0x70D680 @0x70D8A6-
// @0x70D903 builds the copy with +8 |= 2 | 0x10 | 0x100; the leader's GoTo exec 0x4CB870
// runs the phase-0 back-off arm instead of walking the copy's place) - -TEAMSCHED r21.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <vector>

#include "core/entity/crew_list.h"
#include "core/entity/entity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/sim_commands.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderQueue;
using goc::core::World;

namespace {

bool ts21_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

}  // namespace

// 0x70D680's copy carries flag 0x100 on a kind-0 order. The leader's exec (0x4CB870 phase 0, the
// 0x100 arm @0x4CB8B8-@0x4CB9F6) does not walk the copy's place (the corner spot 0x6DA6D0 snapped
// it to): it picks the point 15 cells off his own cell (toward his gang's +0x2D0 when 1440+
// units away, else a random heading) and walks that; retail then writes that point over the
// order's +0x14 (@0x4CBA4E).
GOC_TEST(teamsched21_street_stop_leader_backs_off_instead_of_walking_the_corner_spot) {
    World w;
    if (!ts21_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    w.reanchor_systems();
    const auto& call = w.entities().all();
    // the gang-0 lieutenant of a box team and two of his hoods
    std::uint32_t team1 = 0;
    std::vector<std::uint32_t> men;
    for (std::size_t i = 0; i < call.size() && men.empty(); ++i) {
        const Entity& e = call[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.raw_tag != 29 ||
            !e.on_map())
            continue;
        const std::uint32_t h1 = goc::core::box_head_of(call, i1);
        if (h1 == 0 || h1 == i1) continue;
        team1 = h1;
        men.push_back(i1);
    }
    for (std::size_t i = 0; i < call.size() && !men.empty() && men.size() < 2; ++i) {
        const Entity& e = call[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && e.on_map() &&
            i1 != men.front())
            men.push_back(i1);
    }
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2 || team1 == 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    for (const std::uint32_t m1 : men) {
        all[m1 - 1].gang = 0;
        all[m1 - 1].crew_leader_index1 = team1;
        all[m1 - 1].raw_tag = 29;
        all[m1 - 1].type_index = 29;
        all[m1 - 1].head_index1 = team1;
    }
    w.meetings().purge_week();
    for (const std::uint32_t m1 : {team1, men[0], men[1]}) w.orders().clear(m1 - 1);
    goc::game::SimCommands sc(w);
    goc::game::StreetStopCmd c;
    c.men = {men[0] - 1, men[1] - 1};
    EXPECT(sc.street_stop(c).ok);
    const std::uint32_t hi1 = std::max(men[0], men[1]);
    const OrderQueue* hq = w.orders().queue(hi1 - 1);
    EXPECT(hq && hq->has_current());
    if (!hq || !hq->has_current()) return;
    const Order& o0 = *hq->current();
    EXPECT(o0.kind == OrderKind::GoTo);
    EXPECT((o0.flags & goc::core::kOrderFleeHost) != 0);   // 0x100 on the copy
    const int cornerc = o0.dest_col, cornerr = o0.dest_row;
    const int c0 = all[hi1 - 1].fine_col, r0 = all[hi1 - 1].fine_row;
    // The street dispatch's leader holds on 0x4E2240's Stop(1, 0) until his vt+0xD0 gate (0x4C5F70)
    // holds, i.e. his +0x114 man has gathered (0x4C3DD0 case 1); then his GoTo exec runs.
    int ran = 0;
    for (; ran < 4000; ++ran) {
        w.debug_run_ticks(1);
        const OrderQueue* dq = w.orders().queue(hi1 - 1);
        const Order* dc0 = dq ? dq->current() : nullptr;
        if (!dc0 || dc0->door_col != 0xFFFF) break;
    }
    const OrderQueue* q = w.orders().queue(hi1 - 1);
    const Order* cur = q ? q->current() : nullptr;
    EXPECT(cur != nullptr);   // the order is still his (the arm walks a point, it does not end it)
    if (!cur) return;
    EXPECT(cur->door_col != 0xFFFF && cur->door_col != 0xFFFE);   // the back-off point
    const int dc = std::abs(static_cast<int>(cur->door_col) - c0);
    const int dr = std::abs(static_cast<int>(cur->door_row) - r0);
    EXPECT(std::max(dc, dr) <= 20);   // 15 cells off, plus the few cells he moved while gathering
    EXPECT(!(cur->door_col == cornerc && cur->door_row == cornerr));
    std::printf("  leader #%u at (%d, %d) after %d ticks: corner (%d, %d), back-off (%d, %d)\n",
                hi1 - 1, c0, r0, ran, cornerc, cornerr, cur->door_col, cur->door_row);
}

// 0x4D82A0 / 0x4D8340: a saved class-28 / 31 person writes the car slot +0x154 after his +0x114 men: a
// u32 flag, then the car's id (+0x80) when the flag is 1. The reader used to take the flag dword as the
// +0x140 list's count (right only for 0) and desynced on a team with a car; no retail save here has one
// (Week 7 / Week 8 / Tutorial 1 / 3: 577 teams, every flag 0), so Tutorial 1's section 15 is patched at
// the first team's flag (offset 129765, id 2672, a class-28 record).
GOC_TEST(teamsched21_rd_team_reads_the_saved_car_slot) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Tutorials" / "Tutorial1.dat", std::ios::binary);
    if (!f) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s15 = nullptr;
    for (const auto& sc : secs)
        if (sc.id == 15) s15 = &sc;
    EXPECT(s15 != nullptr);
    if (!s15) return;
    constexpr std::size_t kFlag = 129765;
    EXPECT(s15->data.size() > kFlag + 8);
    if (s15->data.size() <= kFlag + 8) return;
    const goc::data::Section15 base = goc::data::parse_section15(s15->data, true);
    EXPECT(base.ok);
    for (const auto& r : base.records) EXPECT_EQ(r.car_id, 0u);   // every saved flag is 0
    // the flag dword is 0 there; make it 1 and insert the car id after it
    EXPECT_EQ(static_cast<int>(s15->data[kFlag]) | s15->data[kFlag + 1] | s15->data[kFlag + 2] |
                  s15->data[kFlag + 3],
              0);
    goc::data::Bytes patched(s15->data.begin(), s15->data.begin() + kFlag);
    for (const std::uint8_t b : std::initializer_list<std::uint8_t>{1, 0, 0, 0, 0x78, 0x56, 0x34, 0x12}) patched.push_back(b);
    patched.insert(patched.end(), s15->data.begin() + kFlag + 4, s15->data.end());
    const goc::data::Section15 pr = goc::data::parse_section15(patched, true);
    EXPECT(pr.ok);   // the walk stays in step with the 4 inserted bytes
    EXPECT_EQ(pr.records.size(), base.records.size());
    int with_car = 0;
    for (const auto& r : pr.records)
        if (r.car_id != 0) {
            ++with_car;
            EXPECT_EQ(r.car_id, 0x12345678u);
            EXPECT_EQ(r.id, 2672u);
        }
    EXPECT_EQ(with_car, 1);
}
