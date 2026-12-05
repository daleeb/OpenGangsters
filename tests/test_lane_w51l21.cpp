// The prisoner record's weekly tick and 0x4A7A10 test (L21).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    auto decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}
struct Rig {
    std::size_t human = 0;
    std::uint32_t captor1 = 0, captive1 = 0;
    bool ok = false;
};
// A held record: a human tag-28 captor, a rival tag-29 captive, neutral attitudes, loyalty L.
Rig stage(goc::core::World& w, int loyalty) {
    Rig r;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) r.human = g;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (!r.captor1 && e.gang == static_cast<int>(r.human) && e.raw_tag == 28 &&
            goc::core::on_gang_lists(e, static_cast<int>(r.human)))
            r.captor1 = static_cast<std::uint32_t>(i) + 1;
        // A registered captive: 0x4D45B0 builds the record for tags 26 / 27 / 28 / 31 only
        // (@0x4D578C / @0x4D5A1D, table @0x4D5785; a hood, tag 29, gets none).
        if (!r.captive1 && e.gang >= 0 && e.gang != static_cast<int>(r.human) && e.raw_tag == 28)
            r.captive1 = static_cast<std::uint32_t>(i) + 1;
    }
    if (!r.captor1 || !r.captive1) return r;
    auto& cap = all[r.captive1 - 1];
    for (int g = 0; g < 4; ++g) {
        cap.attitude_hostility[g] = 128;
        cap.attitude_fear[g] = 128;
    }
    cap.loyalty = static_cast<std::uint8_t>(loyalty);
    goc::core::Abduction ab;
    ab.captor_index1 = r.captor1;
    ab.captive_index1 = r.captive1;
    ab.held = true;
    ab.progress = 5;
    w.orders().abductions_mutable().push_back(ab);
    r.ok = true;
    return r;
}
}  // namespace

GOC_TEST(w51_149_weekly_tick_adds_eight_loyalty_and_clears_the_latch) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 100);
    EXPECT(r.ok);
    if (!r.ok) return;
    w->orders().abductions_mutable()[0].checked_this_week = true;
    w->debug_run_weekly_knowledge();
    const auto& ab = w->orders().abductions()[0];
    EXPECT_EQ(static_cast<int>(w->entities().all()[r.captive1 - 1].loyalty), 108);
    EXPECT_EQ(static_cast<int>(ab.progress), 4);
    EXPECT_EQ(static_cast<int>(ab.weeks_held), 1);
    EXPECT(ab.checked_this_week);   // the test ran after the clear: set at f.76
}

GOC_TEST(w51_149_interrogators_are_listed_field_classes_and_resistance_terms) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 0);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& all = w->entities_mutable().all_mutable();
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.gang == static_cast<int>(r.human))
            e.intimidation = (e.raw_tag == 31 || e.raw_tag == 26 || e.raw_tag == 27) ? 255 : 0;
    // best 0: own 128 <= hold 128 + 8/4 -> no talk, whatever the command / specialists hold.
    w->debug_run_weekly_knowledge();
    EXPECT(!w->orders().abductions()[0].talked);
    EXPECT(w->orders().abductions()[0].checked_this_week);
    // best 5 over a listed field man; loyalty is 16 after the second tick (q 4): 5 + 128 > 128 + 4.
    all[r.captor1 - 1].intimidation = 5;
    w->debug_run_weekly_knowledge();
    EXPECT(w->orders().abductions()[0].talked);
}

GOC_TEST(w51_149_latch_blocks_the_second_test) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 0);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& all = w->entities_mutable().all_mutable();
    all[r.captor1 - 1].intimidation = 255;
    w->orders().abductions_mutable()[0].checked_this_week = true;
    EXPECT(!w->prisoner_evaluate(w->orders().abductions_mutable()[0], static_cast<int>(r.human)));
    EXPECT(!w->orders().abductions()[0].talked);
    w->orders().abductions_mutable()[0].checked_this_week = false;
    EXPECT(w->prisoner_evaluate(w->orders().abductions_mutable()[0], static_cast<int>(r.human)));
}

GOC_TEST(w51_150_closed_records_tick_and_a_dead_captive_record_is_dropped) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 100);
    EXPECT(r.ok);
    if (!r.ok) return;
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerRelease, r.human));
    w->debug_run_weekly_knowledge();
    EXPECT_EQ(w->orders().abductions().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].status), 1);
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].weeks_held), 1);
    EXPECT_EQ(static_cast<int>(w->entities().all()[r.captive1 - 1].loyalty), 108);
    w->entities_mutable().all_mutable()[r.captive1 - 1].alive = false;   // a Die
    w->debug_run_weekly_knowledge();
    EXPECT(w->orders().abductions().empty());
}

