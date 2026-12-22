// CARRY-A (row, first half): B / C / D and (3) pins.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/map/city_gen.h"
#include "data/xtx/xtx_tables.h"
#include "core/police/justice.h"
#include "core/police/police_squad.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::JusticeSystem;
using goc::core::OrderKind;
using goc::core::PoliceSquad;
using goc::core::PoliceSquads;
using goc::core::SquadList;
using goc::core::World;

namespace {

bool ca_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> ca_scene1(bool fight_tables) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    if (fight_tables) {
        static goc::platform::Vfs vfs(GOC_GAME_ROOT);
        static goc::game::AppAssets a;
        static const bool ok = a.load(vfs);
        (void)ok;
        if (a.combat) w.set_combat_tables(&*a.combat);
        if (a.cart_table) w.set_cart_table(&*a.cart_table);
        if (a.actions) w.set_actions_table(&*a.actions);
        if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
        w.set_suspicion_table(suspicion_table_for_tests());
        w.set_close_combat(true);
    }
    w.scheduler().set_speed_level(0);
    return w;
}

void ca_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

const goc::core::BoutRecord* ca_record(const World& w, std::size_t self) {
    for (const auto& r : w.orders().bouts())
        if (r.self == self) return &r;
    return nullptr;
}

std::size_t ca_hood(const World& w, int gang, int tag, int skip) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (tag == 0 ? (e.raw_tag == 31 || e.raw_tag == 29) : e.raw_tag == tag) && skip-- == 0)
            return i;
    }
    return all.size();
}

// Two hoods in contact on open ground with a staged bout (the W51L01 staging).
bool ca_stage(World& w, std::size_t& a, std::size_t& t) {
    ca_tick(w);
    a = ca_hood(w, 0, 0, 1);
    t = ca_hood(w, 1, 0, 1);
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    if (a >= all.size() || t >= all.size()) return false;
    const auto* grid = w.grid();
    Entity& ea = all[a];
    Entity& et = all[t];
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c + 1),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                ea.fine_col = static_cast<std::uint16_t>(ea.fine_col + c);
                ea.fine_row = static_cast<std::uint16_t>(ea.fine_row + r);
                et.fine_col = static_cast<std::uint16_t>(ea.fine_col + 1);
                et.fine_row = ea.fine_row;
                ea.sub_x = ea.sub_y = et.sub_x = et.sub_y = 48;
                w.debug_stage_fight(a, t, 0);
                return true;
            }
        }
    return false;
}

// Free live constables (class 17, on no squad, leading none).
std::vector<std::size_t> ca_constables(World& w, std::size_t n) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 && all[i].alive &&
            all[i].squad_index1 == 0 && !all[i].detached &&
            w.police_squads().find(static_cast<std::uint32_t>(i) + 1) == nullptr)
            out.push_back(i);
    return out;
}

}  // namespace

// B: no goal-13 exit writes +0x58 (0x5D7110 case 0xD is the bout's only
// writer; the hood-arm pop 0x6F22D0 f.4016-f.4019 ends in vt+0x80 = 0x6F65C0, whose put-back
// f.22-f.25 resets the set only when it equals his weapon +0xC4). So a hood popped in fighting set
// 4 keeps it; one whose weapon is 4 goes back to set 0. (The recode used to restore the set he had
// when the goal was pushed.)
GOC_TEST(w51_458b_fighting_set_lingers_after_the_pop) {
    if (!ca_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int weapon : {0, 4}) {
        auto w = ca_scene1(true);
        EXPECT(w.has_value());
        if (!w) return;
        std::size_t a = 0, t = 0;
        if (!ca_stage(*w, a, t)) { std::printf("  (skipped: no open ground)\n"); return; }
        auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
        all[t].head_index1 = 0;            // no leader: the hood arm pops him
        all[t].anim_set = 4;               // the bat set 0x5D7110 f.328-f.350 can pick
        all[t].weapon = static_cast<std::uint8_t>(weapon);
        all[a].burning = true;             // the pairing breaks (mirror arm f.2725)
        for (int i = 0; i < 8 && ca_record(*w, t); ++i) ca_tick(*w);
        EXPECT(ca_record(*w, t) == nullptr);
        EXPECT_EQ(static_cast<int>(all[t].anim_set), weapon == 4 ? 0 : 4);
    }
}

