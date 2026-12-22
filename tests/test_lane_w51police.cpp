// POLICE (police cluster). Phase 1 = A, the squad objects:
//   0x748A60 / 0x519900 head promotion, 0x7425E0 disband demotion (0x519950), 0x7450F0 head death.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/police/justice.h"
#include "core/police/payroll.h"
#include "core/rng/rng.h"
#include "core/police/police_squad.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace {
namespace fs = std::filesystem;
using namespace goc::core;

struct Dept {
    EntityStore ents;
    PoliceSquads sq;
    std::size_t add(std::uint8_t tag, int gang = -1) {
        Entity e;
        e.id = 7000u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.gang = gang;
        e.police_stats = {10, 20, 30, 9};
        e.attitude_hostility = {100, 110, 120, 130};
        e.attitude_fear = {40, 50, 60, 70};
        ents.add(e);
        return ents.size() - 1;
    }
    std::size_t constable() {
        const std::size_t i = add(17);
        sq.pool().push_back(static_cast<std::uint32_t>(i) + 1);
        return i;
    }
};

std::optional<World> pol_scene1() {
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
const goc::data::EconomicsTable* pol_econ() {
    static const std::optional<goc::data::EconomicsTable> table = [] {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
        if (!f) return std::optional<goc::data::EconomicsTable>{};
        const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                            std::istreambuf_iterator<char>()};
        const auto dec = goc::data::xtx_decode(raw);
        return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }();
    return table ? &*table : nullptr;
}
}  // namespace

// 0x748A60 -> 0x519900 / 0x74A8D0: class 18, only +0x70 / +0x73 of the stats copied (so +0x71 /
// +0x72 stay at the ctor's zero), the payroll mask clear, the squeal bytes h - f - 6 (0x74A900).
GOC_TEST(w51_102_squad_head_is_class18_with_zeroed_skills) {
    Dept d;
    const std::size_t a = d.constable(), b = d.constable();
    d.ents.all_mutable()[a].payroll_flags = 0x5;
    EXPECT(promote_to_squad_head(d.ents, d.sq, a, SquadList::Guard));
    const Entity& h = d.ents.all()[a];
    EXPECT_EQ(h.raw_tag, 18);
    EXPECT_EQ(h.police_stats[0], 10);
    EXPECT_EQ(h.police_stats[1], 0);
    EXPECT_EQ(h.police_stats[2], 0);
    EXPECT_EQ(h.police_stats[3], 9);
    EXPECT_EQ(h.payroll_flags, 0);
    EXPECT_EQ(h.squad_index1, 0u);
    for (int k = 0; k < 4; ++k)
        EXPECT_EQ(h.attitude_crime[k], static_cast<std::uint8_t>(h.attitude_hostility[k] -
                                                                  h.attitude_fear[k] - 6));
    EXPECT_EQ(d.sq.pool().size(), 1u);
    EXPECT_EQ(d.sq.pool()[0], static_cast<std::uint32_t>(b) + 1);
    EXPECT(d.sq.find(static_cast<std::uint32_t>(a) + 1) != nullptr);
    // A head cannot be promoted twice and a squad man cannot be a head.
    EXPECT(!promote_to_squad_head(d.ents, d.sq, a, SquadList::Post));
}

// 0x7425E0's disband arm: 0x519950 makes a class-17 record (skills stay 0, 200 + h - f), the
// members leave the squad (+0x88 := 0); head and men go to the pool tail in that order.
GOC_TEST(w51_102_disband_demotes_head_and_keeps_zero_skills) {
    Dept d;
    const std::size_t h = d.constable(), m1 = d.constable(), m2 = d.constable(), r = d.constable();
    EXPECT(promote_to_squad_head(d.ents, d.sq, h, SquadList::Backup));
    EXPECT(squad_add_member(d.ents, d.sq, h, m1));
    EXPECT(squad_add_member(d.ents, d.sq, h, m2));
    EXPECT_EQ(d.ents.all()[m1].squad_index1, static_cast<std::uint32_t>(h) + 1);
    EXPECT_EQ(d.sq.pool().size(), 1u);
    EXPECT(demote_squad_head(d.ents, d.sq, h));
    const Entity& e = d.ents.all()[h];
    EXPECT_EQ(e.raw_tag, 17);
    EXPECT_EQ(e.police_stats[1], 0);
    EXPECT_EQ(e.police_stats[2], 0);
    EXPECT_EQ(e.payroll_flags, 0);
    for (int k = 0; k < 4; ++k)
        EXPECT_EQ(e.attitude_crime[k], static_cast<std::uint8_t>(200 + e.attitude_hostility[k] -
                                                                  e.attitude_fear[k]));
    EXPECT_EQ(d.ents.all()[m1].squad_index1, 0u);
    EXPECT_EQ(d.ents.all()[m2].squad_index1, 0u);
    const std::vector<std::uint32_t> want{static_cast<std::uint32_t>(r) + 1,
                                          static_cast<std::uint32_t>(h) + 1,
                                          static_cast<std::uint32_t>(m1) + 1,
                                          static_cast<std::uint32_t>(m2) + 1};
    EXPECT(d.sq.pool() == want);
    EXPECT_EQ(d.sq.total_squads(), 0u);
}

