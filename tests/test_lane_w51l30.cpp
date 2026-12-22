// L30 (people_ai-19 .. -22): pins (the press orgs' own +0x44 window),
// (the AI think runs gang by gang; GA27's command gate), (the planner's crew
// byte from the Crime.txt manpower row), (the strategic-AI handler residuals) and
// (task 34 walks the details in formation order).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/justice.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using namespace goc::core;

std::optional<std::vector<goc::data::Section>> l30_sections() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<World> l30_scene1() {
    auto secs = l30_sections();
    if (!secs) return std::nullopt;
    World w;
    if (!w.load(*secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(w);
    w.set_ticks_per_week(24000);
    w.set_opponents_ai(0);
    w.scheduler().set_speed_level(4);
    w.police_chief().a = w.police_chief().b;
    return w;
}

std::uint32_t l30_nth(const World& w, int tag, int gang, int nth) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
            all[i].gang == gang && nth-- == 0)
            return static_cast<std::uint32_t>(i) + 1;
    return 0;
}

constexpr std::size_t kG = 2;

void l30_investigated(World& w, std::uint32_t serial, std::uint32_t man1, std::uint32_t officer1,
                      std::uint32_t seq) {
    const Entity& m = w.entities().all()[man1 - 1];
    CrimeEvent c;
    c.serial = serial;
    c.order_type = 0x1A;
    c.owner = 0;
    c.state = CrimeState::Investigating;
    c.gang = m.gang;
    c.col = m.fine_col;
    c.row = m.fine_row;
    c.suspicion = 60;
    c.suspects.push_back(man1);
    c.investigator_index1 = officer1;
    c.detail_seq = seq;
    w.justice().crimes_mutable().push_back(c);
}

}  // namespace

// Each newspaper org carries its own +0x44 byte; 0x6EFCE0 f.139 increments it once per
// org update (window or not), so every live org advances by the same number of heavy updates.
GOC_TEST(w51_231_press_orgs_count_their_own_tick44) {
    auto w = l30_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const auto& orgs = w->reporters().orgs();
    EXPECT(!orgs.empty());
    std::vector<std::uint8_t> before;
    for (const auto& o : orgs) before.push_back(o.tick44);
    for (int i = 0; i < 400; ++i) w->advance(1.0 / 20.0);
    int delta0 = -1;
    for (std::size_t k = 0; k < orgs.size(); ++k) {
        if (orgs[k].gone) continue;
        const int d = static_cast<std::uint8_t>(orgs[k].tick44 - before[k]);
        std::printf("  org %zu: tick44 %u -> %u\n", k, before[k], orgs[k].tick44);
        if (delta0 < 0) delta0 = d;
        EXPECT_EQ(d, delta0);
    }
    EXPECT(delta0 > 0);
}

