// (player report 2026-12-08): ONE crew list (a head's retail +0x114, the
// persons whose +0xBC names him: core/entity/crew_list.h) for the crime filer 0x4DB700, the
// class-29 challenge forward 0x6F8F90 and the crew holds / banks (0x4D9FB0,
// 0x746950 case 3, 0x7425E0).
//  - The record's end 0x4C5D70 only marks the men (+0xB8 |= 2): a man with nothing more of
//    his own stays on the head's +0x114 until the lieutenant weekly 0x48E140, so a later
//    arrest of the head still holds him (the recode read Entity::squad there, emptied when the
//    record ended, and held nobody).
//  - A man who goes on with a record of his own heads his own row: the regroup 0x495C00 takes
//    him off the old head's +0x114 (0x4D9C20's copy +0xBC := 0), so a later
//    challenge of him no longer hands the old head (and the old head's crew) to the police,
//    and the old head's crimes no longer name him.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/entity/crew_list.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;

namespace {

std::optional<goc::core::World> ma_scene1() {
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

std::uint32_t i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

int ma_human(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

std::size_t ma_first(const EntityStore& ents, std::uint8_t tag) {
    for (std::size_t i = 0; i < ents.all().size(); ++i)
        if (ents.all()[i].kind == EntityKind::Person && ents.all()[i].alive &&
            ents.all()[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

// The human gang's on-map class-29 hoods, store order.
std::vector<std::size_t> ma_hoods(const EntityStore& ents, int g) {
    std::vector<std::size_t> v;
    for (std::size_t i = 0; i < ents.all().size(); ++i) {
        const Entity& e = ents.all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 29 &&
            e.gang == g && !e.arrested && !e.custody)
            v.push_back(i);
    }
    return v;
}

// A walkable street cell with another one `d` cells east (the constable and the man).
bool ma_street_pair(goc::core::World& w, int d, int& c0, int& r0) {
    const auto& g = *w.grid();
    auto& mv = w.movement();
    const int W = static_cast<int>(g.width() * 5u), H = static_cast<int>(g.height() * 5u);
    for (int r = 20; r < H - 20; ++r)
        for (int c = 20; c < W - 20; ++c) {
            const auto* a = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (!a || a->type != 0 || !mv.walkable(c, r)) continue;
            bool line = true;
            for (int k = 1; k <= d && line; ++k) {
                const auto* b =
                    g.at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                line = b && b->type == 0 && mv.walkable(c + k, r);
            }
            if (!line) continue;
            c0 = c;
            r0 = r;
            return true;
        }
    return false;
}

// The beat constable at (c0, r0), on a Patrol, no payroll, no fear: the man one cell east is
// challenged (jt1_squad_challenge_takes_the_man_it_sees's staging).
std::size_t ma_beat_cop(goc::core::World& w, EntityStore& ents, int hg, int c0, int r0) {
    const std::size_t cop = ma_first(ents, 17);
    if (cop == SIZE_MAX) return cop;
    auto& all = ents.all_mutable();
    all[cop].fine_col = static_cast<std::uint16_t>(c0);
    all[cop].fine_row = static_cast<std::uint16_t>(r0);
    all[cop].sub_x = 48;
    all[cop].sub_y = 48;
    all[cop].payroll_flags = 0;
    all[cop].attitude_hostility[static_cast<std::size_t>(hg)] = 0;
    all[cop].attitude_fear[static_cast<std::size_t>(hg)] = 0;
    w.orders().clear(cop);
    Order beat;
    beat.kind = OrderKind::Patrol;
    beat.flags = goc::core::kOrderAutoIssued;
    beat.patrol_radius = 6;
    w.orders().assign(cop, beat);
    return cop;
}

void ma_place(Entity& e, int c, int r) {
    e.fine_col = static_cast<std::uint16_t>(c);
    e.fine_row = static_cast<std::uint16_t>(r);
    e.sub_x = 48;
    e.sub_y = 48;
}

}  // namespace

// Retail keeps the list: a class-28 head whose record is over (Entity::squad empty, his men
// still naming him on +0xBC) is taken for one of his men, and the submit's crew hold 0x4D9FB0
// holds every man of his +0x114, the far one included.
GOC_TEST(massarrest_head_taken_after_the_record_still_holds_his_listed_men) {
    auto w = ma_scene1();
    if (!w || !w->grid()) { std::printf("  (skipped: no install)\n"); return; }
    auto& ents = const_cast<EntityStore&>(w->entities());
    const int hg = ma_human(*w);
    const std::vector<std::size_t> hoods = ma_hoods(ents, hg);
    int c0 = 0, r0 = 0;
    EXPECT(hoods.size() >= 3);
    EXPECT(ma_street_pair(*w, 3, c0, r0));
    if (hoods.size() < 3) return;
    const std::size_t head = hoods[0], near_man = hoods[1], far_man = hoods[2];
    const std::size_t cop = ma_beat_cop(*w, ents, hg, c0, r0);
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    for (std::size_t i : {head, near_man, far_man}) {
        w->orders().clear(i);
        all[i].weapon = 0;   // unarmed: the vt+0x104 score is 161, he submits
        all[i].squad.clear();
        all[i].squad_leader1 = 0;
        all[i].head_index1 = 0;
    }
    all[head].raw_tag = 28;   // a class-28 head (0x4D9C20)
    all[head].type_index = 28;
    all[near_man].head_index1 = i1(head);
    all[far_man].head_index1 = i1(head);
    ma_place(all[near_man], c0 + 1, r0);
    all[near_man].wanted = true;
    EXPECT_EQ(goc::core::crew_list(all, i1(head)).size(), 2u);
    EXPECT(w->debug_police_challenge(cop, near_man));
    const auto* q = w->orders().queue(cop);
    const Order* cur = q ? q->current() : nullptr;
    EXPECT(cur && cur->kind == OrderKind::ArrestEscort);
    EXPECT(cur && cur->target_index1 == i1(head));   // 0x6F8F90: his +0xBC answers
    EXPECT(all[near_man].arrested);
    EXPECT(all[far_man].arrested);   // the far man is on the list: held (was: not)
}

// A man who goes on with a record of his own leaves the head (0x495C00): after the
// squad's record ends he names no head, the old head's crime does not name him, and a
// challenge of him takes him, not the old head. A squad man with nothing of his own stays.
// (lane teamsched) re-stage: the record and his own one sit in the team's row table
// (the recode no longer pre-queues them on the men); the record's end hands back (0x4DBF10 ->
// 0x495770: the rows of the head and his +0x114 men -> 0) and the team tick's 0x496310 hands
// `own` his record, whose 0x495C00 takes him off the old head's list. Was: the head's queued
// crew-1 order let the squad go (the DSP1 hold_for_squad arm, removed).
GOC_TEST(massarrest_member_on_his_own_record_leaves_the_old_head) {
    auto w = ma_scene1();
    if (!w || !w->grid()) { std::printf("  (skipped: no install)\n"); return; }
    w->reanchor_systems();
    auto& ents = const_cast<EntityStore&>(w->entities());
    const int hg = ma_human(*w);
    const std::vector<std::size_t> hoods = ma_hoods(ents, hg);
    EXPECT(hoods.size() >= 3);
    if (hoods.size() < 3) return;
    const std::size_t lead = hoods[0], own = hoods[1], idle = hoods[2];
    auto& all = ents.all_mutable();
    std::uint32_t team = 0;
    for (std::size_t i = 0; i < all.size() && team == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == hg &&
            all[i].raw_tag == 28 && all[i].type_index == 31)
            team = i1(i);
    EXPECT(team != 0);
    if (team == 0) return;
    for (std::size_t i : {lead, own, idle}) {
        w->orders().clear(i);
        all[i].head_index1 = 0;
        all[i].squad.clear();
        all[i].squad_leader1 = 0;
        all[i].crew_leader_index1 = team;
        ma_place(all[i], all[lead].fine_col, all[lead].fine_row);
    }
    // The squad's record (a crew-2 Guard on the rows of `lead` and `own`, with `idle` riding
    // along), then a crew-1 Guard of `own`'s own in his row's next slot.
    Order rec;
    rec.kind = OrderKind::GuardPosition;
    rec.dest_col = all[lead].fine_col;
    rec.dest_row = all[lead].fine_row;
    rec.crew = 2;
    rec.serial = 4601;
    Order mine = rec;
    mine.crew = 1;
    mine.serial = 4602;
    goc::core::TeamSchedule ts;
    ts.gang = hg;
    ts.head1 = team;
    ts.rows.resize(2);
    ts.rows[0].man1 = i1(lead);
    ts.rows[1].man1 = i1(own);
    ts.rows[0].state = ts.rows[1].state = goc::core::kRowHanded;
    goc::core::TeamRecord r0, r1;
    r0.c.order = rec;
    r0.handed = true;
    r1.c.order = mine;
    ts.recs = {r0, r1};
    ts.rows[0].slot[0] = 1;
    ts.rows[1].slot[0] = 1;
    ts.rows[1].slot[1] = 2;
    w->team_schedules_mutable().clear();
    w->team_schedules_mutable().push_back(ts);
    w->orders().assign(lead, goc::core::booked_order(rec));
    w->orders().form_squad(lead, {i1(own), i1(idle)}, ents);
    EXPECT_EQ(all[own].head_index1, i1(lead));   // @0x491362
    EXPECT_EQ(all[idle].head_index1, i1(lead));
    EXPECT_EQ(all[lead].squad.size(), 2u);
    // The squad's record ends.
    EXPECT(w->orders().cancel_current(lead));
    w->debug_run_ticks(8);
    const goc::core::OrderQueue* q = w->orders().queue(own);
    EXPECT(q && q->current() && q->current()->serial == 4602);   // 0x496310: his own record
    EXPECT_EQ(all[own].head_index1, 0u);           // 0x495C00: off the old +0x114
    EXPECT_EQ(all[idle].head_index1, i1(lead));    // 0x4C5D70: still listed
    const std::vector<std::uint32_t> crew = goc::core::crew_list(all, i1(lead));
    EXPECT_EQ(crew.size(), 1u);
    EXPECT(crew.size() == 1u && crew[0] == i1(idle));
}