// C: 0x4E02E0's police arms. 17 -> his +0x88 squad ? its +0xA4 + 1 : 1 (f.22-f.30);
// 18 -> his own +0xA4 + 1 (f.31-f.33). A lone class-29 attacker with no order (flag bit 1 clear)
// is a match when his <= mine (mine = his +0x120 + 1 = 1).
GOC_TEST(w51_458c_police_side_counts_read_the_squad) {
    if (!ca_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ca_scene1(false);
    EXPECT(w.has_value());
    if (!w) return;
    ca_tick(*w);
    const std::size_t a = ca_hood(*w, 0, 29, 0);
    auto men = ca_constables(*w, 4);
    auto& ents = const_cast<EntityStore&>(w->entities());
    if (a >= ents.size() || men.size() < 4) { std::printf("  (skipped: no hood / constables)\n"); return; }
    w->orders().clear(a);
    for (std::size_t m : men) ents.all_mutable()[m].head_index1 = 0;
    PoliceSquads& sq = w->police_squads();
    EXPECT(w->orders().bout_side_matches(a, men[0]));   // a free constable counts 1
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(w->orders().bout_side_matches(a, men[0]));   // a head with no men: 0 + 1
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[2]));
    EXPECT(!w->orders().bout_side_matches(a, men[0]));  // head: 2 + 1 > 1
    EXPECT(!w->orders().bout_side_matches(a, men[1]));  // his man: the squad's 2 + 1
    EXPECT(w->orders().bout_side_matches(a, men[3]));   // still a free one: 1
}

