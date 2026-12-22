// Lane ACB1 (2026-12-01): the gang AI's court bribe is retail's task chain. Officials 31
// (0x4B10F0) plants 34 Court Cases (0x4B2E90). 34's half (a) plants a Bribe 36 (0x4B3970) on
// each police investigation detail (police +0x158) whose crime names a man of the gang; 36
// takes the price from the budget +0x518 and books the lawyer's kind-41 order (the one the
// player's Bribe Officials books, 0x75F940); the detail answers (class 0x12: his crime is
// dropped). 34's half (b) plants a 40 A Case (0x4B2150) per court record the verdict roll
// finds guilty; 40 bribes the judge / the D.A. through 36, orders the D.A. killed, and
// bribes, intimidates or kills a juror marked for the gang. The staged block
// (JusticeSystem::bribe_court) is gone.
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

std::optional<std::vector<goc::data::Section>> acb1_sections() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<World> acb1_scene1() {
    auto secs = acb1_sections();
    if (!secs) return std::nullopt;
    World w;
    if (!w.load(*secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(w);
    w.set_ticks_per_week(24000);
    w.set_opponents_ai(0);
    w.scheduler().set_speed_level(4);
    // No 38 PoliceChief this week: A == B for every gang gives v9 = -64 (0x4B10F0),
    // so the chief bribe does not share the budget or the lawyer.
    w.police_chief().a = w.police_chief().b;
    return w;
}

const GangTask* acb1_find(const GangTask& t, std::uint8_t type) {
    if (t.type == type) return &t;
    for (const auto& c : t.children)
        if (const GangTask* x = acb1_find(*c, type)) return x;
    return nullptr;
}

// The lawyer's queued kind-41 order on `target1`, or null.
const Order* acb1_bribe_order(const World& w, std::size_t g, std::uint32_t target1) {
    const std::uint32_t li1 = w.gangs()[g].attorney_index1;
    if (li1 == 0) return nullptr;
    const OrderQueue* q = w.orders().queue(li1 - 1);
    if (!q) return nullptr;
    const auto hit = [&](const Order& o) {
        return o.kind == OrderKind::BribeOfficial && o.target_index1 == target1;
    };
    if (q->has_current() && hit(*q->current())) return q->current();
    for (const Order& o : q->pending())
        if (hit(o)) return &o;
    return nullptr;
}

// Task 40's planted orders this week (AiPlantNote task 40) of `kind` on `target1`.
int acb1_plants(const World& w, std::size_t g, OrderKind kind, std::uint32_t target1,
                std::int32_t* money = nullptr) {
    int n = 0;
    for (const auto& p : w.debug_ai_week_plants(g))
        if (p.task == 40 && p.order.kind == kind && p.order.target_index1 == target1) {
            ++n;
            if (money) *money = p.order.money;
        }
    return n;
}

std::uint32_t acb1_first(const World& w, int tag, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
            all[i].gang == gang)
            return static_cast<std::uint32_t>(i) + 1;
    return 0;
}

CrimeEvent* acb1_crime(World& w, std::uint32_t serial) {
    for (CrimeEvent& c : w.justice().crimes_mutable())
        if (c.serial == serial) return &c;
    return nullptr;
}

// A police-docket crime of kind 0x1A under investigation by `officer1`, naming `man1`.
void acb1_investigated(World& w, std::uint32_t serial, std::uint32_t man1, std::uint32_t officer1) {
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
    w.justice().crimes_mutable().push_back(c);
}

constexpr std::size_t kG = 2;   // Scene1's g2 keeps a lawyer

// A crime of g2 in court with a court record (state 1 trial, 4 weeks): the first judge and
// D.A., 12 jurors and the given suspect; the case value high enough that 0x484670 rolls
// guilty.
struct Court40 {
    std::uint32_t judge1 = 0, da1 = 0;
    std::vector<std::uint32_t> jurors;
};
Court40 acb1_court(World& w, std::uint32_t serial, std::uint32_t man1) {
    Court40 ct;
    ct.judge1 = acb1_first(w, 21, -1);
    ct.da1 = acb1_first(w, 22, -1);
    auto& all = w.entities_mutable().all_mutable();
    // The jury is 12 keepers' cells (the pool 0x723FC0 case 4 draws from).
    w.justice().set_grid(w.grid());
    for (const std::uint32_t ref : w.justice().juror_pool())
        if (ct.jurors.size() < 12) ct.jurors.push_back(ref);
    if (ct.judge1 == 0 || ct.da1 == 0 || ct.jurors.size() < 12) return ct;
    auto& cells = const_cast<CityGrid*>(w.grid())->cells_mutable();
    for (const std::uint32_t j1 : ct.jurors) cells[j1 - 1].occ_hostility[kG] = 255;
    all[ct.da1 - 1].attitude_hostility[kG] = 255;
    CrimeEvent c;
    c.serial = serial;
    c.order_type = 0x1A;
    c.owner = 0;
    c.state = CrimeState::InCourt;
    c.gang = static_cast<int>(kG);
    c.suspicion = 2000;   // guilty at any defence; the judge's case quote stays ~70k
    c.suspects.push_back(man1);
    c.judge_index1 = ct.judge1;
    c.attorney_index1 = ct.da1;
    c.jurors = ct.jurors;
    w.justice().crimes_mutable().push_back(c);
    CourtCase r;
    r.state = 1;
    r.timer = 4;
    r.docket = 1;
    r.crime_serial = serial;
    w.justice().court_cases_mutable().push_back(r);
    return ct;
}
// 34 (b) plants a 40 for a guilty record even when the gang has no man on it (rank 0,
// @0x4B3083: no suspect of mine leaves ebx 0 and still reaches the plant), and the first AI
// gang to probe it takes it (+8). Scene1's g1 thinks before g2, so the g2 pins stand g1 down.
void acb1_only_g2_thinks(World& w) {
    const_cast<std::vector<GangDef>&>(w.gangs())[1].active = false;
}
const CourtCase* acb1_record(const World& w, std::uint32_t serial) {
    for (const CourtCase& r : w.justice().court_cases())
        if (r.crime_serial == serial) return &r;
    return nullptr;
}

}  // namespace

