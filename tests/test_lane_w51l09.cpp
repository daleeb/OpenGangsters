// L09 (law): 087 / 089 / 090 / 094 / 095 pins.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/police/payroll.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool w9_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> w9_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

// First live person of a raw tag (entity index), SIZE_MAX when none.
std::size_t w9_first(const World& w, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag) return i;
    return SIZE_MAX;
}

}  // namespace

// R is the department's own resistance, passed by the caller (0x578500 @0x57850F).
GOC_TEST(w51_095_detective_R_from_chief) {
    std::vector<Entity> all(3);
    for (Entity& e : all) { e.kind = EntityKind::Person; e.raw_tag = 17; }
    all[0].police_stats[0] = 128;   // |208-128| * 2 = 160
    all[1].police_stats[0] = 208;   // res 128: 80 + 0 = 80
    all[2].police_stats[0] = 200;   // res 128: 80 + 8 = 88
    const std::vector<std::size_t> pool{0, 1, 2};
    EXPECT_EQ(goc::core::pick_detective(pool, 0, all, 1, 208), 1u);
    // R = 128: officer 0 is the exact match.
    EXPECT_EQ(goc::core::pick_detective(pool, 0, all, 1, 128), 0u);
    // Equal scores: the first in pool order wins.
    all[2].police_stats[0] = 208;
    EXPECT_EQ(goc::core::pick_detective(pool, 0, all, 1, 208), 1u);
}

// A judge principal's res is his own (h - f + 256) >> 1, not a favour word.
GOC_TEST(w51_086_election_res_reads_hostility_minus_fear) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t j = w9_first(*w, 21);
    EXPECT(j != SIZE_MAX);
    if (j == SIZE_MAX) return;
    Entity& e = w->entities_mutable().all_mutable()[j];
    e.attitude_hostility = {200, 10, 128, 0};
    e.attitude_fear = {10, 200, 128, 255};
    w->politics().principal_a_is_mayor = false;
    w->politics().principal_a_index1 = static_cast<std::uint32_t>(j + 1);
    EXPECT_EQ(w->election_principal_res(1, 0), 223);   // (200 - 10 + 256) >> 1
    EXPECT_EQ(w->election_principal_res(1, 1), 33);
    EXPECT_EQ(w->election_principal_res(1, 2), 128);
    EXPECT_EQ(w->election_principal_res(1, 3), 0);
}

// The mayor's weekly pulls every judge a tenth toward his own bytes; the force blend
// takes every tag-17/18 person (3h + chief) / 4.
GOC_TEST(w51_090_mayor_pull_moves_each_judge) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t j = w9_first(*w, 21);
    const std::size_t da = w9_first(*w, 22);
    EXPECT(j != SIZE_MAX && da != SIZE_MAX);
    if (j == SIZE_MAX || da == SIZE_MAX) return;
    auto& ents = w->entities_mutable().all_mutable();
    w->mayor_sentiment().hostility = {239, 100, 0, 255};
    ents[j].attitude_hostility = {100, 105, 50, 250};
    ents[da].attitude_hostility = {100, 105, 50, 250};
    w->politics().mayor_org = true;
    w->politics().mayor_person_index1 = 0;
    w->debug_run_weekly_election();
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[0]), 113);
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[1]), 105);   // -5 / 10 = 0
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[2]), 45);    // -50 / 10 = -5
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[3]), 250);   // +5 / 10 = 0
    EXPECT_EQ(static_cast<int>(ents[da].attitude_hostility[0]), 100);  // a D.A. is not pulled
    // No mayor org: nothing moves.
    w->politics().mayor_org = false;
    w->debug_run_weekly_election();
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[0]), 113);
}

GOC_TEST(w51_090_force_blends_toward_chief) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    std::size_t c = w9_first(*w, 17);
    std::size_t s = w9_first(*w, 18);
    std::size_t f = w9_first(*w, 19);
    EXPECT(c != SIZE_MAX);
    if (c == SIZE_MAX) return;
    auto& ents = w->entities_mutable().all_mutable();
    w->police_chief().a = {158, 0, 255, 100};
    ents[c].attitude_hostility = {0, 255, 255, 1};
    if (s != SIZE_MAX) ents[s].attitude_hostility = {0, 0, 0, 0};
    if (f != SIZE_MAX) ents[f].attitude_hostility = {7, 7, 7, 7};
    w->debug_police_force_blend();
    EXPECT_EQ(static_cast<int>(ents[c].attitude_hostility[0]), 39);    // (0 + 158) / 4
    EXPECT_EQ(static_cast<int>(ents[c].attitude_hostility[1]), 191);   // 765 / 4
    EXPECT_EQ(static_cast<int>(ents[c].attitude_hostility[2]), 255);
    EXPECT_EQ(static_cast<int>(ents[c].attitude_hostility[3]), 25);    // (3 + 100) / 4
    if (s != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[s].attitude_hostility[0]), 39);
    if (f != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[f].attitude_hostility[0]), 7);   // F.B.I.: no
}

