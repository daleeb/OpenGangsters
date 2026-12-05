// L11 (law): 109 / 110 / 111 / 112 pins (the top-six walk and naming, the
// kind-41 bribe's marks, price, tip-off and phase 2, the officials' homes, the D.A.'s getter).
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/justice.h"
#include "core/police/witness.h"
#include "core/sim/gang.h"
#include "core/sim/save_state.h"
#include "core/sim/top_six.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
using namespace goc::core;

bool l11_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::data::CrimeTable> l11_crime_table() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

std::optional<World> l11_scene1(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t l11_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

Entity l11_man(int gang, std::uint8_t tag, int suspicion, std::uint16_t type_index = 0) {
    Entity e;
    e.kind = EntityKind::Person;
    e.alive = true;
    e.gang = gang;
    e.raw_tag = tag;
    e.type_index = type_index ? type_index : tag;
    e.suspicion = static_cast<std::int16_t>(suspicion);
    return e;
}

std::array<GangSpecials, 4> l11_present() {
    std::array<GangSpecials, 4> sp{};
    for (auto& s : sp) s.present = true;
    return sp;
}
}  // namespace

// 0x5C4C20 walks the command's +0xFC lieutenants, each one's +0x1A0 team, then his +0x1C0
// heads each followed by his +0x114 crew; then city+0x64. The pool, the posted managers, the
// second list and the dead hoods are not walked.
GOC_TEST(w51_108_top_six_walks_lieutenant_team_heads_and_crews) {
    std::vector<Entity> p;
    p.push_back(l11_man(0, 28, 12, 31));   // 1: lieutenant
    p.push_back(l11_man(0, 29, 12));       // 2: his team man
    p.push_back(l11_man(0, 28, 12, 28));   // 3: his head
    p.push_back(l11_man(0, 29, 12));       // 4: the head's crew
    p.push_back(l11_man(0, 29, 90));       // 5: a pool hood (+0x13C): never walked
    p[1].crew_leader_index1 = 1;
    p[2].crew_leader_index1 = 1;
    p[3].crew_leader_index1 = 1;
    p[3].head_index1 = 3;
    const auto t = top_six_rebuild(p, l11_present());
    // Equal values keep submission order: lieutenant, team, head, crew.
    EXPECT_EQ(t.count, 4u);
    const std::array<std::uint32_t, 4> want{1, 2, 3, 4};
    for (std::size_t k = 0; k < 4; ++k) EXPECT_EQ(t.slot[k], want[k]);
}

GOC_TEST(w51_108_top_six_skips_pool_posted_and_second_list_men) {
    std::vector<Entity> p;
    p.push_back(l11_man(1, 28, 11, 31));   // 1: lieutenant
    p.push_back(l11_man(1, 28, 11, 28));   // 2: a posted head (left +0x1C0 for +0x1BC)
    p.push_back(l11_man(1, 28, 11, 31));   // 3: a second-list lieutenant (+0x11C)
    p.push_back(l11_man(1, 29, 11));       // 4: his team man
    p.push_back(l11_man(1, 29, 11));       // 5: a dead team man (unlinked in retail)
    p.push_back(l11_man(1, 29, 11));       // 6: a team man in the jail bank
    p.push_back(l11_man(1, 29, 11));       // 7: a team man with no employer
    p[1].crew_leader_index1 = 1;
    p[2].second_list = true;
    p[3].crew_leader_index1 = 3;
    p[4].crew_leader_index1 = 1;
    p[4].alive = false;
    p[5].crew_leader_index1 = 1;
    p[5].convicted = true;
    p[6].crew_leader_index1 = 1;
    p[6].no_employer = true;
    std::vector<char> posted(p.size(), 0);
    posted[1] = 1;
    const auto t = top_six_rebuild(p, l11_present(), &posted);
    EXPECT_EQ(t.count, 1u);   // only the first lieutenant: man 4 is under the second-list one
    EXPECT_EQ(t.slot[0], 1u);
}

GOC_TEST(w51_108_top_six_ranks_city_hood_list_last) {
    std::vector<Entity> p;
    p.push_back(l11_man(-1, 29, 15));      // 1: a free hood on city+0x64
    p.push_back(l11_man(0, 28, 15, 31));   // 2: a lieutenant
    p.push_back(l11_man(-1, 29, 15));      // 3: a free hood, not on the list
    const std::vector<std::uint32_t> hoods{1};
    const auto t = top_six_rebuild(p, l11_present(), nullptr, &hoods);
    EXPECT_EQ(t.count, 2u);
    EXPECT(t.slot[0] == 2u && t.slot[1] == 1u);   // the gangs' walk first, the list after
    // No dedupe: a hired hood left on the city list and on a team takes two slots.
    p.push_back(l11_man(0, 29, 15));       // 4: a team man who is also on city+0x64
    p[3].crew_leader_index1 = 2;
    const std::vector<std::uint32_t> both{4};
    const auto t2 = top_six_rebuild(p, l11_present(), nullptr, &both);
    EXPECT_EQ(t2.count, 3u);
    EXPECT(t2.slot[1] == 4u && t2.slot[2] == 4u);
}