// 34 (a): a detail working a crime that names a man of g2 (at large: 0x724D50 reads the
// crime's suspect array, not custody) gets a 36 {+8 = the detail, class 0x12}; with the budget
// over the 0x51B290 price the budget pays and the lawyer's kind-41 order goes on the officer.
// Nothing is paid at booking; 36 returns 2 and 34, childless, is deleted. A crime naming
// another gang's man plants nothing. With the budget short, 36 plants GainMoney {the price}
// and 31 keeps 34 -> 36 -> 1.
GOC_TEST(acb1_court_cases_bribes_the_investigation_detail) {
    std::int64_t price = -1, budget_other = -1;
    for (int mine = 0; mine <= 1; ++mine) {
        auto w = acb1_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->advance(0.0);   // the opening plan
        const std::uint32_t li1 = w->gangs()[kG].attorney_index1;
        const std::uint32_t off1 = acb1_first(*w, 17, -1);
        const std::uint32_t man1 = acb1_first(*w, 29, mine ? static_cast<int>(kG) : 1);
        EXPECT(li1 != 0 && off1 != 0 && man1 != 0);
        if (li1 == 0 || off1 == 0 || man1 == 0) return;
        EXPECT(!w->entities().all()[man1 - 1].custody);
        acb1_investigated(*w, 990001, man1, off1);
        w->debug_set_gang_cash(kG, 500000);
        w->debug_set_gang_budget(kG, 500000);
        const std::int64_t paid0 = w->gangs()[kG].ledger.purchases_paid;
        w->debug_run_gang_ai();
        const Order* o = acb1_bribe_order(*w, kG, off1);
        std::printf("  mine %d: order %s, budget %lld\n", mine, o ? "booked" : "none",
                    static_cast<long long>(w->gangs()[kG].ledger.ai_budget));
        EXPECT_EQ(o != nullptr, mine != 0);
        EXPECT_EQ(w->gangs()[kG].ledger.purchases_paid, paid0);
        EXPECT(acb1_crime(*w, 990001)->state == CrimeState::Investigating);
        const GangTask* off = acb1_find(*w->debug_strategy(kG).root, 31);
        EXPECT(off != nullptr);
        if (off) EXPECT(acb1_find(*off, 34) == nullptr);
        if (!o) {
            budget_other = w->gangs()[kG].ledger.ai_budget;   // the week's other spending
            continue;
        }
        EXPECT_EQ(static_cast<int>(o->bkind), 0x12);
        EXPECT_EQ(o->money, 0);
        price = budget_other - w->gangs()[kG].ledger.ai_budget;
    }
    EXPECT(price > 0);
    // Short of money: GainMoney for the same price.
    auto w = acb1_scene1();
    if (!w) return;
    w->advance(0.0);
    const std::uint32_t off1 = acb1_first(*w, 17, -1);
    const std::uint32_t man1 = acb1_first(*w, 29, static_cast<int>(kG));
    acb1_investigated(*w, 990002, man1, off1);
    w->debug_set_gang_budget(kG, 100);
    w->debug_run_gang_ai();
    EXPECT(acb1_bribe_order(*w, kG, off1) == nullptr);
    const GangTask* off = acb1_find(*w->debug_strategy(kG).root, 31);
    const GangTask* cc = off ? acb1_find(*off, 34) : nullptr;
    EXPECT(cc != nullptr);
    if (!cc) return;
    EXPECT_EQ(cc->children.size(), 1u);
    if (cc->children.empty()) return;
    const GangTask& b = *cc->children.front();
    EXPECT_EQ(static_cast<int>(b.type), 36);
    EXPECT_EQ(b.p8, static_cast<int>(off1));
    EXPECT_EQ(b.pC, 0x12);
    EXPECT_EQ(b.children.size(), 1u);
    if (b.children.empty()) return;
    EXPECT_EQ(static_cast<int>(b.children.front()->type), 1);
    std::printf("  GainMoney %d (price %lld)\n", b.children.front()->p8,
                static_cast<long long>(price));
    EXPECT_EQ(static_cast<std::int64_t>(b.children.front()->p8), price);
}