GOC_TEST(w51_150_killed_record_ticks_without_the_sixteen) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 100);
    EXPECT(r.ok);
    if (!r.ok) return;
    const int vg = w->entities().all()[r.captive1 - 1].gang;
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerKill, r.human));
    const int before = w->gangs()[static_cast<std::size_t>(vg)].hostility[r.human];
    w->debug_run_weekly_knowledge();
    EXPECT_EQ(w->orders().abductions().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].weeks_held), 1);
    EXPECT_EQ(static_cast<int>(w->gangs()[static_cast<std::size_t>(vg)].hostility[r.human]), before);
}
GOC_TEST(w51_156_captive_kill_walk_is_on_gang_lists) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Rig r = stage(*w, 100);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& all = w->entities_mutable().all_mutable();
    const int vg = all[r.captive1 - 1].gang;
    std::size_t paid0 = SIZE_MAX, unlisted = SIZE_MAX, boss = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang != vg ||
            i + 1 == r.captive1)
            continue;
        if (e.raw_tag == 31) { boss = i; continue; }
        if (!goc::core::on_gang_lists(e, vg)) continue;
        if (paid0 == SIZE_MAX) paid0 = i;
        else if (unlisted == SIZE_MAX) unlisted = i;
    }
    EXPECT(paid0 != SIZE_MAX && unlisted != SIZE_MAX);
    if (paid0 == SIZE_MAX || unlisted == SIZE_MAX) return;
    all[paid0].wage = 0;
    all[unlisted].no_employer = true;
    all[unlisted].wage = 250;
    const std::size_t h = r.human;
    for (auto idx : {paid0, unlisted}) all[idx].attitude_hostility[h] = 100;
    int boss_before = boss != SIZE_MAX ? all[boss].attitude_hostility[h] : 0;
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerKill, r.human));
    EXPECT_EQ(static_cast<int>(all[paid0].attitude_hostility[h]), 164);
    EXPECT_EQ(static_cast<int>(all[unlisted].attitude_hostility[h]), 100);
    if (boss != SIZE_MAX) EXPECT_EQ(static_cast<int>(all[boss].attitude_hostility[h]), boss_before);
}
// ---- the class baselines of the +0x20 drift (0x5A40E0) ----------------------------
namespace {
std::size_t add_person(goc::core::World& w, int tag, int gang, int h, int f) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.alive = true;
    e.raw_tag = static_cast<std::uint8_t>(tag);
    e.gang = gang;
    e.fine_col = 3;
    e.fine_row = 3;
    for (int g = 0; g < 4; ++g) {
        e.attitude_hostility[g] = static_cast<std::uint8_t>(h);
        e.attitude_fear[g] = static_cast<std::uint8_t>(f);
        e.attitude_crime[g] = 0;
    }
    w.entities_mutable().add(e);
    return w.entities().all().size() - 1;
}
}  // namespace

GOC_TEST(w51_155_class_baselines_and_call_counts) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t cop = add_person(*w, 17, -1, 50, 100);
    const std::size_t squad = add_person(*w, 18, -1, 50, 100);
    const std::size_t agent = add_person(*w, 19, -1, 50, 100);
    const std::size_t detail = add_person(*w, 20, -1, 50, 100);
    const std::size_t judge = add_person(*w, 21, -1, 50, 100);
    const std::size_t da = add_person(*w, 22, -1, 50, 100);
    w->debug_run_weekly_entity_sweep();
    const auto& all = w->entities().all();
    EXPECT_EQ(static_cast<int>(all[cop].attitude_crime[0]), 150 / 4);      // C[71] 200 + 50 - 100
    EXPECT_EQ(static_cast<int>(all[squad].attitude_crime[0]), 200 / 4);    // 50 - 100 - 6 = 200 (u8)
    EXPECT_EQ(static_cast<int>(all[agent].attitude_crime[0]), 200 / 4);    // C[75] 250 + 50 - 100
    EXPECT_EQ(static_cast<int>(all[detail].attitude_crime[0]), 50 + (200 - 50) / 4);   // two steps
    EXPECT_EQ(static_cast<int>(all[judge].attitude_crime[0]), 0);
    EXPECT_EQ(static_cast<int>(all[da].attitude_crime[0]), 0);
    w->debug_run_weekly_entity_sweep();
    EXPECT_EQ(static_cast<int>(all[cop].attitude_crime[0]), 37 + (150 - 37) / 4);
}

GOC_TEST(w51_155_employed_specialists_do_not_drift_and_free_ones_do) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t employed = add_person(*w, 29, 0, 50, 100);
    const std::size_t free_hood = add_person(*w, 29, -1, 50, 100);
    const std::size_t free_acct = add_person(*w, 26, -1, 50, 100);
    const std::size_t free_lt = add_person(*w, 31, -1, 50, 100);   // no list: 28 / 31 stand
    const std::size_t priest = add_person(*w, 24, -1, 128, 128);
    w->entities_mutable().all_mutable()[priest].kind = goc::core::EntityKind::Building;
    const int hood_base = w->drift_baseline(w->entities().all()[free_hood], 1, 0);
    const int acct_base = w->drift_baseline(w->entities().all()[free_acct], 1, 0);
    const int off = (hood_base - ((100 + 50 - 100) & 0xFF));   // 0 or 20: his block's turf
    EXPECT(off == 0 || off == 20);
    EXPECT_EQ(acct_base, (100 + 50 - 100 + off) & 0xFF);
    w->debug_run_weekly_entity_sweep();
    const auto& all = w->entities().all();
    EXPECT_EQ(static_cast<int>(all[employed].attitude_crime[0]), 0);
    EXPECT_EQ(static_cast<int>(all[free_lt].attitude_crime[0]), 0);
    EXPECT_EQ(static_cast<int>(all[free_hood].attitude_crime[0]), hood_base / 4);
    EXPECT_EQ(static_cast<int>(all[free_acct].attitude_crime[0]), acct_base / 4);
    EXPECT_EQ(static_cast<int>(all[priest].attitude_crime[0]), ((200 + off) & 0xFF) / 4);   // C[87]
}