GOC_TEST(w51_108_top_six_dead_listed_man_takes_a_slot_until_compaction) {
    std::vector<Entity> p;
    p.push_back(l11_man(2, 28, 30, 31));   // 1: a lieutenant, dead but not yet delisted
    p.push_back(l11_man(2, 28, 20, 31));   // 2: a lieutenant, delisted (0x48E140 L1247 ran)
    p[0].alive = false;
    p[1].delisted = true;
    p.push_back(l11_man(2, 29, 25));       // 3: his man
    p[2].crew_leader_index1 = 2;
    const auto t = top_six_rebuild(p, l11_present());
    EXPECT_EQ(t.count, 1u);
    EXPECT_EQ(t.slot[0], 1u);   // ranked: the ranker has no life test
    EXPECT(top_six_live(t, p).empty());   // and read as compacted away
    // A held man (arrested or in custody) is refused by the ranker (+0x84 bit 7).
    p[0].alive = true;
    p[0].custody = true;
    EXPECT_EQ(top_six_rebuild(p, l11_present()).count, 0u);
}

// 0x5C4C20: every ranked person is made known to the four gangs, OR only; the
// own-gang bit stays implied (never stored).
GOC_TEST(w51_109_top_six_marks_known_to_all_gangs) {
    std::vector<Entity> p;
    p.push_back(l11_man(1, 28, 12, 31));   // ranked, gang 1
    p.push_back(l11_man(-1, 29, 12));      // ranked free hood
    p.push_back(l11_man(2, 29, 5));        // below 10: not ranked
    p.push_back(l11_man(0, 28, 12, 31));   // ranked, already known to gang 3
    p[3].identity_known_mask = 0x08;
    const std::vector<std::uint32_t> hoods{2};
    TopSix t;
    for (std::uint32_t i1 : {1u, 2u, 3u, 4u}) top_six_submit(t, p, i1);
    top_six_mark_known(t, p);
    EXPECT_EQ(static_cast<int>(p[0].identity_known_mask), 0x0D);   // gangs 0, 2, 3
    EXPECT_EQ(static_cast<int>(p[1].identity_known_mask), 0x0F);
    EXPECT_EQ(static_cast<int>(p[2].identity_known_mask), 0);
    EXPECT_EQ(static_cast<int>(p[3].identity_known_mask), 0x0E);   // gang 3's bit kept, own bit implied
    for (int g = 0; g < 4; ++g) EXPECT(p[0].identity_known_to(g));
    (void)hoods;
}

GOC_TEST(w51_109_rollover_rebuild_names_the_ranked_command) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l11_scene1(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    const std::size_t rival = human == 0 ? 1 : 0;
    const std::uint32_t c1 = w->designated_boss_index1(rival);
    EXPECT(c1 != 0);
    if (c1 == 0) return;
    for (Entity& e : w->entities_mutable().all_mutable()) e.suspicion = 0;
    const_cast<std::vector<GangDef>&>(w->gangs())[rival].fbi_suspicion = 40;
    const std::uint8_t before = w->entities().all()[c1 - 1].identity_known_mask;
    w->rebuild_top_six();
    const auto t = w->top_six();
    EXPECT(!t.empty());
    EXPECT(!t.empty() && t[0] == c1);
    const Entity& cmd = w->entities().all()[c1 - 1];
    for (int g = 0; g < 4; ++g)
        if (g != cmd.gang) EXPECT(cmd.identity_known_to(g));
    (void)before;
}