// No lawyer (+0x48C): 36 runs a child 39 Recruit Lawyer (the strategy +0x33 latch is never set)
// and is kept under 34; nothing is booked or paid.
// / re-pin (0x676D60, 0x4B3970): 39 ends 2 (hired / its site batch planted
// or the latch set) or 0 (no site marked), and 1 only through its GainMoney child (
// a dear lawyer). 36 adopts a child only on 1, so a 39 that hired nobody and priced nothing too
// dear is run and deleted at once (36's +0x44 = 0, 1 / 1, 2): 39 never stands in the strategy.
GOC_TEST(acb1_court_bribe_without_a_lawyer_plants_39) {
    auto w = acb1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const std::uint32_t off1 = acb1_first(*w, 17, -1);
    const std::uint32_t man1 = acb1_first(*w, 29, static_cast<int>(kG));
    EXPECT(off1 != 0 && man1 != 0);
    if (off1 == 0 || man1 == 0) return;
    acb1_investigated(*w, 990003, man1, off1);
    const_cast<std::vector<GangDef>&>(w->gangs())[kG].attorney_index1 = 0;
    // Cash 0 fails 0x676D60's wage gate (wages < income or wealth / 20 > wages), so no
    // lawyer is hired on the spot; 36 reads the budget only.
    w->debug_set_gang_cash(kG, 0);
    w->debug_set_gang_budget(kG, 500000);
    const std::int64_t paid0 = w->gangs()[kG].ledger.purchases_paid;
    w->debug_run_gang_ai();
    const GangTask* off = acb1_find(*w->debug_strategy(kG).root, 31);
    const GangTask* cc = off ? acb1_find(*off, 34) : nullptr;
    const GangTask* b = cc ? acb1_find(*cc, 36) : nullptr;
    std::printf("  34 %s, 36 %s, 39 active %d\n", cc ? "kept" : "gone", b ? "kept" : "gone",
                w->debug_strategy(kG).active[39]);
    EXPECT_EQ(static_cast<int>(w->debug_strategy(kG).active[39]), 0);
    EXPECT_EQ(w->gangs()[kG].attorney_index1, 0u);
    EXPECT(b != nullptr);
    if (b) EXPECT_EQ(b->children.size(), 0u);
    EXPECT(acb1_crime(*w, 990003)->state == CrimeState::Investigating);
    EXPECT_EQ(w->gangs()[kG].ledger.purchases_paid, paid0);
}

