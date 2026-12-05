// L25 (people_ai): the +0x1E0 list, the release arms, the succession's sorted
// lists and second slot, re-made records, the HQ move roster.
//   Entity::held_list: a lieutenant's +0x1E0 (0x48E140 Walk A / Walk B / routing)
//   a head's and the lieutenant's +0x114 men go to the pool at a release (0x4D9720)
//   the succession's cell lists sorted nearest the old HQ; the second successor in slot g
//   the HQ move's roster (0x6DBC70) and the rollover's HQ check (0x6CFB30)
//   a re-made record's ctor values and attitude baseline
//   every list man's order deleted at his weekly; the AI draft takes a man with an order
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

bool l25_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> l25_scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& l25_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// the staging on Scene1's g3 (tests/test_lane_y1.cpp): men[0..6] lieutenants (type 31),
// men[7..43] hoods under them (man k under men[(k - 7) % 7]), men[44..49] heads under none; the
// dead command (designated boss), cash 118,541, heir men[40].
struct L25Stage {
    std::vector<std::size_t> men;
    std::size_t heir = 0;
};

bool l25_stage_g3(World& w, L25Stage& st) {
    w.debug_skip_opening_plan();
    const std::size_t g = 3;
    const int gi = static_cast<int>(g);
    if (w.gangs()[g].human || !w.gangs()[g].active) return false;
    auto& all = l25_people(w);
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 == 0) return false;
    const auto& gd = w.gangs()[g];
    const auto specialist = [&](std::size_t i) {
        return i + 1 == gd.accountant_index1 || i + 1 == gd.attorney_index1;
    };
    std::vector<std::size_t>& men = st.men;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi || i + 1 == b1) continue;
        if ((e.raw_tag != 28 && e.raw_tag != 29) || e.source_section == 15 || specialist(i))
            continue;
        men.push_back(i);
    }
    for (std::size_t i = 0; i < all.size() && men.size() < 50; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.custody || e.arrested ||
            e.aboard || e.raw_tag != 29)
            continue;
        e.gang = gi;
        men.push_back(i);
    }
    if (men.size() < 50u) return false;
    while (men.size() > 50u) {
        w.dismiss(men.back());
        men.pop_back();
    }
    all[b1 - 1].alive = false;
    w.debug_set_gang_cash(g, 118541);
    for (const std::size_t i : men) {
        Entity& e = all[i];
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        e.lt_armory = {};
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        e.held_list = false;
        e.parked = false;
    }
    for (std::size_t k = 0; k < 50; ++k) {
        Entity& e = all[men[k]];
        if (k < 7) {
            e.raw_tag = 28;
            e.type_index = 31;
        } else if (k < 44) {
            e.raw_tag = 29;
            e.type_index = 29;
            e.crew_leader_index1 = static_cast<std::uint32_t>(men[(k - 7) % 7]) + 1;
        } else {
            e.raw_tag = 28;
            e.type_index = 28;
        }
    }
    for (std::size_t k = 0; k < 3; ++k) all[men[k]].loyalty = 200;
    for (std::size_t k = 7; k < 32; ++k) all[men[k]].loyalty = 200;
    st.heir = men[40];
    all[st.heir].intelligence = 250;
    return true;
}

}  // namespace

// A lieutenant's weekly 0x48E140 routes a held man of his +0x114 staff to his +0x1E0
// (step 4, @0x48EA3E): he is reset this week (his +0x114 vt+0x50 runs first), keeps his crew
// link and is on no pool. The next weekly's Walk B (@0x48E656-@0x48E871) takes a man still held
// to +0x15C with no reset and +0xC0 / +0xBC := 0; once freed the +0x15C walk pools him.
GOC_TEST(w51l25_held_staff_goes_to_1e0_then_15c) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t m = st.men[7];   // under men[0]
    all[m].head_index1 = static_cast<std::uint32_t>(lt) + 1;   // on his +0x114
    all[m].arrested = true;
    const int age0 = all[m].age_base;

    w->debug_run_weekly_crew_morale();   // rollover 1
    EXPECT(all[m].held_list);
    EXPECT(!all[m].parked);
    EXPECT_EQ(all[m].crew_leader_index1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT_EQ(all[m].head_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[m].age_base), age0 + 1);   // reset this week

    w->debug_run_weekly_crew_morale();   // rollover 2: Walk B
    EXPECT(!all[m].held_list);
    EXPECT(all[m].parked);
    EXPECT_EQ(all[m].crew_leader_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[m].age_base), age0 + 1);   // no reset

    all[m].arrested = false;
    w->debug_run_weekly_crew_morale();   // rollover 3: freed, the +0x15C walk pools him
    EXPECT(!all[m].parked);
    EXPECT(!all[m].held_list);
    EXPECT_EQ(static_cast<int>(all[m].age_base), age0 + 2);
}

