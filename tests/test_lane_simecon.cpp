// Lane simecon (1.4): the crime witnesses and the racket crimes' weekly arm.
//  - 0x4DB700's witness sweep (@0x4DBA6B-@0x4DBB67) is the ring walker
//    0x60AD60 with the visitor 0x4DBD10: the criminal's own cell picks radius 5 (types 0 / 12)
//    or 3 (types 1, 3..11, centre moved out by 0x6071E0) or nothing (type 2 / 13); a building
//    cell lends only the centre cell's occupants, a street cell each occupant with a clear line
//    (0x609200) to the centre; a civilian (tag 16) not yet listed whose own hostility - fear
//    toward the criminal's gang is over 64 (0x5A2AB0 / 0x5A42B0; 0 for a gang >= 4).
//  - 0x723E50 for kinds 44..57 ahead of 0x723FC0: the crime cell must be a
//    type-2 premises whose +0x54 byte matches the kind, else +0x28 := 1, state 3; then state 2
//    loses a gone investigator to state 1, any other state steps +0x28 down and drops at 0.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "core/map/city_grid.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "test_framework.h"

using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::JusticeSystem;

namespace {

// A 4 x 4 block (20 x 20 cell) grid of street cells (type 0); `set_type` re-types one cell.
CityGrid se_grid() {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < 16; ++blk) {
        const std::uint32_t bc = blk % 4, br = blk / 4;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.cls = CellClass::Road;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return CityGrid::from_generated(4, 4, std::move(cells), {}, {});
}

void se_type(CityGrid& g, int col, int row, std::uint8_t type) {
    Cell* c = g.at_mutable(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    c->type = type;
    c->cls = type == 0 ? CellClass::Road : CellClass::Building;
}

std::size_t se_person(EntityStore& ents, std::uint8_t tag, int gang, int col, int row) {
    Entity e;
    e.id = 0x5E000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.alive = true;
    e.stealth = 0;   // no 0x4DB700 shed
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    ents.add(e);
    return ents.size() - 1;
}

// A civilian whose own attitude toward gang 0 is hostility - fear = `split`.
std::size_t se_civ(EntityStore& ents, int col, int row, int split) {
    const std::size_t i = se_person(ents, 16, -1, col, row);
    Entity& e = ents.all_mutable()[i];
    e.attitude_fear[0] = 100;
    e.attitude_hostility[0] = static_cast<std::uint8_t>(100 + split);
    return i;
}

std::uint32_t se_i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

const CrimeEvent* se_find(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

}  // namespace

// 0x4DBD10 on a street (radius 5, the criminal on a type-0 cell): the attitude gate is
// strictly over 64; the square is Chebyshev radius 5; a building cell off the centre lends
// nobody; a built cell on the line blocks the sight test; the list is in the walker's ring
// order (0x60AD60: centre, then (x, y + r), (x, y - r), (x + r, y), (x - r, y), ...).
GOC_TEST(simecon_witness_sweep_street_rules_4dbd10) {
    CityGrid g = se_grid();
    se_type(g, 13, 13, 3);   // a building cell inside the square
    se_type(g, 10, 8, 5);    // a building cell between (10, 7) and the criminal
    EntityStore ents;
    const std::size_t perp = se_person(ents, 29, 0, 10, 10);
    const std::size_t near_ok = se_civ(ents, 11, 10, 65);   // ring 1, (x + 1, y)
    const std::size_t edge = se_civ(ents, 13, 11, 64);      // h - f = 64: not over
    const std::size_t far_ok = se_civ(ents, 10, 15, 100);   // ring 5, (x, y + 5)
    const std::size_t out = se_civ(ents, 16, 10, 100);      // ring 6: the walk has stopped
    const std::size_t inside = se_civ(ents, 13, 13, 100);   // a building cell, not the centre
    const std::size_t hidden = se_civ(ents, 10, 7, 100);    // the line crosses (10, 8)
    const std::size_t cop = se_person(ents, 17, -1, 9, 10); // not a civilian
    (void)edge; (void)out; (void)inside; (void)hidden; (void)cop;
    JusticeSystem js;
    goc::core::DefaultRng rng(7);
    const std::uint32_t s = js.file_crime(0x12, ents, perp, 0, 10, 10, &g, rng);
    const CrimeEvent* c = se_find(js, s);
    EXPECT(c != nullptr);
    if (!c) return;
    std::printf("  witnesses %zu\n", c->witnesses.size());
    EXPECT_EQ(c->witnesses.size(), std::size_t{2});
    if (c->witnesses.size() == 2) {
        EXPECT_EQ(c->witnesses[0], se_i1(near_ok));
        EXPECT_EQ(c->witnesses[1], se_i1(far_ok));
    }
    // A civilian already listed on a crime (+0x64 bit 0x10000) is passed over the next time.
    const std::uint32_t s2 = js.file_crime(0x12, ents, perp, 0, 10, 10, &g, rng);
    const CrimeEvent* c2 = se_find(js, s2);
    EXPECT(c2 != nullptr && c2->witnesses.empty());
}

// The criminal's own cell picks the arm (0x4DB700's jumptable @0x4DBAA6): on a type-11 cell
// (radius 3; with no World hook the centre stays on him) the centre cell is a building, so
// only its own occupants count, with no sight test, and a street civilian next door does not;
// on a type-2 cell nobody is swept; a gangless criminal (+0x84 & 0x1F >= 4: both getters read
// 0) is witnessed by nobody.
GOC_TEST(simecon_witness_sweep_cell_arms_and_gangless_4dbd10) {
    {
        CityGrid g = se_grid();
        se_type(g, 10, 10, 11);
        EntityStore ents;
        const std::size_t perp = se_person(ents, 29, 0, 10, 10);
        const std::size_t same = se_civ(ents, 10, 10, 100);
        se_civ(ents, 11, 10, 100);
        JusticeSystem js;
        goc::core::DefaultRng rng(7);
        const CrimeEvent* c = se_find(js, js.file_crime(0x12, ents, perp, 0, 10, 10, &g, rng));
        EXPECT(c != nullptr && c->witnesses.size() == 1 && c->witnesses[0] == se_i1(same));
    }
    {
        CityGrid g = se_grid();
        se_type(g, 10, 10, 2);
        EntityStore ents;
        const std::size_t perp = se_person(ents, 29, 0, 10, 10);
        se_civ(ents, 10, 10, 100);
        se_civ(ents, 11, 10, 100);
        JusticeSystem js;
        goc::core::DefaultRng rng(7);
        const CrimeEvent* c = se_find(js, js.file_crime(0x12, ents, perp, 0, 10, 10, &g, rng));
        EXPECT(c != nullptr && c->witnesses.empty());
    }
    {
        CityGrid g = se_grid();
        EntityStore ents;
        const std::size_t perp = se_person(ents, 17, -1, 10, 10);
        Entity& civ = ents.all_mutable()[se_civ(ents, 11, 10, 100)];
        for (int k = 0; k < 4; ++k) {
            civ.attitude_hostility[static_cast<std::size_t>(k)] = 255;
            civ.attitude_fear[static_cast<std::size_t>(k)] = 0;
        }
        JusticeSystem js;
        goc::core::DefaultRng rng(7);
        const CrimeEvent* c = se_find(js, js.file_crime(0x12, ents, perp, 0, 10, 10, &g, rng));
        EXPECT(c != nullptr && c->witnesses.empty());
    }
}

// The sweep centres on the CRIMINAL (0x4DB700 @0x4DBA6B: his +4 / +6), not on the crime's
// cell (the victim's or the order's target).
GOC_TEST(simecon_witness_sweep_centres_on_the_criminal_4db700) {
    CityGrid g = se_grid();
    EntityStore ents;
    const std::size_t perp = se_person(ents, 29, 0, 3, 3);
    const std::size_t by_him = se_civ(ents, 4, 3, 100);
    se_civ(ents, 16, 16, 100);   // beside the filed cell
    JusticeSystem js;
    goc::core::DefaultRng rng(7);
    const CrimeEvent* c = se_find(js, js.file_crime(0x12, ents, perp, 0, 16, 16, &g, rng));
    EXPECT(c != nullptr && c->witnesses.size() == 1 && c->witnesses[0] == se_i1(by_him));
    EXPECT(c != nullptr && c->col == 16 && c->row == 16);
}

// 0x723E50: the racket crimes' weekly arm (kinds 44..57).
GOC_TEST(simecon_racket_crime_weekly_723e50) {
    CityGrid g = se_grid();
    // A type-2 premises of illegal type 1 at (5, 5) (crime 46) and one of type 0 at (12, 5)
    // (crime row 45, which 0x723E50 never matches).
    se_type(g, 5, 5, 2);
    g.at_mutable(5, 5)->premises.emplace();
    g.at_mutable(5, 5)->premises->ill_type = 1;
    se_type(g, 12, 5, 2);
    g.at_mutable(12, 5)->premises.emplace();
    g.at_mutable(12, 5)->premises->ill_type = 0;
    EntityStore ents;
    const std::size_t mgr = se_person(ents, 28, 0, 5, 5);
    const std::size_t mgr2 = se_person(ents, 28, 0, 6, 5);   // keeps "odd" off the dedupe
    JusticeSystem js;
    js.set_grid(&g);
    const auto add = [&](int kind, int col, int row, CrimeState st, int grace,
                         std::size_t who) {
        CrimeEvent c;
        c.serial = js.next_serial();
        js.set_next_serial(c.serial + 1);
        c.order_type = static_cast<std::uint8_t>(kind);
        c.state = st;
        c.owner = 1;
        c.gang = 0;
        c.col = static_cast<std::uint16_t>(col);
        c.row = static_cast<std::uint16_t>(row);
        c.grace = grace;
        c.suspects.push_back(se_i1(who));
        js.crimes_mutable().push_back(c);
        return c.serial;
    };
    const std::uint32_t held = add(46, 5, 5, CrimeState::Pending, 4, mgr);  // matches
    const std::uint32_t odd = add(46, 5, 5, CrimeState::Pending, 3, mgr2); // matches, odd byte
    const std::uint32_t row45 = add(45, 12, 5, CrimeState::Pending, 4, mgr); // type 0: never
    const std::uint32_t wrong = add(47, 5, 5, CrimeState::Pending, 4, mgr);  // 1 -> 46, not 47
    const std::uint32_t street = add(50, 8, 8, CrimeState::Pending, 4, mgr);  // no premises
    const std::uint32_t lost = add(46, 5, 5, CrimeState::Investigating, 6, mgr2);
    const std::uint32_t assigned = add(46, 5, 5, CrimeState::Investigating, 6, mgr);
    auto& active = js.crimes_mutable().back();
    active.owner = 0;
    active.investigator_index1 = se_i1(se_person(ents, 18, -1, 6, 5));
    goc::core::DefaultRng rng(5);
    js.weekly_tick(ents, nullptr, rng);
    const auto st = [&](std::uint32_t s) {
        const CrimeEvent* c = se_find(js, s);
        return c ? static_cast<int>(c->state) : -1;
    };
    const auto gr = [&](std::uint32_t s) {
        const CrimeEvent* c = se_find(js, s);
        return c ? (c->grace & 0xFF) : -1;
    };
    std::printf("  week 1: held %d/%d odd %d/%d row45 %d/%d wrong %d/%d street %d/%d lost %d/%d\n",
                st(held), gr(held), st(odd), gr(odd), st(row45), gr(row45), st(wrong), gr(wrong),
                st(street), gr(street), st(lost), gr(lost));
    // Held: the arm's step and 0x723FC0's LABEL_143 step, 4 -> 2.
    EXPECT_EQ(st(held), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gr(held), 2);
    EXPECT_EQ(gr(odd), 1);
    // Not held: +0x28 := 1, state 3, then both steps leave 0 (deleted at the next pass).
    for (const std::uint32_t s : {row45, wrong, street}) {
        EXPECT_EQ(st(s), static_cast<int>(CrimeState::Dropped));
        EXPECT_EQ(gr(s), 0);
    }
    // 0x723DA0 L18 calls 0x724770 before the kind switch.
    // A missing +2C is already pending when 0x723E50 steps
    // +28. 0x723FC0 then steps it a second time.
    EXPECT_EQ(st(lost), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gr(lost), 4);
    // A live investigator keeps state 2 and only LABEL_143's step.
    EXPECT_EQ(st(assigned), static_cast<int>(CrimeState::Investigating));
    EXPECT_EQ(gr(assigned), 5);
    js.weekly_tick(ents, nullptr, rng);
    EXPECT_EQ(gr(held), 0);
    EXPECT_EQ(st(held), static_cast<int>(CrimeState::Pending));
    // The odd byte reaches LABEL_143 at 0 and wraps (1 -> 0 -> 255): the arm never sees 0.
    EXPECT_EQ(gr(odd), 255);
    EXPECT_EQ(st(row45), -1);   // the docket's state-3 arm deleted it
    js.weekly_tick(ents, nullptr, rng);
    // "Dropped a crime event, no more time": +0x28 := 1, state 3, then 0x723FC0's steps.
    EXPECT_EQ(st(held), static_cast<int>(CrimeState::Dropped));
    EXPECT_EQ(gr(held), 0);
    EXPECT_EQ(st(odd), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gr(odd), 253);
}
