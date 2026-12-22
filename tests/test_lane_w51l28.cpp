// L28 (people_ai): the head's release walks, the release callback's tail, the
// look's witness counters.
//   A class-28 / 31 head's release (0x4D9720 / 0x48D8F0 / 0x6F8B60): both links of every
//           +0x114 man cleared, sub-heads re-made hoods, the head himself a 0xCC hood
//   the release callback 0x6F9300: +64 hostility toward the old gang, the reserve append
//   the gang witness counters +0x520 / +0x524 on the street-look slot paths
//   3.G the weekly slot clear 0x5A40E0; 3.T the seen-rival log has no bound
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool l28_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> l28_scene() {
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

std::vector<Entity>& l28_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// n live persons of AI gang 3 (a rival, never the human), unlinked and un-held.
std::vector<std::size_t> l28_men(World& w, std::size_t n) {
    std::vector<std::size_t> out;
    auto& all = l28_people(w);
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 3 || e.arrested || e.custody ||
            e.aboard)
            continue;
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        e.held_list = false;
        e.parked = false;
        e.squad.clear();
        e.squad_leader1 = 0;
        out.push_back(i);
    }
    return out;
}

std::uint32_t l28_i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

}  // namespace

// 0x4D9720: every man of a class-28 head's +0x114 loses +0xC0 AND +0xBC; the
// head is re-made a 0xCC hood (0x4D93F0), and the +0x134 till / +0x17C / +0x180 boxes /
// +0x13C skim / +0x160 name do not survive the shorter record.
GOC_TEST(w51l28_207_squad_head_release_pools_his_men_and_remakes_him) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 4);
    EXPECT_EQ(men.size(), 4u);
    if (men.size() < 4u) return;
    auto& all = l28_people(*w);
    const std::size_t lt = men[0], head = men[1], m1 = men[2], m2 = men[3];
    all[lt].raw_tag = 28;
    all[lt].type_index = 31;
    all[head].raw_tag = 28;
    all[head].type_index = 28;
    all[head].crew_leader_index1 = l28_i1(lt);
    all[head].till = 300;
    all[head].team_box = 200;
    all[head].team_name = "Crew";
    for (const std::size_t m : {m1, m2}) {
        all[m].raw_tag = 29;
        all[m].type_index = 29;
        all[m].head_index1 = l28_i1(head);
        all[m].crew_leader_index1 = l28_i1(lt);
    }
    w->debug_release_gang_member(head);
    for (const std::size_t m : {m1, m2}) {
        EXPECT_EQ(all[m].head_index1, 0u);
        EXPECT_EQ(all[m].crew_leader_index1, 0u);
        EXPECT(!all[m].parked);
        EXPECT_EQ(all[m].gang, 3);   // still the gang's men, on the pool
    }
    EXPECT_EQ(all[head].raw_tag, 29);
    EXPECT_EQ(all[head].type_index, 29);
    EXPECT_EQ(all[head].till, 0);
    EXPECT_EQ(all[head].team_box, 0);
    EXPECT(all[head].team_name.empty());
    EXPECT_EQ(all[head].gang, -1);
}

// 0x48D8F0: his team's men go to the pool, each +0x1C0 head is released by 0x4D9720 and
// re-made a hood, a held +0x1E0 man parks; he himself is a hood.
GOC_TEST(w51l28_207_lieutenant_release_remakes_his_heads) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 5);
    EXPECT_EQ(men.size(), 5u);
    if (men.size() < 5u) return;
    auto& all = l28_people(*w);
    const std::size_t lt = men[0], s = men[1], m = men[2], t = men[3], h = men[4];
    all[lt].raw_tag = 28;
    all[lt].type_index = 31;
    all[s].raw_tag = 28;
    all[s].type_index = 28;
    all[s].crew_leader_index1 = l28_i1(lt);
    for (const std::size_t x : {m, t, h}) {
        all[x].raw_tag = 29;
        all[x].type_index = 29;
    }
    all[m].head_index1 = l28_i1(s);
    all[m].crew_leader_index1 = l28_i1(lt);
    all[t].crew_leader_index1 = l28_i1(lt);
    all[h].crew_leader_index1 = l28_i1(lt);
    all[h].held_list = true;
    all[h].arrested = true;
    w->debug_release_gang_member(lt);
    EXPECT_EQ(all[s].raw_tag, 29);
    EXPECT_EQ(all[s].crew_leader_index1, 0u);
    EXPECT_EQ(all[m].head_index1, 0u);
    EXPECT_EQ(all[m].crew_leader_index1, 0u);
    EXPECT_EQ(all[t].crew_leader_index1, 0u);
    EXPECT(!all[t].parked);
    EXPECT(all[h].parked);
    EXPECT_EQ(all[lt].raw_tag, 29);
    EXPECT_EQ(all[lt].type_index, 29);
}

// A man whose +0xBC alone names a non-head keeps his +0xC0 team (no list of a hood).
GOC_TEST(w51l28_207_hood_release_does_not_clear_other_mens_links) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() < 3u) return;
    auto& all = l28_people(*w);
    all[men[0]].raw_tag = 29;
    all[men[0]].type_index = 29;
    all[men[1]].raw_tag = 29;
    all[men[1]].type_index = 29;
    all[men[1]].head_index1 = l28_i1(men[0]);   // a stale link at a hood: retail has no +0x114 there
    all[men[1]].crew_leader_index1 = l28_i1(men[2]);
    w->debug_release_gang_member(men[0]);
    EXPECT_EQ(all[men[1]].crew_leader_index1, l28_i1(men[2]));
}