// Walk A. A man on the +0x1E0 who is free by the next weekly leaves it for the team
// (head link cleared) and takes his reset.
GOC_TEST(w51l25_freed_1e0_man_returns_to_the_team_and_resets) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t m = st.men[7];
    all[m].held_list = true;   // staged on the list as a previous weekly left him
    const int age0 = all[m].age_base;
    w->debug_run_weekly_crew_morale();
    EXPECT(!all[m].held_list);
    EXPECT(!all[m].parked);
    EXPECT_EQ(all[m].crew_leader_index1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT_EQ(static_cast<int>(all[m].age_base), age0 + 1);
}

// A held man on the lieutenant's team proper (+0x1A0, no head link) is reset by step 1
// (0x48E140 f.302-f.329) and stays on the team: Walk B never parks him.
GOC_TEST(w51l25_team_man_held_on_1a0_stays_and_resets) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t m = st.men[7];
    all[m].arrested = true;   // head_index1 == 0
    const int age0 = all[m].age_base;
    w->debug_run_weekly_crew_morale();
    EXPECT(!all[m].held_list);
    EXPECT(!all[m].parked);
    EXPECT_EQ(all[m].crew_leader_index1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT_EQ(static_cast<int>(all[m].age_base), age0 + 1);
}

// An arrested head's weekly. A held head under the lieutenant is re-made a hood on the
// +0x1E0 (@0x48EFBA-@0x48EFC4: his crew link kept) and his held man goes there too.
GOC_TEST(w51l25_held_head_is_remade_on_1e0) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t head = st.men[44];
    const std::size_t m = st.men[14];   // under men[0]
    all[head].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    all[head].arrested = true;
    all[m].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[m].arrested = true;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(all[head].raw_tag), 29);
    EXPECT(all[head].held_list);
    EXPECT_EQ(all[head].crew_leader_index1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT(all[m].held_list);
    EXPECT_EQ(all[m].head_index1, 0u);
}

// The survive path's release (0x6D6DA0 -> 0x48D8F0 -> 0x4D9720 on each head). A man of a
// head's +0x114 who is held is the POOL's (no held test), not +0x15C; only a +0x1E0 man parks.
GOC_TEST(w51l25_release_pools_a_heads_held_man_and_parks_a_1e0_man) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t head = st.men[44];
    const std::size_t crew = st.men[14];    // under men[0], on the head's +0x114
    const std::size_t lst = st.men[21];     // under men[0], on the +0x1E0
    all[head].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    all[crew].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[crew].arrested = true;
    all[lst].held_list = true;
    all[lst].arrested = true;

    w->debug_run_succession();

    EXPECT(w->gangs()[3].active);
    // The survive path's pool: the crew man is released to the pool, never parked.
    EXPECT(!all[crew].parked);
    EXPECT(!all[crew].held_list);
    EXPECT_EQ(all[crew].crew_leader_index1, 0u);
    EXPECT(!all[lst].held_list);
    EXPECT(all[lst].parked || all[lst].gang != 3);   // +0x15C, or left with the share
}

// Entity::held_list is saved (GOCS v133 tail, sparse).
GOC_TEST(w51l25_held_list_round_trips_the_save) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    all[st.men[7]].held_list = true;
    all[st.men[8]].held_list = true;
    const std::string tmp = (fs::temp_directory_path() / "w51l25_held.goc").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = l25_scene("Scene1");
    EXPECT(fresh.has_value());
    if (!fresh) return;
    EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
    auto& all2 = l25_people(*fresh);
    EXPECT(all2[st.men[7]].held_list);
    EXPECT(all2[st.men[8]].held_list);
    EXPECT(!all2[st.men[9]].held_list);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x6D1410 f.375-f.383: the old command's five cell lists are sorted by the distance from its HQ
