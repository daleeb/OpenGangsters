// Week-order meeting/rendezvous tests (deep-RE 13 §1.2): check-in roster
// transfers (lone-hood PROMOTION, second-lieutenant DEMOTION with crew
// hand-over), captured-order release to the assembled crew, the crew-size
// order prune feeding the gang failure mask, and the week-order completion
// banking with the local-tolerance cut (Person_WeekOrderComplete 0x4C3AA0).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/move/traffic.h"
#include "core/sim/meetings.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// Park an entity on the nearest walkable cell to (c,r).
bool park_walkable(goc::core::World& w, goc::core::Entity& e, int c, int r) {
    auto& mv = w.movement();
    for (int rad = 0; rad <= 8; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (mv.walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    return true;
                }
            }
    return false;
}

// Stock scenes ship gang HOODS as roster data (sections 6-9), not placed
// entities — synthesize a walkable tag-29 hood for the meeting machine.
std::size_t spawn_hood(goc::core::World& w, int gang) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    goc::core::Entity e;
    e.id = 0xEE000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    if (!park_walkable(w, e, 100, 80)) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

// First active AI gang (the human gang gets no automatic week orders).
int ai_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human)
            return static_cast<int>(g);
    return 0;
}

// Pump ONLY the meeting system (no movement). P2: a leader checks in on his own update
// once his meeting GoTo has gone (0x4C3DD0 mode 2), so the tests end that GoTo (orders.clear)
// where they stage his arrival.
void pump_meetings(goc::core::World& w, int times) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (int i = 0; i < times; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid());
}

}  // namespace

// A SECOND lieutenant arriving at a hosted meeting is demoted to a hood and
// his crew transfers to the host (0x5226D0 kind-28 arm).
GOC_TEST(meetings_second_lieutenant_demoted_crew_handover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());

    // Three units of one AI gang: host lieutenant, rival lieutenant, and a
    // hood in the rival's crew.
    const int g = ai_gang_of(*w);
    const std::size_t host = spawn_hood(*w, g);
    const std::size_t rival = spawn_hood(*w, g);
    const std::size_t hood = spawn_hood(*w, g);
    EXPECT(host != SIZE_MAX && rival != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || rival == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[host].raw_tag = 28;
    all[rival].raw_tag = 28;
    all[hood].crew_leader_index1 = static_cast<std::uint32_t>(rival) + 1;
    all[hood].head_index1 = static_cast<std::uint32_t>(rival) + 1;   // the rival's +0x114
    for (std::size_t u : {rival, hood}) {
        all[u].fine_col = all[host].fine_col;
        all[u].fine_row = all[host].fine_row;
    }

    const auto rival_id = all[rival].id;   // round 18: a re-made record keeps its id (0x5A18C0 L93)
    goc::core::DefaultRng rng(6);
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(host) + 1,
        {static_cast<std::uint32_t>(rival) + 1,
         static_cast<std::uint32_t>(hood) + 1},
        {}, ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    // P2: the host's meeting GoTo has gone: he checks in and hosts. The rival is staged
    // as a class-28 man of this meeting in mode 2 whose GoTo has gone too (0x4C3DD0):
    // he checks in under a host and takes 0x5226D0's case 28.
    w->orders().clear(host);
    pump_meetings(*w, 1);
    EXPECT_EQ(w->meetings().meetings().back().host_index1,
              static_cast<std::uint32_t>(host) + 1);
    all[rival].week_order_mode = goc::core::kModeGoingToMeeting;
    w->orders().clear(rival);
    // 0x5226D0 hands over the old crew before 0x4C4FD0/DA. Only the
    // retired arrival consumes a draw, and the replacement has no current order.
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng draws(6), expected(6);
    w->meetings().tick(ents, w->orders(), w->movement(), gangs, w->grid(), &draws);
    (void)expected.next_u32();
    EXPECT_EQ(draws.next_u32(), expected.next_u32());
    EXPECT(w->orders().queue(rival) && !w->orders().queue(rival)->has_current());
    pump_meetings(*w, 63);

    EXPECT_EQ(all[rival].raw_tag, 29u);   // demoted back to a hood
    EXPECT_EQ(all[rival].id, rival_id);
    EXPECT_EQ(all[rival].head_index1,
              static_cast<std::uint32_t>(host) + 1);
    EXPECT_EQ(all[hood].head_index1,
              static_cast<std::uint32_t>(host) + 1);   // crew handed over
    EXPECT(w->meetings().demotions >= 1);
    std::printf("  demotions=%d handovers=%d\n", w->meetings().demotions,
                w->meetings().handovers);
}