// 0x579850. The first matching bit is in another region.
// The mean of (3,1) and (7,1) is (5,1), hence region 8.
GOC_TEST(ext5_head_death_uses_current_then_last_queued_patrol) {
    // Modes 4/5 leave an empty second Patrol. The prior region
    // (1,0) becomes (0,0) at 0x579850.
    for (unsigned mode = 0; mode < 7; ++mode) {
        Dept d;
        const auto h = d.constable(), m = d.constable();
        EXPECT(promote_to_squad_head(d.ents, d.sq, h, SquadList::Patrol));
        EXPECT(squad_add_member(d.ents, d.sq, h, m));
        auto* s = d.sq.find(static_cast<std::uint32_t>(h) + 1);
        EXPECT(s != nullptr);
        if (!s) return;
        s->rec_col = 0x8000;
        s->rec_row = mode == 5 ? 0 : 8;
        Order local;
        local.kind = OrderKind::Patrol;
        local.area.resize(40,32);
        local.area.set(3,1);
        local.area.set(7,1);
        Order other = local;
        other.area.clear_bit(7,1);
        if (mode >= 4) other.area.clear_bit(3,1);
        OrderSystem os;
        os.bind(d.ents, true);
        os.clear(h);
        // Mode 6: a first empty Patrol. 0x745392 supplies stale
        // (-1, 5675150), outside every valid region even after /4.
        os.assign(h, mode == 6 ? other : mode == 0 ? local : Order{});
        if (mode != 3) {
            os.assign(h, mode == 1 ? other : local);
            os.assign(h, mode == 1 ? local : other);
        }
        d.ents.all_mutable()[h].alive = false;
        const auto heir = squad_head_died(d.ents, d.sq, h, os.queue(h));
        EXPECT_EQ(heir, m + 1);
        if (!heir) return;
        os.inherit_police_orders(h, m);
        const auto* promoted = d.sq.find(heir);
        EXPECT(promoted && promoted->rec_row == (mode < 2 ? 8 : mode == 5 ? 0 : 0xffff));
        EXPECT(!os.queue(h)->has_current());
        EXPECT(os.queue(m)->current() && os.queue(m)->current()->kind ==
               (mode == 0 || mode == 6 ? OrderKind::Patrol : OrderKind::Stand));
        EXPECT_EQ(os.queue(m)->pending_count(), mode == 3 ? 0u : 2u);
    }
}

// 0x7450F0: the first live member becomes the head in the old head's list slot; members are
// re-linked, the car and captive move, the crime is not carried.
GOC_TEST(w51_102_head_death_promotes_the_first_live_member) {
    Dept d;
    const std::size_t g = d.constable(), h = d.constable(), dead = d.constable(), m = d.constable(),
                      m2 = d.constable();
    EXPECT(promote_to_squad_head(d.ents, d.sq, g, SquadList::Patrol));
    EXPECT(promote_to_squad_head(d.ents, d.sq, h, SquadList::Patrol));
    EXPECT(squad_add_member(d.ents, d.sq, h, dead));
    EXPECT(squad_add_member(d.ents, d.sq, h, m));
    EXPECT(squad_add_member(d.ents, d.sq, h, m2));
    PoliceSquad* s = d.sq.find(static_cast<std::uint32_t>(h) + 1);
    s->car_index1 = 77;
    s->captive_index1 = 78;
    s->crime_serial = 79;
    // 0x579850: the beat is [h,g], opposite to the department list.
    s->rec_col = 0x8000;
    s->rec_row = 7;
    auto* other = d.sq.find(static_cast<std::uint32_t>(g) + 1);
    other->rec_col = 0x8001;
    other->rec_row = 7;
    d.ents.all_mutable()[m].police_offer_mask = 2;
    d.ents.all_mutable()[h].alive = false;
    d.ents.all_mutable()[dead].alive = false;
    const std::uint32_t n = squad_head_died(d.ents, d.sq, h);
    EXPECT_EQ(n, static_cast<std::uint32_t>(m) + 1);
    EXPECT_EQ(d.ents.all()[m].raw_tag, 18);
    EXPECT_EQ(d.ents.all()[m].squad_index1, 0u);
    EXPECT_EQ(d.ents.all()[m].police_stats[1], 0);
    EXPECT_EQ(d.ents.all()[m2].squad_index1, n);
    EXPECT(d.sq.find(static_cast<std::uint32_t>(h) + 1) == nullptr);
    const auto& lst = d.sq.squads(SquadList::Patrol);
    EXPECT_EQ(lst.size(), 2u);                       // the slot after `g` is kept
    EXPECT_EQ(lst[1].head_index1, n);
    EXPECT_EQ(lst[0].rec_col, 0x8000);
    EXPECT_EQ(lst[1].rec_col, 0x8001);
    EXPECT_EQ(lst[1].rec_row, 7);
    EXPECT_EQ(d.ents.all()[m].police_offer_mask, 0);
    EXPECT_EQ(lst[1].car_index1, 77u);
    EXPECT_EQ(lst[1].captive_index1, 78u);
    EXPECT_EQ(lst[1].crime_serial, 0u);              // not carried
    // Re-link every remaining member (a dead one stays listed; the new head is out).
    EXPECT_EQ(lst[1].members.size(), 2u);
    EXPECT_EQ(lst[1].members[0], static_cast<std::uint32_t>(dead) + 1);
    EXPECT_EQ(lst[1].members[1], static_cast<std::uint32_t>(m2) + 1);
    // No live member: the squad is gone.
    const std::size_t h2 = d.constable(), x = d.constable();
    EXPECT(promote_to_squad_head(d.ents, d.sq, h2, SquadList::Post));
    EXPECT(squad_add_member(d.ents, d.sq, h2, x));
    d.ents.all_mutable()[h2].alive = false;
    d.ents.all_mutable()[x].alive = false;
    EXPECT_EQ(squad_head_died(d.ents, d.sq, h2), 0u);
    EXPECT_EQ(d.sq.squads(SquadList::Post).size(), 0u);
}