// point (0x60ACF0), nearest first.
GOC_TEST(w51l25_succession_cell_lists_run_nearest_the_old_hq_first) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = 3;
    const auto lists = w->debug_succession_sorted_cells(g);
    const int hx = static_cast<std::uint8_t>(w->gangs()[g].hq_col);
    const int hy = static_cast<std::uint8_t>(w->gangs()[g].hq_row);
    std::size_t total = 0;
    for (const auto& l : lists) {
        total += l.size();
        double prev = -1;
        for (const std::uint32_t c : l) {
            const double dx = 96.0 * (static_cast<int>(c & 0xFF) - hx);
            const double dy = 96.0 * (static_cast<int>((c >> 16) & 0xFF) - hy);
            const double d = std::floor(std::sqrt(dx * dx + dy * dy));
            EXPECT(d >= prev);
            prev = d;
        }
    }
    std::printf("  g3: %zu cells in the five lists (legal %zu, premises %zu)\n", total,
                lists[0].size(), lists[1].size());
    EXPECT(total > 3);
}

// Case B: no first successor (every pool man resentful, so the pool all goes to the
// second) and Block == g (slot g - 1 dead): the second is stored into slot g itself and the gang
// survives as the second successor, with the old command's cash and the cells' rest.
GOC_TEST(w51l25_second_successor_takes_its_own_slot_when_no_first) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    // Gang 3 in slot 3 with slot 2 dead: Block = 2 + 1 = 3 = g.
    w->debug_set_gang_active(2, false);
    for (const std::size_t i : st.men) {
        all[i].loyalty = 100;
        all[i].attitude_hostility[3] = 250;
        all[i].attitude_fear[3] = 0;
    }
    const std::int64_t cash0 = w->gangs()[3].cash;
    w->debug_run_succession();
    std::printf("  g3 active %d, boss %u (heir %zu), cash %lld\n", w->gangs()[3].active ? 1 : 0,
                w->designated_boss_index1(3), st.heir + 1,
                static_cast<long long>(w->gangs()[3].cash));
    EXPECT(w->gangs()[3].active);
    EXPECT_EQ(w->designated_boss_index1(3), static_cast<std::uint32_t>(st.heir) + 1);
    EXPECT_EQ(static_cast<int>(all[st.heir].raw_tag), 31);
    EXPECT_EQ(all[st.heir].gang, 3);
    EXPECT(w->gangs()[3].cash > 0 && w->gangs()[3].cash <= cash0);
}

// 0x5A18C0 L93 keeps the id; the ctor values (tip marks, bout outcome, holder, +0xB8 bit 1) and
// the vt+0x78 baseline are the new class's.
GOC_TEST(w51l25_remade_record_keeps_id_and_takes_ctor_values) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t i = st.men[44];   // a head
    Entity& e = all[i];
    const auto id0 = e.id;
    e.tip_marks = 3;
    e.beaten = 2;
    e.held_by1 = 9;
    e.order_ended = false;
    for (int k = 0; k < 4; ++k) {
        e.attitude_hostility[static_cast<std::size_t>(k)] = 128;
        e.attitude_fear[static_cast<std::size_t>(k)] = 128;
        e.attitude_crime[static_cast<std::size_t>(k)] = 77;
    }
    w->remake_person(i, 29);
    EXPECT_EQ(all[i].id, id0);
    EXPECT_EQ(static_cast<int>(all[i].tip_marks), 0);
    EXPECT_EQ(static_cast<int>(all[i].beaten), 0);
    EXPECT_EQ(all[i].held_by1, 0u);
    EXPECT(all[i].order_ended);
    const std::array<std::uint8_t, 4> hood = all[i].attitude_crime;
    for (int k = 0; k < 4; ++k) EXPECT(hood[static_cast<std::size_t>(k)] != 77);
    // Class 28's baseline is 50 where the hood's is Constants[69]; class 31's is 10 (as bytes).
    w->remake_person(i, 28);
    const std::array<std::uint8_t, 4> head28 = all[i].attitude_crime;
    w->remake_person(i, 31);
    const std::array<std::uint8_t, 4> lt31 = all[i].attitude_crime;
    for (std::size_t k = 0; k < 4; ++k) {
        EXPECT_EQ(static_cast<int>(static_cast<std::uint8_t>(lt31[k] - head28[k])),
                  static_cast<int>(static_cast<std::uint8_t>(10 - 50)));
        EXPECT_EQ(static_cast<int>(static_cast<std::uint8_t>(head28[k] - hood[k])),
                  static_cast<int>(static_cast<std::uint8_t>(head28[0] - hood[0])));
    }
}