// The booked order runs through 0x75F940 like the player's: the lawyer walks to the officer;
// a friendly officer and a sharp lawyer accept (class 0x12: the crime he works is dropped,
// the price leaves the cash); a hostile one refuses a dull lawyer (+16 hostility, no money,
// the crime stays under investigation).
GOC_TEST(acb1_ai_lawyer_bribes_the_detail_and_he_answers) {
    for (int accept = 1; accept >= 0; --accept) {
        auto w = acb1_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->advance(0.0);
        const std::uint32_t li1 = w->gangs()[kG].attorney_index1;
        const std::uint32_t off1 = acb1_first(*w, 17, -1);
        const std::uint32_t man1 = acb1_first(*w, 29, static_cast<int>(kG));
        EXPECT(li1 != 0 && off1 != 0 && man1 != 0);
        if (li1 == 0 || off1 == 0 || man1 == 0) return;
        acb1_investigated(*w, 990004, man1, off1);
        auto& all = w->entities_mutable().all_mutable();
        all[off1 - 1].attitude_hostility[kG] = accept ? 0 : 200;
        all[off1 - 1].attitude_fear[kG] = accept ? 255 : 0;
        all[off1 - 1].attitude_crime[kG] = 0;
        all[li1 - 1].intelligence = accept ? 200 : 0;
        // (0x75F940 @0x75F9C3-@0x75F9DE): the order heads for the officer's +0x3E / +0x3F,
        // zero included, and answers there only when that cell is a building (1..10). This
        // fixture's constable has no authored home, so he is homed in one.
        for (const goc::core::Cell& cell : w->grid()->cells())
            if (cell.type >= 1 && cell.type <= 10 && cell.fine_col < 256 && cell.fine_row < 256) {
                all[off1 - 1].home_col = static_cast<std::uint8_t>(cell.fine_col);
                all[off1 - 1].home_row = static_cast<std::uint8_t>(cell.fine_row);
                break;
            }
        w->debug_set_gang_cash(kG, 500000);
        w->debug_set_gang_budget(kG, 500000);
        w->debug_run_gang_ai();
        EXPECT(acb1_bribe_order(*w, kG, off1) != nullptr);
        const std::int64_t cash0 = w->gangs()[kG].cash;
        int guard = 0;
        // An accepted answer holds phase 2 (CrimeTime[41]) instead of ending the order.
        while (acb1_bribe_order(*w, kG, off1) && acb1_bribe_order(*w, kG, off1)->phase() != 2 &&
               w->week() == 0 && ++guard < 100000)
            w->advance(0.25);
        const int h = all[off1 - 1].attitude_hostility[kG];
        const CrimeEvent* c = acb1_crime(*w, 990004);
        const int st = c ? static_cast<int>(c->state) : -1;
        const std::int64_t paid = cash0 - w->gangs()[kG].cash;
        std::printf("  accept %d: after %d steps, week %u, hostility %d, crime state %d, "
                    "cash -%lld\n", accept, guard, w->week(), h, st, static_cast<long long>(paid));
        EXPECT_EQ(acb1_bribe_order(*w, kG, off1) != nullptr, accept != 0);   // phase 2 holds
        EXPECT_EQ(w->week(), 0u);
        if (accept) {
            EXPECT_EQ(st, static_cast<int>(CrimeState::Dropped));
            EXPECT_EQ(h, 0);   // the 0x12 arm drops the crime; LABEL_59 does not run
            EXPECT(paid > 0);
        } else {
            EXPECT_EQ(st, static_cast<int>(CrimeState::Investigating));
            EXPECT_EQ(h, 216);
            EXPECT_EQ(paid, 0);
        }
    }
}