// Retail's old record stays in memory and a lawyer's +0xCC node that names it keeps naming it
// (0x75D6E0 / 0x75DA90 walk by pointer): the promoted man is not on the payroll any more, his
// detached copy is.
GOC_TEST(w51_102_promoting_a_bribed_constable_strands_his_payroll_node) {
    Dept d;
    const std::size_t lawyer = d.add(29, 0);
    const std::size_t c = d.constable();
    EXPECT(payroll_enlist(d.ents.all_mutable()[lawyer], c, d.ents));
    EXPECT_EQ(d.ents.all()[c].payroll_flags & 1, 1);
    const std::size_t before = d.ents.size();
    EXPECT(promote_to_squad_head(d.ents, d.sq, c, SquadList::Guard));
    EXPECT_EQ(d.ents.size(), before + 1);
    EXPECT_EQ(d.ents.all()[c].payroll_flags, 0);
    const Entity& l = d.ents.all()[lawyer];
    EXPECT_EQ(l.payroll.size(), 1u);
    const std::size_t named = l.payroll[0].officer_index1 - 1;
    EXPECT(named != c);
    const Entity& old = d.ents.all()[named];
    EXPECT(old.detached);
    EXPECT(!old.on_map());
    EXPECT_EQ(old.raw_tag, 17);
    EXPECT_EQ(old.payroll_flags & 1, 1);
    // The weekly retainer keeps acting on the record retail left behind.
    const std::int64_t paid = payroll_weekly_retainer(d.ents.all_mutable()[lawyer], 100000, d.ents);
    EXPECT(paid > 0);
    // An unbribed man mints nothing.
    const std::size_t c2 = d.constable();
    const std::size_t n = d.ents.size();
    EXPECT(promote_to_squad_head(d.ents, d.sq, c2, SquadList::Guard));
    EXPECT_EQ(d.ents.size(), n);
}

GOC_TEST(w51_102_squads_round_trip_the_save) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<EntityStore&>(w->entities());
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < ents.size() && men.size() < 4; ++i)
        if (ents.all()[i].kind == EntityKind::Person && ents.all()[i].raw_tag == 17 &&
            ents.all()[i].alive)
            men.push_back(i);
    EXPECT_EQ(men.size(), 4u);
    if (men.size() < 4) return;
    PoliceSquads& sq = w->police_squads();
    sq.pool().push_back(static_cast<std::uint32_t>(men[3]) + 1);
    EXPECT(promote_to_squad_head(ents, sq, men[0], SquadList::Patrol));
    EXPECT(squad_add_member(ents, sq, men[0], men[1]));
    EXPECT(squad_add_member(ents, sq, men[0], men[2]));
    sq.find(static_cast<std::uint32_t>(men[0]) + 1)->car_index1 = 5;
    const std::string tmp = goctest::temp_fixture("w51police_squads");
    EXPECT(save_world_state(*w, "Scene1", tmp));
    auto fresh = pol_scene1();
    EXPECT(fresh.has_value());
    if (!fresh) return;
    EXPECT(load_world_state(*fresh, "Scene1", tmp));
    const PoliceSquads& q = fresh->police_squads();
    const PoliceSquad* s = q.find(static_cast<std::uint32_t>(men[0]) + 1);
    EXPECT(s != nullptr);
    if (s) {
        EXPECT(s->list == SquadList::Patrol);
        EXPECT_EQ(s->car_index1, 5u);
        EXPECT_EQ(s->members.size(), 2u);
    }
    EXPECT_EQ(fresh->entities().all()[men[0]].raw_tag, 18);
    EXPECT_EQ(fresh->entities().all()[men[1]].squad_index1, static_cast<std::uint32_t>(men[0]) + 1);
    EXPECT_EQ(q.pool().size(), 1u);
    fs::remove(tmp, ec);
}

// Phase 2 slice (C/D wiring): the post former (0x574DF0, @0x5750F3) and the backup
// former (0x576F50) build squads through promotion and member append; the next rollover disbands
// them (0x7425E0 disband arms), heads back to constables.
GOC_TEST(w51_102_post_and_backup_squads_form_and_disband_at_the_rollover) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_economics_table(pol_econ());
    std::size_t base18 = 0;   // scenario-authored class-18 men (no squad record)
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && e.raw_tag == 18) ++base18;
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const PoliceSquads& sq = w->police_squads();
    const auto& ents = w->entities().all();
    std::size_t formed = 0;
    for (const SquadList l : {SquadList::Post, SquadList::Backup}) {
        for (const PoliceSquad& s : sq.squads(l)) {
            ++formed;
            EXPECT_EQ(ents[s.head_index1 - 1].raw_tag, 18);
            EXPECT_EQ(ents[s.head_index1 - 1].police_stats[1], 0);
            for (const std::uint32_t m : s.members) {
                EXPECT_EQ(ents[m - 1].raw_tag, 17);
                EXPECT_EQ(ents[m - 1].squad_index1, s.head_index1);
            }
        }
    }
    EXPECT(formed > 0);
    EXPECT(!sq.squads(SquadList::Backup).empty());
    // Squads are disbanded and re-formed at each rollover: no head keeps a stale link, and every
    // class-18 man is a head of a listed squad.
    w->debug_run_police_upkeep();
    std::size_t heads = 0;
    for (std::size_t i = 0; i < ents.size(); ++i)
        if (ents[i].kind == EntityKind::Person && ents[i].raw_tag == 18 && !ents[i].detached) {
            ++heads;
        }
    EXPECT_EQ(heads, sq.total_squads() + base18);
}