// Orders whose crew requirement exceeds the assembled capacity are pruned
// at the finish (Meeting_Update step 2) and the failure mask learns the
// kind — the skill-targeted recruiting hook (03 §7.2).
GOC_TEST(meetings_crew_prune_feeds_failure_mask) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[h1].raw_tag = 28;   // P1: the muster is a leader's (0x4DC340)
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    goc::core::DefaultRng rng(7);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(h1) + 1;
        c.order.kind = goc::core::OrderKind::Kidnap;   // kind 0x14 = bit 20
        c.order.crew = 5;                              // > capacity (1)
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(h1) + 1, {},
        std::move(captured), ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    w->orders().clear(h1);   // his meeting GoTo has gone: he checks in
    pump_meetings(*w, 64);

    const std::uint32_t mask = gangs[static_cast<std::size_t>(g)].failed_kinds;
    std::printf("  failure mask after prune: 0x%08x (expect bit 0x14)\n", mask);
    EXPECT((mask & (1u << 0x14)) != 0);
    // The pruned order was NOT released.
    const auto* q = w->orders().queue(h1);
    EXPECT(!(q && q->has_current() &&
             q->current()->kind == goc::core::OrderKind::Kidnap));
}

// P2 / P4: the host's +0x114 men leave list A with his check-in (0x5226D0
// @0x522D72-@0x522D98) and count in the capacity (0x522EA0: list A + host+0x120 + 1),
// so a crew-2 order on the host and his seat is kept and released though the seat never walked
// in. A man of the meeting who is not of the host's group stays in list A, and with no watchdog
// the meeting waits for him until he leaves it.
GOC_TEST(meetings_capacity_counts_the_host_group) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t host = spawn_hood(*w, g);
    const std::size_t seat = spawn_hood(*w, g);
    const std::size_t other = spawn_hood(*w, g);
    EXPECT(host != SIZE_MAX && seat != SIZE_MAX && other != SIZE_MAX);
    if (host == SIZE_MAX || seat == SIZE_MAX || other == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[host].raw_tag = 28;
    all[seat].crew_leader_index1 = static_cast<std::uint32_t>(host) + 1;
    all[other].crew_leader_index1 = static_cast<std::uint32_t>(host) + 1;
    // Both men far from the anchor (only the meeting system is pumped: they never arrive).
    park_walkable(*w, all[seat], 30, 20);
    park_walkable(*w, all[other], 30, 24);
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    goc::core::DefaultRng rng(9);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(host) + 1;
        c.order.kind = goc::core::OrderKind::CollectProtection;
        c.order.crew = 2;   // == the host and his seat
        c.order.dest_col = all[host].fine_col;
        c.order.dest_row = all[host].fine_row;
        captured.push_back(c);
        c.unit_index1 = static_cast<std::uint32_t>(seat) + 1;
        c.order.crew = 0;   // seat: the host's +0x114 (0x48FF60 @0x491334)
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(host) + 1,
        {static_cast<std::uint32_t>(seat) + 1, static_cast<std::uint32_t>(other) + 1},
        std::move(captured), ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        EXPECT_EQ(m.host_index1, 0u);   // no host at creation (0x521F90 L64)
        // List A: his men first, then the leader (0x6DA6D0 @0x6DB0F6 / @0x6DB1CE).
        EXPECT_EQ(m.en_route.size(), 3u);
        if (m.en_route.size() == 3) EXPECT_EQ(m.en_route.back(), static_cast<std::uint32_t>(host) + 1);
    }
    w->orders().clear(host);   // his meeting GoTo has gone
    pump_meetings(*w, 200);
    // The other man keeps list A: the meeting stands (no watchdog).
    EXPECT_EQ(w->meetings().meetings().size(), 1u);
    if (w->meetings().meetings().size() == 1) {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        EXPECT_EQ(m.host_index1, static_cast<std::uint32_t>(host) + 1);
        EXPECT_EQ(m.en_route.size(), 1u);
        if (!m.en_route.empty()) EXPECT_EQ(m.en_route.front(), static_cast<std::uint32_t>(other) + 1);
    }
    // He leaves list A (0x522EA0: taken into custody): the meeting finishes.
    all[other].custody = true;
    pump_meetings(*w, 32);
    EXPECT_EQ(w->meetings().meetings().size(), 0u);
    const std::uint32_t mask = gangs[static_cast<std::size_t>(g)].failed_kinds;
    EXPECT_EQ(mask & (1u << 0x07), 0u);   // crew-2 NOT pruned
    const auto* q = w->orders().queue(host);
    const bool released = q && q->has_current() &&
                          q->current()->kind == goc::core::OrderKind::CollectProtection;
    std::printf("  host group release: released=%d mask=0x%08x\n", released ? 1 : 0, mask);
    EXPECT(released);
}