// The org bytes and the details' formation stamps survive a save.
GOC_TEST(w51_l30_gocs_v167_roundtrip) {
    auto secs = l30_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(w.load(*secs));
    auto& orgs = w.reporters_mutable().orgs_mutable();
    for (std::size_t k = 0; k < orgs.size(); ++k) orgs[k].tick44 = static_cast<std::uint8_t>(37 + 61 * k);
    CrimeEvent c;
    c.serial = 990101;
    c.order_type = 0x1A;
    c.state = CrimeState::Investigating;
    c.investigator_index1 = 7;
    c.detail_seq = 41;
    w.justice().crimes_mutable().push_back(c);
    w.justice().set_detail_clock(52);
    const std::string tmp = goctest::temp_fixture("goc_w51l30_v167");
    EXPECT(save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(w2.load(*secs));
    EXPECT(load_world_state(w2, "Scene1", tmp));
    const auto& o2 = w2.reporters().orgs();
    EXPECT_EQ(o2.size(), orgs.size());
    for (std::size_t k = 0; k < o2.size() && k < orgs.size(); ++k)
        EXPECT_EQ(static_cast<int>(o2[k].tick44), static_cast<int>(orgs[k].tick44));
    bool found = false;
    for (const CrimeEvent& m : w2.justice().crimes())
        if (m.serial == 990101) {
            found = true;
            EXPECT_EQ(m.detail_seq, 41u);
        }
    EXPECT(found);
    EXPECT_EQ(w2.justice().detail_clock(), 52u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x4B2E90 walks the police list +0x158, which 0x576B30 tail-appends in formation
// order. Two details naming g2's men: the docket's first crime got its detail LAST (a later
// stamp). The lawyer's queue books the later-filed crime's officer first.
GOC_TEST(w51_238_detail_order_is_formation_order) {
    auto w = l30_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const std::uint32_t li1 = w->gangs()[kG].attorney_index1;
    const std::uint32_t offA = l30_nth(*w, 17, -1, 0), offB = l30_nth(*w, 17, -1, 1);
    const std::uint32_t manA = l30_nth(*w, 29, static_cast<int>(kG), 0);
    const std::uint32_t manB = l30_nth(*w, 29, static_cast<int>(kG), 1);
    EXPECT(li1 != 0 && offA != 0 && offB != 0 && manA != 0 && manB != 0);
    if (li1 == 0 || offA == 0 || offB == 0 || manA == 0 || manB == 0) return;
    l30_investigated(*w, 990201, manA, offA, 2);   // filed first, formed second
    l30_investigated(*w, 990202, manB, offB, 1);   // filed second, formed first
    w->justice().set_detail_clock(2);
    w->debug_set_gang_cash(kG, 900000);
    w->debug_set_gang_budget(kG, 900000);
    w->debug_run_gang_ai();
    const OrderQueue* q = w->orders().queue(li1 - 1);
    EXPECT(q != nullptr);
    if (!q) return;
    std::vector<std::uint32_t> seen;
    if (q->has_current() && q->current()->kind == OrderKind::BribeOfficial)
        seen.push_back(q->current()->target_index1);
    for (const Order& o : q->pending())
        if (o.kind == OrderKind::BribeOfficial) seen.push_back(o.target_index1);
    std::printf("  bribe order targets:");
    for (const std::uint32_t t : seen) std::printf(" %u", t);
    std::printf("  (B's officer %u, A's officer %u)\n", offB, offA);
    // The lawyer's list refuses a second proposal in the same think (0x4087F1), so the one
    // booked order is the first detail of the formation list: B's.
    EXPECT(!seen.empty());
    if (!seen.empty()) EXPECT_EQ(seen[0], offB);
}

// (GA27, 0x6D6070 @0x6D6142): a gang whose command is falling / dead / burning does no
// think past the takings zero.
GOC_TEST(w51_232_dying_command_skips_the_think) {
    // The think spends and then zeroes the gang's ledger (0x6D6070 f.117-f.126); a gang whose
    // command is dying keeps its budget untouched.
    std::int64_t budget[2] = {0, 0};
    for (int dying = 0; dying <= 1; ++dying) {
        auto w = l30_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->advance(0.0);
        const std::uint32_t boss1 = w->designated_boss_index1(kG);
        EXPECT(boss1 != 0);
        if (boss1 == 0) return;
        if (dying) w->entities_mutable().all_mutable()[boss1 - 1].burning = true;
        w->debug_set_gang_budget(kG, 300000);
        w->debug_run_gang_ai();
        budget[dying] = w->gangs()[kG].ledger.ai_budget;
        std::printf("  dying %d: g2 budget after the think %lld\n", dying,
                    static_cast<long long>(budget[dying]));
    }
    EXPECT(budget[0] != 300000);
    EXPECT_EQ(budget[1], 300000);
}

// A planner order takes the Crime.txt manpower byte of its kind (0x6751F0 f.53). With
// the stock table (manpower 1 in every row) the fallback and the table agree.
GOC_TEST(w51_234_planner_crew_is_the_table_byte) {
    auto w = l30_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    for (int k = 0; k < 61; ++k)
        EXPECT_EQ(static_cast<int>(w->debug_planner_crew(static_cast<OrderKind>(k))), 1);
}