// A (0x575330 / 0x575F40 f.200-f.480): guard squads (head + members, one per record) and
// the anchor patrol squads (single-man heads) are NOT reset at the rollover; only their size moves
// with the target. The area beats (0x577450) are dismissed and re-formed; each beat head stands on
// a street cell near a block of its order's area (0x74A770: rand(0x1F5) % w, rand(0x1F6) % h until the
// bit; the 0x609550 point search is a named CHOICE).
GOC_TEST(w51_133_guard_and_patrol_squads_persist_and_beats_stand_on_their_area) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_economics_table(pol_econ());
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const PoliceSquads& sq = w->police_squads();
    EXPECT(!sq.squads(SquadList::Guard).empty());
    EXPECT(!sq.squads(SquadList::Patrol).empty());
    // Snapshot the guard squads and the anchor patrol heads.
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> guards;
    for (const PoliceSquad& s : sq.squads(SquadList::Guard)) guards.push_back({s.head_index1, s.members});
    std::vector<std::uint32_t> anchors;
    for (const PoliceSquad& s : sq.squads(SquadList::Patrol))
        if (!(s.rec_col & 0x8000)) anchors.push_back(s.head_index1);   // beats carry bit 0x8000
    EXPECT(!anchors.empty());
    w->debug_run_police_upkeep();
    for (const auto& g : guards) {
        const PoliceSquad* s = sq.find(g.first);
        EXPECT(s != nullptr);
        if (s) EXPECT(s->members == g.second);   // targets unchanged: same head, same men
    }
    for (const std::uint32_t h : anchors) {
        const PoliceSquad* s = sq.find(h);
        EXPECT(s != nullptr);
        if (s) EXPECT(s->members.empty());   // heads with n = 0 members
    }
    // Every beat head stands on a block of its own area.
    const auto& ents = w->entities().all();
    std::size_t beats = 0;
    for (const PoliceSquad& s : sq.squads(SquadList::Patrol)) {
        if (!(s.rec_col & 0x8000)) continue;
        ++beats;
        const Entity& e = ents[s.head_index1 - 1];
        EXPECT_EQ(e.raw_tag, 18);
        const OrderQueue* q = w->orders().queue(s.head_index1 - 1);
        EXPECT(q != nullptr && q->current() != nullptr);
        const Cell* c = w->grid()->at(e.fine_col, e.fine_row);   // set down on a street cell
        EXPECT(c != nullptr && c->type == 0);
    }
    EXPECT(beats > 0);
}

// B (0x577450 f.160-f.963): the beats are dealt by region weight, one gang pass at a time; a
// region flagged by two gangs is trimmed to nothing in the second gang's pass (f.963 share := 0), so
// no beat squad stands on a region any two gangs claim, and the beat total never passes the budget.
GOC_TEST(w51_133_beats_by_region_two_gang_region_ends_empty) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_economics_table(pol_econ());
    w->advance(0.0);
    for (int wk = 0; wk < 2; ++wk) {
        w->debug_run_police_upkeep();
        const PoliceSquads& sq = w->police_squads();
        const CityGrid& g = *w->grid();
        const int rh = static_cast<int>(g.height()) / 4;
        std::size_t beats = 0;
        for (const PoliceSquad& s : sq.squads(SquadList::Patrol)) {
            if (!(s.rec_col & 0x8000)) continue;
            ++beats;
            const int rx = s.rec_row / rh, ry = s.rec_row % rh;
            int flagged = 0;
            for (int gg = 0; gg < 4; ++gg) {
                bool any = false;
                for (int bx = 0; bx < 4; ++bx)
                    for (int by = 0; by < 4; ++by) {
                        const auto* c = g.block_claims(static_cast<std::uint32_t>(rx * 4 + bx),
                                                       static_cast<std::uint32_t>(ry * 4 + by));
                        if (c && (*c)[static_cast<std::size_t>(gg)]) any = true;
                    }
                if (any) ++flagged;
            }
            EXPECT(flagged <= 1);   // the second gang's pass trimmed the region empty
        }
        EXPECT(beats > 0);
        EXPECT(static_cast<int>(beats) <= w->debug_last_patrol_budget());
    }
}

// A (0x575330 f.175-f.316, 0x579AB0): a cell with no record list gets no record; the fire arm
// with the cell's window bit 0x20 (a raided business) re-arms EVERY record of the cell's list (countdown
// 8, target + 2 capped at THIS cell's max), without the bit only the burning cell's own record.
GOC_TEST(w51_133_window_bit_20_bumps_the_whole_record_list_and_unlisted_kinds_have_no_record) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto* econ = pol_econ();
    w->set_economics_table(econ);
    w->advance(0.0);
    w->debug_run_police_upkeep();
    CityGrid* g = const_cast<CityGrid*>(w->grid());
    const auto list_of = [](const Cell& c) {
        if (c.type != 3) return -1;
        switch (c.biz_kind) {
            case 3: case 31: case 33: case 47: case 52: case 65: case 67: case 68: case 102:
            case 115: case 131: case 142: return int(c.biz_kind);
            case 139: return 131;
            default: return -1;
        }
    };
    // No record on an unlisted type-3 kind.
    for (const auto& r : w->police_details()) {
        const Cell* c = g->at(r.col, r.row);
        EXPECT(c != nullptr);
        if (c && c->type == 3) EXPECT(list_of(*c) >= 0);
    }
    // A raided, burning cell A and a far record B of the same list.
    const Cell* a = nullptr;
    const World::PoliceDetailRecord* b = nullptr;
    for (const auto& ra : w->police_details()) {
        if (ra.kind != 1) continue;
        const Cell* ca = g->at(ra.col, ra.row);
        if (!ca || list_of(*ca) < 0) continue;
        for (const auto& rb : w->police_details()) {
            if (rb.kind != 1 || (rb.col == ra.col && rb.row == ra.row)) continue;
            const Cell* cb = g->at(rb.col, rb.row);
            if (!cb || list_of(*cb) != list_of(*ca)) continue;
            if (std::abs(int(rb.col) - int(ra.col)) <= 29 && std::abs(int(rb.row) - int(ra.row)) <= 29)
                continue;   // keep B out of A's fire window
            a = ca;
            b = &rb;
            break;
        }
        if (a) break;
    }
    if (!a || !b) {
        std::printf("  (Scene1 has no pair of far same-list guard records)\n");
        return;
    }
    const std::uint16_t bcol = b->col, brow = b->row;
    const int target_before = b->target;
    const int max_a = econ->rows()[a->biz_kind].max_police_guard;
    const int max_pa = econ->rows()[a->biz_kind].max_police_patrol;
    Cell* ma = const_cast<Cell*>(a);
    ma->order_flags |= 0x20;
    ma->fire_flags = 1;   // a burning block beside A (0x666EA0)
    w->debug_run_police_upkeep();
    const World::PoliceDetailRecord* after = nullptr;
    for (const auto& r : w->police_details())
        if (r.kind == 1 && r.col == bcol && r.row == brow) after = &r;
    EXPECT(after != nullptr);
    if (after) {
        EXPECT_EQ(after->countdown, 8);
        // the guard allocator's arm, then the patrol allocator's (0x575F40 bumps the same list's records
        // again, capped at the patrol max of A's row).
        EXPECT_EQ(after->target, std::min(std::min(target_before + 2, max_a) + 2, max_pa));
    }
}