// 34 (b) -> 40 at rank 4 (the gang's command in the dock): 40 takes the record (+8), pays the
// judge's quote and runs 36 on him (36 pays it again and the lawyer's kind-41 order goes on
// the judge), orders the D.A. killed (his +0x70 over 0xC0), and, a juror not being marked,
// pays the judge's quote once more for the D.A. arm and runs 36 on the D.A. (which pays the
// D.A.'s quote): 3 x the judge's quote + the D.A.'s leave the budget. The lawyer's list
// (0x760880: the Crime rows' times summed within city+0x86E8) refuses the second kind-41
// order, so only the judge's is booked (the budget is not refunded). With the record
// closing (state 3) the next think ends the 40 and frees the record.
GOC_TEST(acb1_a_case_rank4_judge_da_and_kill) {
    auto w = acb1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const std::uint32_t li1 = w->gangs()[kG].attorney_index1;
    const std::uint32_t boss1 = w->designated_boss_index1(kG);
    EXPECT(li1 != 0 && boss1 != 0);
    if (li1 == 0 || boss1 == 0) return;
    const Court40 ct = acb1_court(*w, 990010, boss1);
    acb1_only_g2_thinks(*w);
    EXPECT(ct.judge1 != 0 && ct.da1 != 0 && ct.jurors.size() == 12);
    if (ct.judge1 == 0 || ct.da1 == 0 || ct.jurors.size() < 12) return;
    w->entities_mutable().all_mutable()[ct.da1 - 1].stealth = 0xF0;
    const int jq = w->bribe_official_quote(kG, World::BribeTarget::Judge, ct.judge1);
    const int dq = w->bribe_official_quote(kG, World::BribeTarget::DA, ct.da1);
    w->debug_set_gang_cash(kG, 2000000);
    w->debug_set_gang_budget(kG, 2000000);
    w->debug_run_gang_ai();
    const CourtCase* r = acb1_record(*w, 990010);
    EXPECT(r != nullptr);
    if (!r) return;
    std::printf("  taken %d, judge order %s, D.A. order %s, D.A. kill %d, quotes %d / %d, "
                "budget %lld\n", r->ai_taken, acb1_bribe_order(*w, kG, ct.judge1) ? "yes" : "no",
                acb1_bribe_order(*w, kG, ct.da1) ? "yes" : "no",
                acb1_plants(*w, kG, OrderKind::KillPerson, ct.da1), jq, dq,
                static_cast<long long>(w->gangs()[kG].ledger.ai_budget));
    EXPECT_EQ(static_cast<int>(r->ai_taken), 1);
    const GangTask* a = acb1_find(*w->debug_strategy(kG).root, 40);
    EXPECT(a != nullptr);
    if (a) {
        EXPECT_EQ(a->p8, 4);
        EXPECT_EQ(a->pC, 990010);
    }
    const Order* jo = acb1_bribe_order(*w, kG, ct.judge1);
    EXPECT(jo != nullptr);
    if (jo) EXPECT_EQ(static_cast<int>(jo->bkind), 0x15);
    EXPECT(acb1_bribe_order(*w, kG, ct.da1) == nullptr);
    EXPECT(2000000 - w->gangs()[kG].ledger.ai_budget >= 3LL * jq + dq);
    EXPECT_EQ(acb1_plants(*w, kG, OrderKind::KillPerson, ct.da1), 1);
    // The record closes: the 40 ends (+0x44 := 1, 2) and frees it.
    for (CourtCase& rr : w->justice().court_cases_mutable())
        if (rr.crime_serial == 990010) rr.state = 3;
    w->debug_run_gang_ai();
    r = acb1_record(*w, 990010);
    EXPECT(r != nullptr);
    if (r) EXPECT_EQ(static_cast<int>(r->ai_taken), 0);
    EXPECT(acb1_find(*w->debug_strategy(kG).root, 40) == nullptr);
}