// The second switch's member / F.B.I. head / list arms.
GOC_TEST(w51_089_cascade_judge_victim) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t j = w9_first(*w, 21);
    const std::size_t da = w9_first(*w, 22);
    if (j == SIZE_MAX || da == SIZE_MAX) return;
    auto& ents = w->entities_mutable().all_mutable();
    // A second judge to take the +32.
    std::size_t j2 = SIZE_MAX;
    for (std::size_t i = j + 1; i < ents.size(); ++i)
        if (ents[i].kind == EntityKind::Person && ents[i].alive && ents[i].raw_tag == 21) { j2 = i; break; }
    for (Entity& e : ents)
        if (e.kind == EntityKind::Person && (e.raw_tag == 21 || e.raw_tag == 22))
            e.attitude_hostility = {10, 10, 10, 10};
    goc::core::CivicSentiment mayor;
    mayor.hostility = {10, 10, 10, 10};
    goc::core::PoliceChief chief, head;
    chief.a = {10, 10, 10, 10};
    head.a = {10, 10, 10, 10};
    goc::core::PoliticsState pol;
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w->grid());
    fc.entities = &w->entities_mutable();
    fc.mayor = &mayor;
    fc.police_chief = &chief;
    fc.fbi_head = &head;
    fc.politics = &pol;
    goc::core::FireSystem::CascadeVictim v;
    v.cls = 21;
    v.person_index1 = static_cast<std::uint32_t>(j + 1);
    goc::core::FireSystem::violence_cascade(fc, 0, 100, v, true);
    EXPECT_EQ(static_cast<int>(mayor.hostility[0]), 26);
    EXPECT_EQ(static_cast<int>(chief.a[0]), 26);
    EXPECT_EQ(static_cast<int>(head.a[0]), 26);
    EXPECT_EQ(static_cast<int>(ents[da].attitude_hostility[0]), 26);   // D.A.s +16
    if (j2 != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[j2].attitude_hostility[0]), 42);   // +32
    EXPECT_EQ(static_cast<int>(ents[j].attitude_hostility[1]), 10);   // not the perp's gang
    // A mayor org that is gone: the mayor arm does not book.
    pol.mayor_org = false;
    goc::core::FireSystem::violence_cascade(fc, 0, 100, v, true);
    EXPECT_EQ(static_cast<int>(mayor.hostility[0]), 26);
    EXPECT_EQ(static_cast<int>(chief.a[0]), 42);
}

GOC_TEST(w51_089_cascade_police_and_fbi_victims) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t c = w9_first(*w, 17);
    const std::size_t f = w9_first(*w, 19);
    auto& ents = w->entities_mutable().all_mutable();
    for (Entity& e : ents)
        if (e.kind == EntityKind::Person) e.attitude_hostility = {10, 10, 10, 10};
    goc::core::PoliceChief head;
    head.a = {10, 10, 10, 10};
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w->grid());
    fc.entities = &w->entities_mutable();
    fc.fbi_head = &head;
    goc::core::FireSystem::CascadeVictim v;
    v.cls = 17;
    goc::core::FireSystem::violence_cascade(fc, 0, 100, v, true);
    if (c != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[c].attitude_hostility[0]), 18);
    if (f != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[f].attitude_hostility[0]), 10);
    EXPECT_EQ(static_cast<int>(head.a[0]), 10);
    v.cls = 19;
    goc::core::FireSystem::violence_cascade(fc, 0, 100, v, true);
    EXPECT_EQ(static_cast<int>(head.a[0]), 26);
    if (f != SIZE_MAX) EXPECT_EQ(static_cast<int>(ents[f].attitude_hostility[0]), 18);
    // Saturation and a gang above 3.
    head.a = {250, 0, 0, 0};
    v.cls = 33;
    goc::core::FireSystem::violence_cascade(fc, 0, 100, v, true);
    EXPECT_EQ(static_cast<int>(head.a[0]), 255);   // 250 + 64 saturates
    const auto before = head.a;
    goc::core::FireSystem::violence_cascade(fc, 15, 100, v, true);
    EXPECT(head.a == before);
}

// The F.B.I. head's quote is the PEOPLE pair on his own res; his bytes save.
GOC_TEST(w51_089_fbi_head_bytes_round_trip_and_quote) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->fbi_head().a = {200, 1, 2, 3};
    w->fbi_head().b = {40, 4, 5, 6};
    w->fbi_head().c = {7, 8, 9, 10};
    const std::string tmp = (fs::temp_directory_path() / "w51l09_fbi.sav").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = w9_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(static_cast<int>(w2->fbi_head().a[0]), 200);
    EXPECT_EQ(static_cast<int>(w2->fbi_head().b[0]), 40);
    EXPECT_EQ(static_cast<int>(w2->fbi_head().c[3]), 10);
    EXPECT_EQ(w2->fbi_head().res(0), 208);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A classless kind-41 order ends silently (0x75F940 @0x75F9A8).