// C (0x665A90): the entry fight's defender list takes a class 17 only when violent
// and +0x88 == 0 (a squad member joins through his head), and a class-18 head (violent) joins. An
// unarmed intruder (atk 0) falls to the first defender that joins; with none he walks in and strikes.
GOC_TEST(w51_102_enter_building_squad_member_stays_out_and_head_defends) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    struct Leg {
        std::uint8_t tag;
        std::uint32_t squad_index1;
        bool expect_killer_alive;
    };
    const Leg legs[3] = {{17, 0, false}, {17, 1, true}, {18, 0, false}};
    for (const Leg& leg : legs) {
        auto w = pol_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        w->set_economics_table(pol_econ());
        const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
        const auto combat = goc::data::HitDamageTables::load_from_dir(dd);
        const auto crime = goc::data::CrimeTable::load_from_dir(dd);
        if (combat) w->set_combat_tables(&*combat);
        if (crime) w->set_crime_table(&*crime);
        w->advance(0.0);
        auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
        auto& gangs = const_cast<std::vector<GangDef>&>(w->gangs());
        auto& mv = w->movement();
        auto* grid = const_cast<CityGrid*>(w->grid());
        std::size_t killer = SIZE_MAX, vict = SIZE_MAX, cop = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& p = all[i];
            if (p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
            if (killer == SIZE_MAX && p.raw_tag == 29 && p.gang >= 0 && p.gang < 4)
                killer = i;
        }
        EXPECT(killer != SIZE_MAX);
        if (killer == SIZE_MAX) return;
        const int kg = all[killer].gang;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& p = all[i];
            if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || i == killer) continue;
            if (vict == SIZE_MAX && p.raw_tag == 29 && p.gang >= 0 && p.gang != kg) vict = i;
            if (cop == SIZE_MAX && p.raw_tag == 17) cop = i;
        }
        EXPECT(vict != SIZE_MAX && cop != SIZE_MAX);
        if (vict == SIZE_MAX || cop == SIZE_MAX) return;
        Cell* house = nullptr;
        for (auto& c : grid->cells_mutable()) {
            if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (mv.walkable(c.fine_col, c.fine_row)) continue;
            bool doorstep = false;
            for (int dy = -2; dy <= 2 && !doorstep; ++dy)
                for (int dx = -2; dx <= 2 && !doorstep; ++dx)
                    if (mv.walkable(c.fine_col + dx, c.fine_row + dy)) doorstep = true;
            if (doorstep) {
                house = &c;
                break;
            }
        }
        EXPECT(house != nullptr);
        if (!house) return;
        all[vict].raw_tag = 26;   // an accountant never defends
        all[vict].fine_col = house->fine_col;
        all[vict].fine_row = house->fine_row;
        w->orders().clear(vict);
        all[cop].raw_tag = leg.tag;
        all[cop].squad_index1 = leg.squad_index1;
        all[cop].fine_col = house->fine_col;
        all[cop].fine_row = house->fine_row;
        all[cop].police_stats[1] = 1;
        w->orders().clear(cop);
        if (kg < 4 && all[vict].gang < 4)
            gangs[static_cast<std::size_t>(all[vict].gang)].stance[static_cast<std::size_t>(kg)] =
                kStanceWar;
        for (std::size_t i = 0; i < all.size(); ++i)   // nobody else inside
            if (i != vict && i != killer && i != cop && all[i].on_map() &&
                all[i].kind == EntityKind::Person) {
                const Cell* c = grid->at(all[i].fine_col, all[i].fine_row);
                if (c && (c == house || (c->master_col == house->fine_col &&
                                         c->master_row == house->fine_row)))
                    all[i].custody = true;
            }
        bool placed = false;
        for (int r = 1; r <= 3 && !placed; ++r)
            for (int dy = -r; dy <= r && !placed; ++dy)
                for (int dx = -r; dx <= r && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(house->fine_col + dx, house->fine_row + dy)) {
                        all[killer].fine_col = static_cast<std::uint16_t>(house->fine_col + dx);
                        all[killer].fine_row = static_cast<std::uint16_t>(house->fine_row + dy);
                        placed = true;
                    }
                }
        EXPECT(placed);
        all[killer].firearms = 0;
        all[killer].stealth = 0;
        all[killer].weapon = 9;
        all[vict].seen_cooldown[static_cast<std::size_t>(kg)] = 166;
        Order o;
        o.kind = OrderKind::KillPerson;
        o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
        o.target_id = all[vict].id;
        w->orders().clear(killer);
        w->orders().assign(killer, o);
        int t = 0;
        for (; t < 3000 && w->orders().queue(killer)->has_current(); ++t) w->debug_run_ticks(1);
        std::printf("  leg tag %d sq %u: ticks %d killer %d vict %d cop %d\n", int(leg.tag), leg.squad_index1, t, int(all[killer].alive), int(all[vict].alive), int(all[cop].alive));
        EXPECT(!w->orders().queue(killer)->has_current());
        EXPECT_EQ(all[killer].alive, leg.expect_killer_alive);
        EXPECT_EQ(all[vict].alive, !leg.expect_killer_alive ? true : false);
    }
}

namespace {
bool install_present103() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<goc::data::CrimeTable> crime_table103() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}
std::size_t person103(EntityStore& ents, std::uint8_t tag, int gang) {
    Entity e;
    e.id = 0xA1000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.loyalty = 250;
    e.fine_col = 40;
    e.fine_row = 40;
    ents.add(e);
    return ents.size() - 1;
}
const CrimeEvent* find103(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}
}  // namespace