// Week-order completion banks the carried take into the gang treasury +
// weekly income lane. RE-PINNED (was
// meetings_bank_income_with_tolerance_cut, which pinned an ungated
// cell-attitude cut — "street default tolerance 128 = half"): retail
// 0x4C3AA0 cuts only a disgruntled AND underpaid member, so a content hood
// (loyalty 200) banks the WHOLE till.
GOC_TEST(meetings_bank_income_full_take_when_content) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();

    w->orders().clear(h1);
    all[h1].till = 500;
    all[h1].week_order_mode = goc::core::kModeInWeekOrder;
    const std::int64_t cash0 = gangs[static_cast<std::size_t>(g)].cash;
    const std::int64_t lane0 =
        gangs[static_cast<std::size_t>(g)].ledger.legal_income;
    pump_meetings(*w, 4);

    const std::int64_t banked = gangs[static_cast<std::size_t>(g)].cash - cash0;
    std::printf("  banked %lld of 500 (content member: no cut)\n",
                static_cast<long long>(banked));
    // Re-pin: no in-week bank (0x4C3AA0 is the rollover's weekly; the arms moved to
    // bank_posted_till, pinned in test_lane_w51l05 and below). Was banked == 500, till 0.
    EXPECT_EQ(banked, 0);
    EXPECT_EQ(all[h1].till, 500);
    EXPECT_EQ(all[h1].skim_kept, 0);
    // Re-pin (teamsched round 7): the recode's "in week order" completion
    // sweep is gone; a hood's update (0x6F22D0) never reads +0x150, so his mode bits stay (only
    // 0x4C3DD0, the class-28 / 31 vt+0x4C, drops a mode 1 with no meeting, @0x4C4BDB-@0x4C4BF0).
    // Was kModeNormal.
    EXPECT_EQ(static_cast<int>(all[h1].week_order_mode),
              static_cast<int>(goc::core::kModeStreetOrder));
    // Remainder re-pin: the lane follows the HOME cell
    // type (2 illegal / 3-9 legal); a runtime hire has no authored home, so
    // the take banks as cash with no lane (retail home (0,0) = a road).
    EXPECT_EQ(gangs[static_cast<std::size_t>(g)].ledger.legal_income - lane0,
              0);
}