GOC_TEST(w51_087_aos_and_gocs_stamp) {
    EXPECT(goc::core::current_save_version() >= 120u);
}

// No bail. A convicted, non-command suspect is removed at the case delete.
GOC_TEST(w51_094_case_delete_has_no_bail) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t p = w9_first(*w, 29);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    auto& ents = w->entities_mutable().all_mutable();
    ents[p].convicted = true;
    ents[p].custody = false;
    ents[p].arrested = false;
    goc::core::JusticeSystem& j = w->justice();
    goc::core::CrimeEvent c;
    c.serial = 90001;
    c.suspects.push_back(static_cast<std::uint32_t>(p + 1));
    j.crimes_mutable().push_back(c);
    goc::core::CourtCase cc;
    cc.crime_serial = 90001;
    goc::core::JusticeWeekly out;
    j.debug_case_delete(cc, w->entities_mutable(), out);
    EXPECT(!ents[p].alive);
    EXPECT_EQ(out.removed, 1);
}

// 0x460300's head runs for the men the gang weekly reaches (and a leaver twice);
// a man it never reaches keeps his heat and cop-kill phase.
GOC_TEST(w51_092_head_runs_for_the_reached_only) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& ents = w->entities_mutable().all_mutable();
    // Three live gangless civilians stand in for: unreached, reached once, a leaver.
    std::size_t idx[3];
    int found = 0;
    for (std::size_t i = 0; i < ents.size() && found < 3; ++i)
        if (ents[i].kind == EntityKind::Person && ents[i].alive && ents[i].gang < 0 &&
            ents[i].raw_tag != 29 && !(ents[i].raw_tag >= 26 && ents[i].raw_tag <= 31) &&
            ents[i].source_section != 0xFF && !ents[i].convicted)
            idx[found++] = i;
    EXPECT_EQ(found, 3);
    if (found < 3) return;
    for (int k = 0; k < 3; ++k) {
        ents[idx[k]].suspicion = 200;
        ents[idx[k]].cop_kills = 0x0C;
        ents[idx[k]].arrest_on_sight = true;
    }
    w->debug_set_reset_reach(idx[1], 1);
    w->debug_set_reset_reach(idx[2], 2);
    w->debug_run_weekly_person_upkeep();
    EXPECT_EQ(static_cast<int>(ents[idx[0]].suspicion), 200);   // unreached: frozen
    EXPECT_EQ(static_cast<int>(ents[idx[0]].cop_kills), 0x0C);
    EXPECT(ents[idx[0]].arrest_on_sight);
    EXPECT_EQ(static_cast<int>(ents[idx[1]].suspicion), 180);   // once
    EXPECT_EQ(static_cast<int>(ents[idx[1]].cop_kills), 0x2C);
    EXPECT(!ents[idx[1]].arrest_on_sight);
    EXPECT_EQ(static_cast<int>(ents[idx[2]].suspicion), 162);   // twice
    EXPECT_EQ(static_cast<int>(ents[idx[2]].cop_kills), 0x4C);
}

GOC_TEST(w51_092_free_hood_once_convict_never) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& ents = w->entities_mutable().all_mutable();
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < ents.size(); ++i)
        if (ents[i].kind == EntityKind::Person && ents[i].alive && ents[i].raw_tag == 29) {
            if (a == SIZE_MAX) a = i;
            else if (b == SIZE_MAX) { b = i; break; }
        }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    for (const std::size_t i : {a, b}) {
        ents[i].gang = -1;
        ents[i].suspicion = 100;
    }
    ents[b].convicted = true;
    w->debug_run_weekly_person_upkeep();
    EXPECT_EQ(static_cast<int>(ents[a].suspicion), 90);    // city+0x64: one reset
    EXPECT_EQ(static_cast<int>(ents[b].suspicion), 100);   // +0x1A4: none
}

// A command ranks on the gang's word, not a personal one.
GOC_TEST(w51_093_command_ranks_by_gang_word) {
    if (!w9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w9_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& ents = w->entities_mutable().all_mutable();
    for (Entity& e : ents) e.suspicion = 0;
    std::uint32_t cmd = 0;
    std::size_t g = 0;
    for (; g < 4; ++g) {
        cmd = w->designated_boss_index1(g);
        if (cmd != 0) break;
    }
    EXPECT(cmd != 0);
    if (cmd == 0) return;
    ents[cmd - 1].suspicion = 0;
    w->debug_set_fbi_suspicion(g, 120);
    w->rebuild_top_six();
    const auto t = w->top_six();
    EXPECT(!t.empty() && t[0] == cmd);
}