// 0x6DBC70 does not walk +0x1BC, +0x27C or a man on no list: a posted manager keeps his place, a
// section-15 tag-28 record is not moved; the roster runs the pool, +0x15C, then the lieutenants
// with their men (+0x1A0, +0x1E0) and heads (each head's crew right after him).
GOC_TEST(w51l25_hq_move_roster_order_and_exclusions) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t lt = st.men[0];
    const std::size_t head = st.men[44];
    const std::size_t crew = st.men[14];   // under men[0]
    const std::size_t held = st.men[21];   // under men[0]
    const std::size_t pool = st.men[40];   // pool hood: no crew
    const std::size_t parked = st.men[41];
    all[pool].crew_leader_index1 = 0;
    all[parked].crew_leader_index1 = 0;
    all[parked].parked = true;
    all[head].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    all[crew].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[held].held_list = true;
    const std::size_t sec15 = st.men[45];
    all[sec15].source_section = 15;   // a tag-28 record on no list
    const auto r = w->debug_hq_move_roster(3);
    const auto at = [&](std::size_t i) {
        const auto it = std::find(r.begin(), r.end(), i);
        return it == r.end() ? SIZE_MAX : static_cast<std::size_t>(it - r.begin());
    };
    EXPECT(at(pool) != SIZE_MAX);
    EXPECT(at(parked) != SIZE_MAX);
    EXPECT(at(pool) < at(parked));
    EXPECT(at(parked) < at(lt));
    EXPECT(at(lt) < at(held));
    EXPECT(at(held) < at(head));
    EXPECT_EQ(at(crew), at(head) + 1);
    EXPECT_EQ(at(sec15), SIZE_MAX);
    EXPECT_EQ(at(w->designated_boss_index1(3) - 1), SIZE_MAX);
}

// 0x6CFB30: probe, every stock HQ cell passes its own check (a type-2 premises of the
// gang at works state 0), so a plain rollover never kills a boss.
GOC_TEST(w51l25_stock_hqs_pass_the_rollover_hq_check) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* scene : {"Scene1", "Scene2", "Scene3"}) {
        auto w = l25_scene(scene);
        if (!w || !w->grid()) continue;
        for (std::size_t g = 0; g < 4 && g < w->gangs().size(); ++g) {
            if (!w->gangs()[g].active) continue;
            const auto* c = w->grid()->at(static_cast<std::uint32_t>(w->gangs()[g].hq_col),
                                          static_cast<std::uint32_t>(w->gangs()[g].hq_row));
            std::printf("  %s g%zu HQ (%d,%d): type %d premises %d status %d\n", scene, g,
                        w->gangs()[g].hq_col, w->gangs()[g].hq_row, c ? c->type : -1,
                        c && c->premises ? 1 : 0, c && c->premises ? c->premises->status : -1);
            EXPECT(w->debug_weekly_hq_check(g));
        }
    }
}

// 0x4C3AA0 f.35-f.39 / 0x460300 f.72-f.78: a list man's weekly deletes his order ahead of every
// test, a non-auto GoTo (the flee host GoTo, a look Kill's kind) included. A man with no employer
// (PAY1) is on no list: nobody walks him, his order stays.
GOC_TEST(w51l25_rollover_deletes_a_list_mans_non_auto_order) {
    if (!l25_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l25_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    L25Stage st;
    EXPECT(l25_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = l25_people(*w);
    const std::size_t m = st.men[20];
    const std::size_t nm = st.men[22];
    all[nm].no_employer = true;   // an employer-less unit: on no gang list
    for (const std::size_t i : {m, nm}) {
        Order o;
        o.kind = OrderKind::GoTo;
        o.flags = goc::core::kOrderPlanned | goc::core::kOrderNoDistract;
        o.dest_col = static_cast<std::uint16_t>(all[i].fine_col + 3);
        o.dest_row = all[i].fine_row;
        w->orders().assign(i, o);
        EXPECT(w->orders().queue(i) && w->orders().queue(i)->has_current());
    }
    w->debug_run_weekly_crew_morale();
    EXPECT(!(w->orders().queue(m) && w->orders().queue(m)->has_current()));
    EXPECT(w->orders().queue(nm) && w->orders().queue(nm)->has_current());
}