// Retail's quirk, ported: g1 (the first AI gang to think) takes g2's guilty record with a 40
// of rank 0 (no man of g1 on it), which does nothing but hold the record, so g2 plants no 40.
GOC_TEST(acb1_first_ai_gang_takes_any_guilty_record) {
    auto w = acb1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const std::uint32_t boss1 = w->designated_boss_index1(kG);
    EXPECT(boss1 != 0);
    if (boss1 == 0) return;
    const Court40 ct = acb1_court(*w, 990040, boss1);
    if (ct.judge1 == 0 || ct.da1 == 0 || ct.jurors.size() < 12) return;
    EXPECT(w->gangs()[1].active && !w->gangs()[1].human);
    w->debug_set_gang_budget(kG, 2000000);
    w->debug_run_gang_ai();
    const CourtCase* r = acb1_record(*w, 990040);
    EXPECT(r != nullptr && r->ai_taken == 1);
    const GangTask* a1 = acb1_find(*w->debug_strategy(1).root, 40);
    EXPECT(a1 != nullptr);
    if (a1) {
        EXPECT_EQ(a1->p8, 0);
        EXPECT_EQ(a1->pC, 990040);
    }
    EXPECT(acb1_find(*w->debug_strategy(kG).root, 40) == nullptr);
    EXPECT(acb1_bribe_order(*w, kG, ct.judge1) == nullptr);
}

// 40's juror arm: every juror marked for g2 (0x7250F0) and the D.A.'s +0x18 at 100 or under
// skip the D.A. bribe; Block (the highest +0x18 of a marked juror) is above 0, and retail then
// reads its target from jurors[count], past the jury (@0x4B2835 / @0x4B2880
// ACB1.4): no person. The arm ends with no order and no GainMoney, rich or poor, and the 40
// stays (1). A jury with no juror marked for g2 never reaches the read.
GOC_TEST(acb1_a_case_juror_arm_reads_past_the_jury) {
    for (int rich = 1; rich >= 0; --rich) {
        auto w = acb1_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->advance(0.0);
        const std::uint32_t man1 = acb1_first(*w, 29, static_cast<int>(kG));
        EXPECT(man1 != 0);
        if (man1 == 0) return;
        const Court40 ct = acb1_court(*w, 990020, man1);
        acb1_only_g2_thinks(*w);
        EXPECT(ct.judge1 != 0 && ct.da1 != 0 && ct.jurors.size() == 12);
        if (ct.judge1 == 0 || ct.da1 == 0 || ct.jurors.size() < 12) return;
        auto& all = w->entities_mutable().all_mutable();
        all[ct.da1 - 1].attitude_hostility[kG] = 100;
        all[ct.da1 - 1].stealth = 0x10;
        auto& cells = const_cast<CityGrid*>(w->grid())->cells_mutable();
        for (const std::uint32_t j1 : ct.jurors) {
            cells[j1 - 1].occ_juror_mark = static_cast<std::uint8_t>(kG + 1);   // the keeper's mark
            cells[j1 - 1].occ_hostility[kG] = 150;
        }
        cells[ct.jurors[5] - 1].occ_hostility[kG] = 250;
        w->debug_set_gang_cash(kG, 500000);
        w->debug_set_gang_budget(kG, rich ? 500000 : 1);
        w->debug_run_gang_ai();
        const GangTask* a = acb1_find(*w->debug_strategy(kG).root, 40);
        EXPECT(a != nullptr);
        if (!a) return;
        int orders = 0;
        for (const std::uint32_t j1 : ct.jurors)
            orders += acb1_plants(*w, kG, OrderKind::BribePerson, j1) +
                      acb1_plants(*w, kG, OrderKind::IntimidatePerson, j1) +
                      acb1_plants(*w, kG, OrderKind::KillPerson, j1);
        std::printf("  rich %d: rank %d, juror orders %d, 40 children %zu\n", rich, a->p8, orders,
                    a->children.size());
        EXPECT_EQ(orders, 0);
        EXPECT(acb1_find(*a, 1) == nullptr);
        EXPECT(acb1_bribe_order(*w, kG, ct.da1) == nullptr);
    }
}