// ---- (0x576B30 / 0x7425E0 goal-33 arm / 0x723FC0 case 2 / 0x724AD0) ------------------------
namespace {
Entity* sq_head(EntityStore& ents, std::uint8_t police_stat0) {
    Entity e;
    e.id = 0xA3000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = 18;
    e.police_stats = {police_stat0, 0, 0, 9};
    ents.add(e);
    return &ents.all_mutable().back();
}
CrimeEvent sq_crime(JusticeSystem& js, int kind, CrimeState st, std::size_t suspect) {
    CrimeEvent c;
    c.serial = js.next_serial();
    js.set_next_serial(c.serial + 1);
    c.order_type = static_cast<std::uint8_t>(kind);
    c.state = st;
    c.owner = 0;
    c.gang = 0;
    c.col = 40;
    c.row = 40;
    c.suspects.push_back(static_cast<std::uint32_t>(suspect) + 1);
    return c;
}
}  // namespace

// The docket sort (0x57E890 with 0x57A1E0's table byte_79D558[kind]): the police crimes come out
// ascending by priority (kind 23 = 1, 26 = 2, 25 = 3, 3 = 0 ... kinds >= 32 read 0), the F.B.I.
// docket's crime keeps its slot.
GOC_TEST(w51_103_police_docket_is_sorted_by_the_priority_table) {
    JusticeSystem js;
    const int kinds[] = {18, 26, 12, 23, 3, 20, 40, 25};   // 9, 2, 12, 1, 0, 6, 0 (>= 32), 3
    for (int k : kinds) {
        CrimeEvent c;
        c.serial = js.next_serial();
        js.set_next_serial(c.serial + 1);
        c.order_type = static_cast<std::uint8_t>(k);
        js.crimes_mutable().push_back(c);
    }
    CrimeEvent fbi;
    fbi.serial = 900;
    fbi.order_type = 18;
    fbi.owner = 1;
    js.crimes_mutable().insert(js.crimes_mutable().begin() + 3, fbi);   // slot 3 stays the F.B.I.'s
    goc::core::DefaultRng rng(12345u);
    js.sort_police_docket(rng);
    const auto& cs = js.crimes();
    EXPECT_EQ(cs.size(), std::size_t{9});
    EXPECT_EQ(cs[3].serial, 900u);
    EXPECT_EQ(static_cast<int>(cs[3].owner), 1);
    static constexpr int kPrio[32] = {30, 10, 30, 0, 30, 7, 30, 8, 30, 30, 30, 30, 12, 30, 11, 30,
                                      30, 10, 9, 11, 6, 5, 30, 1, 7, 3, 2, 8, 4, 30, 30, 12};
    int last = -1;
    std::size_t police = 0;
    for (const CrimeEvent& c : cs) {
        if (c.owner != 0) continue;
        ++police;
        const int p = c.order_type < 32 ? kPrio[c.order_type] : 0;
        EXPECT(p >= last);
        last = p;
    }
    EXPECT_EQ(police, std::size_t{8});
}

// The squad's weekly (0x7425E0 @0x742FE4-@0x74325F): its +0x70 is the head's; the crime's +0x2C not
// this squad -> state 3; the squad on the faction's payroll (flag A, set after the draft by an
// employing lawyer) -> state 3; a crime still held in state 2 keeps its squad; a solve or state 3
// ends it (the head is reported for the disband).
GOC_TEST(w51_103_squad_weekly_checks_the_link_the_payroll_and_persists) {
    if (!install_present103()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table103();
    EXPECT(ct.has_value());
    if (!ct) return;
    for (int leg = 0; leg < 3; ++leg) {
        EntityStore ents;
        const std::size_t crook = person103(ents, 29, 0);
        Entity* h = sq_head(ents, 255);
        const std::uint32_t head1 = static_cast<std::uint32_t>(ents.size());
        JusticeSystem js;
        js.set_crime_table(&*ct);
        CrimeEvent c = sq_crime(js, 18, CrimeState::Investigating, crook);
        c.suspicion = 20;
        c.grace = 3;
        c.investigator_skill = 255;
        c.investigator_index1 = leg == 1 ? head1 + 7 : head1;   // leg 1: +0x2C names another squad
        const std::uint32_t serial = c.serial;
        js.crimes_mutable().push_back(c);
        if (leg == 2) h->payroll_flags = 1u << 0;   // flag A for gang 0 (the crook's)
        js.set_investigation_squads({{head1, serial}});
        goc::core::DefaultRng rng(1u);
        const auto r = js.weekly_tick(ents, nullptr, rng);
        const CrimeEvent* got = find103(js, serial);
        EXPECT(got != nullptr);
        if (!got) return;
        if (leg == 0) {   // held: no witness, window left -> still in state 2, the squad persists
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Investigating));
            EXPECT(r.investigation_disband.empty());
        } else {          // state 3 ("+0x2C is not this squad" / "investigator on payroll"): disband
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Dropped));
            EXPECT_EQ(r.investigation_disband.size(), std::size_t{1});
            if (!r.investigation_disband.empty()) EXPECT_EQ(r.investigation_disband[0], head1);
        }
    }
}