// The answer's outcome, the bribed bit, the mayor's +0x20 channel and the tip-off.
GOC_TEST(w51_110_accept_marks_the_entity_official_bribed_and_holds) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = l11_crime_table();
    auto w = l11_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t law1 = w->gangs()[human].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    std::uint32_t judge1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (!judge1 && all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
            judge1 = static_cast<std::uint32_t>(i) + 1;
    EXPECT(judge1 != 0);
    if (!judge1) return;
    const_cast<std::vector<GangDef>&>(w->gangs())[human].cash = 1000000;
    all[judge1 - 1].attitude_hostility[human] = 0;
    all[judge1 - 1].attitude_fear[human] = 255;
    all[law1 - 1].intelligence = 200;
    Order o;
    o.kind = OrderKind::BribeOfficial;
    o.bkind = 0x15;
    o.target_index1 = judge1;
    int outcome = -1;
    EXPECT(w->official_bribe_answer(law1 - 1, o, &outcome));
    EXPECT_EQ(outcome, OrderWorldContext::kBribeAccepted);
    EXPECT_EQ(static_cast<int>(all[judge1 - 1].bribed_mask), 1 << human);
    // A gone target ends the order with nothing said or marked.
    all[judge1 - 1].alive = false;
    all[judge1 - 1].bribed_mask = 0;
    outcome = -1;
    EXPECT(w->official_bribe_answer(law1 - 1, o, &outcome));
    EXPECT_EQ(outcome, OrderWorldContext::kBribeEnded);
    EXPECT_EQ(static_cast<int>(all[judge1 - 1].bribed_mask), 0);
}

GOC_TEST(w51_110_mayor_refusal_tips_over_200) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = l11_crime_table();
    auto w = l11_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t law1 = w->gangs()[human].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    all[law1 - 1].intelligence = 0;
    CivicSentiment& m = w->mayor_sentiment();
    m.hostility[human] = 255;
    m.counter[human] = 0;
    Order o;
    o.kind = OrderKind::BribeOfficial;
    o.bkind = 0x20;
    // C = 200: refused, no crime, no mark.
    m.crime[human] = 200;
    const std::size_t crimes0 = w->justice().crimes().size();
    int outcome = -1;
    EXPECT(!w->official_bribe_answer(law1 - 1, o, &outcome));
    EXPECT_EQ(outcome, OrderWorldContext::kBribeRefused);
    EXPECT_EQ(w->justice().crimes().size(), crimes0);
    EXPECT_EQ(static_cast<int>(m.tip_marks), 0);
    // C = 201: a crime is filed and the mayor is marked for the gang.
    m.crime[human] = 201;
    m.hostility[human] = 255;
    EXPECT(!w->official_bribe_answer(law1 - 1, o, &outcome));
    EXPECT_EQ(w->justice().crimes().size(), crimes0 + 1);
    EXPECT_EQ(static_cast<int>(m.tip_marks), 1 << human);
}

GOC_TEST(w51_110_refusal_tip_mark_entity_at_his_position) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = l11_crime_table();
    auto w = l11_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t law1 = w->gangs()[human].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    std::uint32_t judge1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (!judge1 && all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
            judge1 = static_cast<std::uint32_t>(i) + 1;
    EXPECT(judge1 != 0);
    if (!judge1) return;
    all[law1 - 1].intelligence = 0;
    all[judge1 - 1].attitude_hostility[human] = 255;
    all[judge1 - 1].attitude_fear[human] = 0;
    all[judge1 - 1].attitude_crime[human] = 201;
    Order o;
    o.kind = OrderKind::BribeOfficial;
    o.bkind = 0x15;
    o.target_index1 = judge1;
    const std::size_t crimes0 = w->justice().crimes().size();
    EXPECT(!w->official_bribe_answer(law1 - 1, o));
    EXPECT_EQ(static_cast<int>(all[judge1 - 1].tip_marks), 1 << human);
    EXPECT_EQ(w->justice().crimes().size(), crimes0 + 1);
    if (w->justice().crimes().size() == crimes0 + 1) {
        const CrimeEvent& c = w->justice().crimes().back();
        EXPECT(c.col == all[judge1 - 1].fine_col && c.row == all[judge1 - 1].fine_row);
    }
}

GOC_TEST(w51_110_investigator_case_price) {
    Entity squad = l11_man(-1, 18, 0);
    squad.attitude_hostility = {200, 128, 128, 128};
    squad.attitude_fear = {100, 128, 128, 128};   // res(0) = 178
    std::vector<Entity> all{squad, l11_man(0, 29, 0)};
    JusticeSystem js;
    // No crime: the constable pair 500 + 500 * res / 255.
    EXPECT_EQ(value_score_person(all[0], 1, 0, &js, nullptr, &all), 500 + 500 * 178 / 255);
    CrimeEvent c;
    c.owner = 0;
    c.suspicion = 60;
    c.suspects = {2};
    c.investigator_index1 = 1;
    c.state = CrimeState::Solved;   // 0x579770 tests no state
    js.crimes_mutable().push_back(c);
    EXPECT_EQ(value_score_person(all[0], 1, 0, &js, nullptr, &all),
              2000 + 3000 * (60 + 178) / 510);
    // A suspect of another gang: back to the plain pair.
    EXPECT_EQ(value_score_person(all[0], 1, 1, &js, nullptr, &all),
              500 + 500 * ((128 - 128 + 256) >> 1) / 255);
}