// B1: 0x6F9300 -> 0x5A2B10: +64 toward the gang he leaves, saturating at 255.
// B2a: the reserve city+0x124 takes him once.
GOC_TEST(w51l28_208_release_adds_64_hostility_and_joins_the_reserve_once) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() < 2u) return;
    auto& all = l28_people(*w);
    const std::size_t a = men[0], b = men[1];
    for (const std::size_t x : {a, b}) {
        all[x].raw_tag = 29;
        all[x].type_index = 29;
        all[x].burning = false;
        all[x].falling = false;
    }
    all[a].attitude_hostility[3] = 100;
    all[b].attitude_hostility[3] = 230;
    w->debug_release_gang_member(a);
    w->debug_release_gang_member(b);
    EXPECT_EQ(static_cast<int>(all[a].attitude_hostility[3]), 164);
    EXPECT_EQ(static_cast<int>(all[b].attitude_hostility[3]), 255);
    const auto& rl = w->reserve_list();
    EXPECT_EQ(std::count(rl.begin(), rl.end(), l28_i1(a)), 1);
    EXPECT_EQ(std::count(rl.begin(), rl.end(), l28_i1(b)), 1);
}

// B2a: a man who is not in the normal life state (burning) is not appended (L47).
GOC_TEST(w51l28_208_burning_release_stays_off_the_reserve) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    auto& all = l28_people(*w);
    all[men[0]].raw_tag = 29;
    all[men[0]].type_index = 29;
    all[men[0]].burning = true;
    w->debug_release_gang_member(men[0]);
    const auto& rl = w->reserve_list();
    EXPECT_EQ(std::count(rl.begin(), rl.end(), l28_i1(men[0])), 0);
}

// 0x6F66E0 LABEL_32: a candidate of class 26..31 counts for the looker's gang
// (+0x520, and +0x524 when his +0x98 territory byte is that gang); a civilian takes the cooldown
// alone. The prune's 0x5A3F10 decrement is gang 0's. A hood's death clears with his own gang.
GOC_TEST(w51l28_213_slot_store_prune_and_death_keep_the_counters) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    auto men = l28_men(*w, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() < 2u) return;
    auto& all = l28_people(*w);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const std::size_t looker = men[0], cand = men[1];
    all[looker].raw_tag = 29;
    all[looker].type_index = 29;
    all[looker].threat_count = 0;
    all[cand].raw_tag = 29;
    all[cand].type_index = 29;
    all[cand].gang = 2;   // a rival hood
    all[cand].territory_gang = 3;
    all[looker].gang = 3;
    for (auto& g : gangs) {
        g.witness_count = 0;
        g.witness_on_turf = 0;
    }
    w->debug_street_look_slot(looker, cand);
    EXPECT_EQ(gangs[3].witness_count, 1);
    EXPECT_EQ(gangs[3].witness_on_turf, 1);
    EXPECT_EQ(gangs[0].witness_count, 0);
    // The prune drops him (dead): gang 0's counter takes the notice (retail's +0x51 is 0).
    all[cand].alive = false;
    w->debug_street_look_prune(looker);
    EXPECT_EQ(gangs[0].witness_count, -1);
    EXPECT_EQ(gangs[3].witness_count, 1);
    // A hood's death: each slot man's vt+0x94(the dead man's own gang), then the count clears.
    all[cand].alive = true;
    all[cand].territory_gang = 3;
    all[looker].threat_count = 0;
    w->debug_run_street_looks();   // latches alive flags
    w->debug_street_look_slot(looker, cand);
    EXPECT_EQ(gangs[3].witness_count, 2);
    all[looker].alive = false;
    w->debug_run_street_looks();
    EXPECT_EQ(gangs[3].witness_count, 1);
    EXPECT_EQ(static_cast<int>(all[looker].threat_count & 3u), 0);
}

// 3.G: 0x5A40E0 f.10-f.13: the weekly clears the slot count with no notices.
GOC_TEST(w51l28_211_weekly_sweep_clears_the_slot_count_without_notices) {
    if (!l28_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const auto& all0 = w->entities().all();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all0.size(); ++i)
        if (all0[i].kind == EntityKind::Person && all0[i].alive && all0[i].raw_tag == 16 &&
            !all0[i].custody) {
            civ = i;
            break;
        }
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    auto& all = l28_people(*w);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    all[civ].threat_count = 2;
    const int before = gangs[0].witness_count;
    w->debug_run_weekly_entity_sweep();
    EXPECT_EQ(static_cast<int>(all[civ].threat_count & 3u), 0);
    EXPECT_EQ(gangs[0].witness_count, before);
}

// 3.T: 0x437D70 empties the type-2 list; it has no size bound.
GOC_TEST(w51l28_211_seen_rival_log_has_no_bound) {
    goc::core::OrderSystem os;
    for (int i = 0; i < 5000; ++i) os.book_seen_rival(1u, 2u, 3, 4);
    EXPECT_EQ(os.seen_rival_log().size(), 5000u);
}