// The staged block is gone: a case in court with no court record (nothing for 34 / 40 to
// take) and two street cases against the gang are left alone by the gang AI (was: the most
// hostile juror cut to 80% at the PEOPLE_CASE quote, a street case dropped at the
// POLICE_CASE quote, both paid from the treasury).
GOC_TEST(acb1_staged_court_bribe_block_is_gone) {
    auto w = acb1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    auto& all = w->entities_mutable().all_mutable();
    w->justice().set_grid(w->grid());
    const std::vector<std::uint32_t> pool = w->justice().juror_pool();
    const std::uint32_t juror1 = pool.empty() ? 0 : pool.front();   // a keeper's cell
    const std::uint32_t man1 = acb1_first(*w, 29, static_cast<int>(kG));
    EXPECT(juror1 != 0 && man1 != 0);
    if (juror1 == 0 || man1 == 0) return;
    all[man1 - 1].custody = true;
    const_cast<CityGrid*>(w->grid())->cells_mutable()[juror1 - 1].occ_hostility[kG] = 200;
    CrimeEvent c;
    c.serial = 990005;
    c.order_type = 0x1A;
    c.state = CrimeState::InCourt;
    c.gang = static_cast<int>(kG);
    c.suspects.push_back(man1);
    c.jurors.push_back(juror1);
    w->justice().crimes_mutable().push_back(c);
    for (std::uint32_t s = 990006; s <= 990007; ++s) {
        CrimeEvent p;
        p.serial = s;
        p.order_type = 0x1A;
        p.state = CrimeState::Pending;
        p.gang = static_cast<int>(kG);
        w->justice().crimes_mutable().push_back(p);
    }
    w->debug_set_gang_cash(kG, 500000);
    w->debug_set_gang_budget(kG, 500000);
    const std::int64_t paid0 = w->gangs()[kG].ledger.purchases_paid;
    w->debug_run_gang_ai();
    EXPECT_EQ(static_cast<int>(w->grid()->cells()[juror1 - 1].occ_hostility[kG]), 200);
    EXPECT(acb1_crime(*w, 990006)->state == CrimeState::Pending);
    EXPECT(acb1_crime(*w, 990007)->state == CrimeState::Pending);
    EXPECT_EQ(w->gangs()[kG].ledger.purchases_paid, paid0);
}

// GOCS v116: the crime's detail and the record's AI-taken byte survive a save.
GOC_TEST(acb1_gocs_v116_detail_and_taken_roundtrip) {
    auto secs = acb1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(w.load(*secs));
    CrimeEvent c;
    c.serial = 990030;
    c.order_type = 0x1A;
    c.state = CrimeState::Investigating;
    c.investigator_index1 = 7;
    w.justice().crimes_mutable().push_back(c);
    CourtCase r;
    r.crime_serial = 990030;
    r.ai_taken = 1;
    w.justice().court_cases_mutable().push_back(r);
    const std::string tmp = goctest::temp_fixture("goc_acb1_v116");
    EXPECT(save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(w2.load(*secs));
    EXPECT(load_world_state(w2, "Scene1", tmp));
    bool found = false;
    for (const CrimeEvent& m : w2.justice().crimes())
        if (m.serial == 990030) {
            found = true;
            EXPECT_EQ(m.investigator_index1, 7u);
        }
    EXPECT(found);
    const CourtCase* rr = acb1_record(w2, 990030);
    EXPECT(rr != nullptr);
    if (rr) EXPECT_EQ(static_cast<int>(rr->ai_taken), 1);
    std::error_code ec;
    fs::remove(tmp, ec);
}