// The 0x4C3AA0 cut gate, arm by arm (@0x4C3C4A..0x4C3D29). The
// member's OWN attitude decides (proxy hostility - fear := 128 - loyalty
// until person channels land), never the cell he stands on:
//  (a) disgruntled (loyalty 0 -> d 128 > 64) AND underpaid (last pay
//      ladder short of full): cut = Resistance (d+256)>>1 = 192 * till >> 8
//      lands in his +0x13C box, the gang banks the rest;
//  (b) disgruntled but PAID: the store is skipped, +0x13C keeps its value
//      (here a 50 remit skim) and THAT comes off the till;
//  (c) content (loyalty 200), underpaid, on a maximally hostile cell:
//      +0x13C = 0, the whole till banks;
//  (d) content with an EMPTY till: the gate still runs and zeroes the box.
GOC_TEST(meetings_bank_cut_flow3_disgruntled_and_underpaid) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = ai_gang_of(*w);
    auto& gd = gangs[static_cast<std::size_t>(g)];
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();

    struct Arm {
        const char* name;
        std::uint8_t loyalty;
        std::uint8_t pay_level;
        std::int32_t till;
        std::int32_t box_before;   // +0x13C going in
        std::int64_t expect_take;
        std::int32_t expect_box;
    };
    const Arm arms[4] = {
        {"disgruntled+underpaid", 0, 1, 500, 0, 500 - 375, 375},
        {"disgruntled+paid (box kept)", 0, 2, 400, 50, 350, 50},
        {"content+underpaid", 200, 0, 300, 77, 300, 0},
        // The gate runs on an EMPTY till too (no early-out in 0x4C3AA0).
        {"content, empty till", 200, 2, 0, 9, 0, 0},
    };
    for (const Arm& a : arms) {
        auto& p = all[h1];
        w->orders().clear(h1);
        p.loyalty = a.loyalty;
        // Remainder re-pin: d = his own hostility[g] - fear[g] (the
        // pair), no longer 128 - loyalty — the arm's loyalty maps to
        // the same d (0 -> 128, 200 -> -72).
        {
            const int d = 128 - static_cast<int>(a.loyalty);
            const auto gi = static_cast<std::size_t>(g);
            p.attitude_fear[gi] = 127;
            p.attitude_hostility[gi] = static_cast<std::uint8_t>(127 + d);
        }
        p.till = a.till;
        p.skim_kept = a.box_before;
        p.week_order_mode = goc::core::kModeInWeekOrder;
        gd.ledger.pay_level = a.pay_level;
        // Re-pin: underpaid is the member's own
        // +0x7E < +0x9A, not the gang pay ladder — the arm's short ladder
        // becomes a demand one dollar over his wage.
        p.wage_demand = static_cast<std::uint16_t>(
            a.pay_level < 2 ? p.paid_wage() + 1 : 0);
        if (auto* c = const_cast<goc::core::CityGrid*>(w->grid())
                          ->at_mutable(p.fine_col, p.fine_row)) {
            // The old port's input: irrelevant now.
            c->occ_hostility[static_cast<std::size_t>(g)] = 255;
            c->occ_fear[static_cast<std::size_t>(g)] = 0;
        }
        const std::int64_t cash0 = gd.cash;
        const std::int64_t lane0 = gd.ledger.legal_income;
        pump_meetings(*w, 4);
        // The completion sweep banks nothing (0x4C3AA0's callers are the rollover's
        // weeklies); the rule is gang_finance's bank_posted_till, which the remit runs.
        EXPECT_EQ(gd.cash - cash0, 0);
        EXPECT_EQ(p.till, a.till);
        EXPECT_EQ(static_cast<int>(p.week_order_mode),   // round 7: a hood keeps it (0x6F22D0)
                  static_cast<int>(goc::core::kModeStreetOrder));
        const std::int64_t take = goc::core::bank_posted_till(
            p, static_cast<std::uint32_t>(h1) + 1, gd, w->grid());
        EXPECT_EQ(gd.cash - cash0, take);
        std::printf("  %s: banked %lld of %d, box %d\n", a.name,
                    static_cast<long long>(take), a.till, p.skim_kept);
        EXPECT_EQ(take, a.expect_take);
        EXPECT_EQ(gd.ledger.legal_income - lane0, 0);   // homeless: no lane
        EXPECT_EQ(p.skim_kept, a.expect_box);
        EXPECT_EQ(p.till, 0);
        EXPECT_EQ(static_cast<int>(p.week_order_mode),   // round 7: a hood keeps it (0x6F22D0)
                  static_cast<int>(goc::core::kModeStreetOrder));
    }
}