// The mayor's / chief's tips and the saved marks round-trip (GOCS v125).
GOC_TEST(w51_110_v125_marks_round_trip) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l11_scene1(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t j = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 21) { j = i; break; }
    EXPECT(j != SIZE_MAX);
    if (j == SIZE_MAX) return;
    all[j].bribed_mask = 5;
    w->mayor_sentiment().crime = {1, 2, 3, 4};
    w->mayor_sentiment().tip_marks = 2;
    const std::string tmp =
        (fs::temp_directory_path() / "goc_w51l11_v125.sav").string();
    EXPECT(save_world_state(*w, "Scene1", tmp));
    auto w2 = l11_scene1(nullptr);
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(static_cast<int>(w2->entities().all()[j].bribed_mask), 5);
    EXPECT_EQ(static_cast<int>(w2->mayor_sentiment().crime[2]), 3);
    EXPECT_EQ(static_cast<int>(w2->mayor_sentiment().tip_marks), 2);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A stock scene's judges / D.A.s carry their records' homes; a bribe heads for the
// home, zero included.
GOC_TEST(w51_111_section22_officials_carry_stream_home) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l11_scene1(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    int homed = 0, officials = 0;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && (e.raw_tag == 21 || e.raw_tag == 22) &&
            e.source_section == 22) {
            ++officials;
            if (e.home_col != 0 || e.home_row != 0) ++homed;
        }
    EXPECT(officials > 0);
    EXPECT_EQ(homed, officials);   // Scene1 authors every home; none is left at (0, 0)
    // The Courthouse post is the bank's fourth Pos6.
    EXPECT(w->courthouse_post().col >= 0);
}

GOC_TEST(w51_111_bribe_dest_is_home_even_zero) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = l11_crime_table();
    auto w = l11_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t law1 = w->gangs()[human].attorney_index1;
    if (law1 == 0 || w->planning()) { std::printf("  (skipped)\n"); return; }
    std::uint32_t judge1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (!judge1 && all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
            judge1 = static_cast<std::uint32_t>(i) + 1;
    EXPECT(judge1 != 0);
    if (!judge1) return;
    all[judge1 - 1].home_col = 0;
    all[judge1 - 1].home_row = 0;
    all[judge1 - 1].fine_col = 77;   // where he stands is no longer the destination
    all[judge1 - 1].fine_row = 77;
    const_cast<std::vector<GangDef>&>(w->gangs())[human].cash = 1000000;
    EXPECT(w->bribe_official(human, World::BribeTarget::Judge, judge1));
    const OrderQueue* q = w->orders().queue(law1 - 1);
    EXPECT(q && q->has_current());
    if (q && q->has_current()) {
        EXPECT_EQ(static_cast<int>(q->current()->dest_col), 0);
        EXPECT_EQ(static_cast<int>(q->current()->dest_row), 0);
    }
}

// The D.A.'s getter takes the police docket before the F.B.I.'s: the bribe marks the
// police crime's lists though the F.B.I. crime comes first in the store.
GOC_TEST(w51_112_da_getter_police_first) {
    if (!l11_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = l11_crime_table();
    auto w = l11_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = l11_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::uint32_t da1 = 0, wit_a = 0, wit_b = 0, sus = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        const auto i1 = static_cast<std::uint32_t>(i) + 1;
        if (!da1 && e.raw_tag == 22) da1 = i1;
        else if (!sus && e.gang == static_cast<int>(human)) sus = i1;
        else if (!wit_a && e.raw_tag == 16) wit_a = i1;
        else if (!wit_b && e.raw_tag == 16 && i1 != wit_a) wit_b = i1;
    }
    EXPECT(da1 && sus && wit_a && wit_b);
    if (!(da1 && sus && wit_a && wit_b)) return;
    CrimeEvent fbi;
    fbi.serial = 901;
    fbi.owner = 1;
    fbi.gang = static_cast<int>(human);
    fbi.attorney_index1 = da1;
    fbi.suspects = {sus};
    fbi.witnesses = {wit_a};
    CrimeEvent pol = fbi;
    pol.serial = 902;
    pol.owner = 0;
    pol.witnesses = {wit_b};
    w->justice().crimes_mutable().push_back(fbi);   // stored first
    w->justice().crimes_mutable().push_back(pol);
    EXPECT(w->mark_case_lists(human, da1));
    EXPECT_EQ(static_cast<int>(all[wit_b - 1].case_witness_mark), static_cast<int>(human) + 1);
    EXPECT_EQ(static_cast<int>(all[wit_a - 1].case_witness_mark), 0);
}