// 0x723FC0 case 2: a state-2 police crime whose +0x2C is null or dying goes back to state 1.
GOC_TEST(w51_103_dead_or_missing_investigator_returns_the_crime_to_pending) {
    if (!install_present103()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table103();
    EXPECT(ct.has_value());
    if (!ct) return;
    for (int leg = 0; leg < 3; ++leg) {   // 0 null, 1 dead head, 2 live head
        EntityStore ents;
        const std::size_t crook = person103(ents, 29, 0);
        Entity* h = sq_head(ents, 100);
        const std::uint32_t head1 = static_cast<std::uint32_t>(ents.size());
        if (leg == 1) h->alive = false;
        JusticeSystem js;
        js.set_crime_table(&*ct);
        CrimeEvent c = sq_crime(js, 18, CrimeState::Investigating, crook);
        c.grace = 3;
        c.investigator_skill = 100;
        c.investigator_index1 = leg == 0 ? 0 : head1;
        const std::uint32_t serial = c.serial;
        js.crimes_mutable().push_back(c);
        goc::core::DefaultRng rng(1u);
        js.weekly_tick(ents, nullptr, rng);
        const CrimeEvent* got = find103(js, serial);
        EXPECT(got != nullptr);
        if (!got) return;
        EXPECT_EQ(static_cast<int>(got->state),
                  static_cast<int>(leg == 2 ? CrimeState::Investigating : CrimeState::Pending));
    }
}

// The former 0x576B30 on the world: a state-1 police crime with a suspect gets a squad whose head
// carries the "investigating gang g" bit (+0x90 |= 0x10 << g), +0x2C / +0xC0 link both ways and the
// crime is in state 2; the squad persists over the next rollover; a crime with only witnesses gets
// none; a pre-solved crime (state 4..7, +0x2C null) borrows a random squad (rand(0x2D1) % count).
GOC_TEST(w51_103_former_drafts_a_persistent_squad_and_the_second_walk_borrows_one) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_economics_table(pol_econ());
    w->advance(0.0);
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    std::size_t crook = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && crook == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang < 4)
            crook = i;
    EXPECT(crook != SIZE_MAX);
    if (crook == SIZE_MAX) return;
    JusticeSystem& js = w->justice();
    const auto file = [&](CrimeState st, bool suspect) {
        CrimeEvent c;
        c.serial = js.next_serial();
        js.set_next_serial(c.serial + 1);
        c.order_type = 18;
        c.state = st;
        c.owner = 0;
        c.gang = all[crook].gang;
        c.col = 40;
        c.row = 40;
        c.grace = 6;
        if (suspect) c.suspects.push_back(static_cast<std::uint32_t>(crook) + 1);
        else c.witnesses.push_back(static_cast<std::uint32_t>(crook) + 1);
        js.crimes_mutable().push_back(c);
        return c.serial;
    };
    const std::uint32_t with = file(CrimeState::Pending, true);
    const std::uint32_t without = file(CrimeState::Pending, false);
    w->debug_run_police_upkeep();
    const auto find = [&](std::uint32_t serial) -> const CrimeEvent* {
        for (const CrimeEvent& c : js.crimes())
            if (c.serial == serial) return &c;
        return nullptr;
    };
    const CrimeEvent* c1 = find(with);
    const CrimeEvent* c2 = find(without);
    EXPECT(c1 != nullptr && c2 != nullptr);
    if (!c1 || !c2) return;
    EXPECT_EQ(static_cast<int>(c1->state), static_cast<int>(CrimeState::Investigating));
    EXPECT(c1->investigator_index1 != 0);
    EXPECT_EQ(static_cast<int>(c2->state), static_cast<int>(CrimeState::Pending));   // no suspect
    EXPECT_EQ(c2->investigator_index1, 0u);
    if (c1->investigator_index1 == 0) return;
    const std::uint32_t head1 = c1->investigator_index1;
    const Entity& head = all[head1 - 1];
    EXPECT_EQ(static_cast<int>(head.raw_tag), 18);
    EXPECT((head.payroll_flags & (0x10u << all[crook].gang)) != 0);
    const PoliceSquad* sq = w->police_squads().find(head1);
    EXPECT(sq != nullptr);
    if (sq) {
        EXPECT(sq->list == SquadList::Investigation);
        EXPECT_EQ(sq->crime_serial, with);
    }
    // A pre-solved crime takes a squad head as its +0x2C.
    const std::uint32_t solved = file(CrimeState::Solved, true);
    w->debug_run_police_upkeep();
    const CrimeEvent* c3 = find(solved);
    EXPECT(c3 != nullptr);
    if (c3) EXPECT(c3->investigator_index1 != 0);
    // The squad persists over the rollover, holding its crime.
    const PoliceSquad* again = w->police_squads().find(head1);
    EXPECT(again != nullptr);
    if (again) EXPECT_EQ(again->crime_serial, with);
    EXPECT_EQ(static_cast<int>(find(with)->state), static_cast<int>(CrimeState::Investigating));
}

// ---- C4 / C6 (0x4D9FB0 LABEL_102, 0x746950 case 3) and GL1 / GL2 (0x485030, 0x4849C0)
namespace {
std::size_t p130_person(EntityStore& ents, std::uint8_t tag, int gang, int col, int row) {
    Entity e;
    e.id = 0xEE300000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 250;
    e.no_employer = true;
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    ents.add(e);
    return ents.size() - 1;
}
}  // namespace