// D: a policeman never takes goal 13. Constable 0x51B5C0: no +0x88 squad -> 0. In a
// squad: its 0x74AB40 - not shooting (vt+0xB4 -1) -> a KillPerson (order 26) on the attacker
// replaces the squad's order block (0x74A4C0) - and 2 (the Assault's shoot-back result).
GOC_TEST(w51_458d_police_answer_through_the_squad) {
    if (!ca_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ca_scene1(true);
    EXPECT(w.has_value());
    if (!w) return;
    ca_tick(*w);
    const std::size_t a = ca_hood(*w, 0, 0, 1);
    auto men = ca_constables(*w, 3);
    auto& ents = const_cast<EntityStore&>(w->entities());
    if (a >= ents.size() || men.size() < 3) { std::printf("  (skipped: no hood / constables)\n"); return; }
    for (std::size_t m : men) w->orders().clear(m);
    EXPECT_EQ(w->debug_bout_target_reacts(men[2], a), 0);   // free: no squad, no fight
    EXPECT(ca_record(*w, men[2]) == nullptr);
    PoliceSquads& sq = w->police_squads();
    EXPECT(goc::core::promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(goc::core::squad_add_member(ents, sq, men[0], men[1]));
    EXPECT_EQ(w->debug_bout_target_reacts(men[1], a), 2);
    EXPECT(ca_record(*w, men[1]) == nullptr);
    EXPECT(ca_record(*w, men[0]) == nullptr);
    const auto* q = w->orders().queue(men[0]);
    EXPECT(q != nullptr && q->current() != nullptr);
    if (q && q->current()) {
        EXPECT(q->current()->kind == OrderKind::KillPerson);
        EXPECT_EQ(q->current()->target_index1, static_cast<std::uint32_t>(a) + 1);
    }
}

// (3): 0x723FC0's pick: list order, least caseload sum (strict <), the walk stops once the
// least is 0, then ++word[crime +0x40]. A +0x40 of 15 bumps none of the four words.
GOC_TEST(w51_112_pick_least_caseload_stops_at_zero) {
    EntityStore ents;
    const auto add = [&](std::uint8_t tag, std::array<std::uint32_t, 4> load, bool alive = true) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.alive = alive;
        e.caseload = load;
        ents.add(e);
        return ents.size();   // index + 1
    };
    const auto j1 = add(21, {1, 0, 0, 0});
    const auto d1 = add(22, {0, 0, 0, 0});
    const auto dead = add(21, {0, 0, 0, 0}, false);
    const auto j2 = add(21, {0, 0, 0, 0});
    const auto j3 = add(21, {0, 0, 0, 0});
    (void)d1;
    (void)dead;
    EXPECT_EQ(JusticeSystem::pick_official(ents, 21, 1), static_cast<std::uint32_t>(j2));
    EXPECT_EQ(ents.all()[j2 - 1].caseload[1], 1u);
    EXPECT_EQ(JusticeSystem::pick_official(ents, 21, 2), static_cast<std::uint32_t>(j3));
    EXPECT_EQ(JusticeSystem::pick_official(ents, 21, 0), static_cast<std::uint32_t>(j1));   // all 1: first
    EXPECT_EQ(ents.all()[j1 - 1].caseload[0], 2u);
    const auto before = ents.all()[j2 - 1].caseload;
    EXPECT_EQ(JusticeSystem::pick_official(ents, 21, 15), static_cast<std::uint32_t>(j2));
    EXPECT(ents.all()[j2 - 1].caseload == before);
    EntityStore none;
    EXPECT_EQ(JusticeSystem::pick_official(none, 22, 0), 0u);
}

// (3): the judge's 0x487310 / the D.A.'s 0x4FC010: any word set and no docket crime naming
// him -> all four 0; a crime naming him keeps them. The words ride the save (GOCS v216).
GOC_TEST(w51_112_weekly_reset_and_save) {
    if (!ca_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ca_scene1(false);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    std::size_t j = all.size(), d = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person) continue;
        if (all[i].raw_tag == 21 && j == all.size()) j = i;
        if (all[i].raw_tag == 22 && d == all.size()) d = i;
    }
    if (j == all.size() || d == all.size()) { std::printf("  (skipped: no officials)\n"); return; }
    for (const auto& c : w->justice().crimes())
        if (c.judge_index1 == j + 1 || c.attorney_index1 == d + 1) {
            std::printf("  (skipped: a stock case names them)\n");
            return;
        }
    all[j].caseload = {3, 0, 1, 0};
    all[d].caseload = {0, 2, 0, 0};
    goc::core::CrimeEvent c;
    c.attorney_index1 = static_cast<std::uint32_t>(d) + 1;
    c.owner = 0;
    w->justice().crimes_mutable().push_back(c);
    const std::string tmp = goctest::temp_fixture("w51carry_a_caseload");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = ca_scene1(false);
    EXPECT(fresh.has_value());
    if (fresh) {
        EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
        EXPECT((fresh->entities().all()[j].caseload == std::array<std::uint32_t, 4>{3, 0, 1, 0}));
        EXPECT((fresh->entities().all()[d].caseload == std::array<std::uint32_t, 4>{0, 2, 0, 0}));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
    w->debug_run_officials_caseload_reset();
    EXPECT((all[j].caseload == std::array<std::uint32_t, 4>{}));                 // no case: zeroed
    EXPECT((all[d].caseload == std::array<std::uint32_t, 4>{0, 2, 0, 0}));       // his case keeps them
}

// 0x56D040: every constable the department init builds stands on the HQ point
// (city+9200, the Police HQ's door word) and takes its low bytes as his +0x3E / +0x3F home.
GOC_TEST(w51_111_generated_constables_homed_at_the_hq) {
    if (!ca_install()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (skipped: no tables)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 4242;
    p.width = 40;
    p.height = 32;
    const auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor);
    EXPECT(r.has_value());
    if (!r) return;
    int n = 0;
    for (const Entity& e : r->entities) {
        if (e.kind != EntityKind::Person || e.raw_tag != 17) continue;
        ++n;
        EXPECT_EQ(static_cast<int>(e.home_col), e.fine_col & 0xFF);
        EXPECT_EQ(static_cast<int>(e.home_row), e.fine_row & 0xFF);
        EXPECT_EQ(static_cast<int>(e.fine_col), r->civic_door[3][0]);
        EXPECT_EQ(static_cast<int>(e.fine_row), r->civic_door[3][1]);
    }
    EXPECT(n > 0);
}