// C4 + C6: a squad head's submit (0x7496F0 -> the escort of a class 28 head) holds every
// +0x114 man with no test of an escort already on him; the police escort carries the squad mark
// so the upkeep keeps the crew held under it (it freed them at the next upkeep before).
GOC_TEST(w51_130_police_squad_submit_holds_the_whole_crew_under_the_squad_escort) {
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios")) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = pol_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    const auto& g = *w->grid();
    int c0 = -1, r0 = -1;
    const int W5 = static_cast<int>(g.width() * 5u), H5 = static_cast<int>(g.height() * 5u);
    for (int r = 20; r < H5 - 20 && c0 < 0; ++r)
        for (int c = 20; c < W5 - 20; ++c) {
            const auto* a = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            const auto* b = g.at(static_cast<std::uint32_t>(c + 1), static_cast<std::uint32_t>(r));
            if (a && b && a->type == 0 && b->type == 0 && w->movement().walkable(c, r) &&
                w->movement().walkable(c + 1, r)) { c0 = c; r0 = r; break; }
        }
    EXPECT(c0 >= 0);
    if (c0 < 0) return;
    const int hg = 0;
    const std::size_t man = p130_person(ents, 29, hg, c0 + 1, r0);
    const std::size_t m1 = p130_person(ents, 29, hg, c0 + 1, r0);
    const std::size_t m2 = p130_person(ents, 29, hg, c0 + 1, r0);
    all[man].wanted = true;
    all[man].suspicion = 0;
    all[cop].fine_col = static_cast<std::uint16_t>(c0);
    all[cop].fine_row = static_cast<std::uint16_t>(r0);
    all[cop].sub_x = 48;
    all[cop].sub_y = 48;
    all[cop].payroll_flags = 0;
    all[cop].attitude_hostility[0] = 0;
    all[cop].attitude_fear[0] = 0;
    w->orders().clear(cop);
    Order beat;
    beat.kind = OrderKind::Patrol;
    beat.flags = kOrderAutoIssued;
    beat.patrol_radius = 6;
    w->orders().assign(cop, beat);
    // His crew (the +0x114 list); m2 is already under another escort (the old skip).
    all[man].squad = {static_cast<std::uint32_t>(m1) + 1, static_cast<std::uint32_t>(m2) + 1};
    // Re-stage: the +0x114 list is the +0xBC back-links (crew_list); the
    // assembly writes both (0x48FF60 @0x49134D-@0x491362).
    all[m1].head_index1 = static_cast<std::uint32_t>(man) + 1;
    all[m2].head_index1 = static_cast<std::uint32_t>(man) + 1;
    all[m2].arrested = true;
    all[m2].escort_officer = static_cast<std::uint32_t>(cop) + 5;
    EXPECT(w->debug_police_challenge(cop, man));
    EXPECT_EQ(all[man].raw_tag, 28);
    const auto* q = w->orders().queue(cop);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::ArrestEscort);
    if (q && q->current()) EXPECT((q->current()->flags & kOrderPoliceSquad) != 0);
    EXPECT(all[m1].arrested);
    EXPECT(all[m2].arrested);
    EXPECT_EQ(all[m1].escort_officer, static_cast<std::uint32_t>(cop) + 1);
    EXPECT_EQ(all[m2].escort_officer, static_cast<std::uint32_t>(cop) + 1);
    // Two heavy ticks of upkeep: the crew stays held while the escort runs on its head.
    for (int k = 0; k < 2; ++k) w->debug_tick_orders();
    EXPECT(all[m1].arrested);
    EXPECT_EQ(all[m1].escort_officer, static_cast<std::uint32_t>(cop) + 1);
}

namespace {
struct P130Court {
    EntityStore ents;
    JusticeSystem js;
    std::vector<GangDef> gangs = std::vector<GangDef>(1);
    std::size_t sus[3] = {0, 0, 0}, da = 0, judge = 0;
    P130Court(const goc::data::CrimeTable& ct, int n_suspects, bool bench) {
        js.set_crime_table(&ct);
        for (int i = 0; i < n_suspects; ++i) {
            sus[i] = p130_person(ents, 29, 0, 30, 30);
            ents.all_mutable()[sus[i]].no_employer = false;
            ents.all_mutable()[sus[i]].loyalty = 250;
        }
        da = p130_person(ents, 22, -1, 30, 30);
        judge = p130_person(ents, 21, -1, 30, 30);
        // The jury is 12 rigged keepers at hostility 255.
        js.rig_juror_pool(12);
        for (std::uint32_t k = 1; k <= 12; ++k)
            js.rig_juror_hostility(JusticeSystem::kJurorRigBase + k, 0, 255);
        auto& all = ents.all_mutable();
        all[da].attitude_hostility[0] = 255;
        all[da].stealth = 255;
        if (!bench) {   // no judge and no D.A. alive: the roll is void (3)
            all[da].alive = false;
            all[judge].alive = false;
        }
        all[sus[0]].custody = true;
        all[sus[0]].arrested = true;
        all[sus[0]].wanted = true;
        CrimeEvent c;
        c.serial = 1;
        c.order_type = 0x1A;
        c.owner = 0;
        // The void roll needs a case whose judge and D.A. are gone when the court step runs; the
        // docket pipeline (0x723FC0 case 4) would drop an in-court crime without them first, so a
        // concluded crime with its record still at the trial stage stands for it.
        c.state = bench ? CrimeState::InCourt : CrimeState::Concluded;
        c.gang = 0;
        c.suspicion = 0;
        c.grace = 5;
        for (int i = 0; i < n_suspects; ++i) c.suspects.push_back(static_cast<std::uint32_t>(sus[i]) + 1);
        c.judge_index1 = static_cast<std::uint32_t>(judge) + 1;
        c.attorney_index1 = static_cast<std::uint32_t>(da) + 1;
        for (std::uint32_t k = 1; k <= 12; ++k) c.jurors.push_back(JusticeSystem::kJurorRigBase + k);
        js.crimes_mutable().push_back(c);
        CourtCase cc;
        cc.state = 1;
        cc.timer = 1;
        cc.crime_serial = 1;
        js.court_cases_mutable().push_back(cc);
    }
};
}  // namespace

// GL1 (0x485030 L177 tests only `verdict == 1`): a void verdict (3, no judge and no D.A. to
// roll it) convicts every employed suspect like a guilty one.
GOC_TEST(w51_gl1_void_verdict_convicts) {
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios")) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto ct = goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(ct.has_value());
    if (!ct) return;
    P130Court k(*ct, 2, false);
    goc::core::DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT_EQ(static_cast<int>(k.js.court_cases().front().verdict), 3);
    EXPECT_EQ(r.convictions, 2);
    EXPECT_EQ(r.acquittals, 0);
}

// GL2 (0x4849C0 @0x484B9D + 0x723A60): each visited suspect leaves the crime's array while the
// loop index goes on, so with three convicts the middle one is never visited and survives.
GOC_TEST(w51_gl2_case_delete_skips_every_second_suspect) {
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios")) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto ct = goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(ct.has_value());
    if (!ct) return;
    P130Court k(*ct, 3, true);
    goc::core::DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);   // trial -> verdict
    k.js.weekly_tick(k.ents, &k.gangs, rng);   // closing, timer 1 -> 0
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);   // case_delete
    const auto& all = k.ents.all();
    EXPECT(!all[k.sus[0]].alive);
    EXPECT(all[k.sus[1]].alive);
    EXPECT(all[k.sus[1]].convicted);
    EXPECT(!all[k.sus[2]].alive);
    EXPECT_EQ(r.removed, 2);
}
