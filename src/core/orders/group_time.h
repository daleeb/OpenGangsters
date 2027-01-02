// The booking-time order-cost refusal producers.
//
// Retail validates every order the player books in the planning book before
// it keeps it (0x5B9C00, the book's order confirm): a TEAM order (book mode
// 1) runs 0x4917D0 "GroupTime" over the team's whole order list with the new
// order in it; a negative return removes the order again (0x48FAE0) and
// voices the reason through PlayOrderRefusedSpeech 0x5BBEE0. The lawyer's
// orders (book mode 3) run 0x760880 instead (World::lawyer_order_refusal).
//
// 0x4917D0 (decoded 2026-11-04; disassembly return sites):
//   pass 1 over the team list (sorted by order+0x68 — the recode keeps the
//   booking order):
//     crew byte +0x11 == 0                          -> -2 @0x491CF1
//     kinds 6/8/9/0x11 (money): Σ order+0x20 over the gang's OTHER teams'
//       lists plus this team's so far > gang cash +0x514 -> -7 @0x491DC7
//     kinds 0x17/0x1A (Ambush/Kill): a non-AI gang (0x46C4B0 byte clear)
//       and crew > Σ team guns +0x184..+0x194        -> -12 @0x491E91
//     kind 0x19 (Bomb): ++team+0x19C > team bombs +0x198 -> -6 @0x491F8A
//     then every kind but 5 with no assignee (+0x58 == 0): the order time
//       t = 0x499C90 -> 0x5679E0; t < 0 -> t; t > city+0x86E8 (12000)
//       -> -1 @0x492160; t == 12000 -> Σwhole-week crew += crew
//   pass 2 per assignee group (+0x58): the assignee not in the team
//       (0x48FD00) -> -4 @0x4924AE; Σ group time > 12000 -> -1 @0x4926EE
//   pass 3: free = team people +0x1AC - Σwhole-week crew - Σgroup max
//       crew + 1; free < 0 -> -2 (loc_491CA6); else the bin-packer (below),
//       and the return team+0x174 (>= 0).
//   (lane ORD7): the assignee +0x58 is the card's preferred person (0x682450 cmd 21
//   -> 0x48F860 L76, card +11820 packed by 0x5B9A00). The recode books such
//   an order on the preferred man himself (gang_page: unit = pref), so a plan entry whose
//   unit is not the team's head carries one (GroupTimeTeam::assignees). Pass 1 skips its
//   time test and bins (L365 `if (+0x58) goto LABEL_33`); pass 2 groups the list by +0x58
//   (0x402B53(0x403B20)): every group's person must be on the team (0x407054, else -4),
//   then each group's Σ 0x408152 order times over city[8634] = 12000 is -1; each group adds
//   its largest crew to the pass-3 count (v113, L845) and to +0x174 (L1149).
//   The groups run in 0x4A1FB0's random-pivot order sorted by the assignee's +0x40 id
//   (0x4939D0, draws the LCG), and each group is priced from its OWN start (0x499820 over the
//   group's records, team +0x250 set to it before the sum).
//
// The pass-3 bin-packer (0x4917D0, 0x493230 via thunk
// 0x4016C7; decoded 2026-11-05):
//   * Pass 1 sorts the team list with the random-pivot list quicksort
//     0x4A1FB0 / 0x4A3BF0 (pivot rand(0x272) / rand(0x271) % n, 3-way,
//     equal and lesser nodes prepended; greater ++ equal ++ lesser) under
//     0x493D10: order +0x68 descending, +0x68 = the global booking counter
//     dword_79BE28++ (0x48F860 / 0x493D40) - the newest booking first.
//     0x493D40 then cuts an area order of several men into routes (TeamList).
//   * Each binned order (not kind 5, no assignee, time < 12000) goes to one
//     of four lists by order +0x0C (@0x491B41): bit 2 & !bit 8 (var_BC),
//     bit 2 & bit 8 (var_DC), !bit 2 & !bit 8 (var_FC), !bit 2 & bit 8
//     (var_11C), packed in that order onto one grid: `free` person rows
//     (+0x240) x dword_7C4750 slots (= weekLen 720000 / (60 * (12000/24))
//     = 24) of dword_7C4754 = 12000/24 = 500 sim-ms (0x450F80).
//   * 0x493230, per list: re-sort by +0x68; then for each slot s, each row
//     r whose cell is free: every row k of the rest gets a position (s 0 or
//     1: the team position +0x250; else the 0x5674D0 location of row
//     r+k's slot-(s-1) occupant, the team position when none / invalid);
//     every order gets +0x250 := its start (0x499B80: the crew rows'
//     position farthest from its location, the team position when the
//     location is invalid or free <= crew), +0x64 = 0x60ACF0 distance from
//     there, +0x5C = 0x499C90 time / 500 + 1 slots; the list is sorted by
//     0x493A30 (fits the rows left first, crew desc, slots desc, distance
//     asc); the first order whose crew fits from r and whose placement
//     leaves every other order a free top-left cell with room (0x493730)
//     fills crew x slots cells (a cell past slot 23 -> -1, the packer's
//     whole return) and leaves the list. No order placed at a cell with
//     r == 0 -> -1. Return 0 when the list empties, else -2.
//   * team +0x174 = (24·(Σwhole-week crew + Σgroup crew) + the filled
//     cells) · 12000 / (24·(people + 1)) the book card's
//     time dial input (0x5FF5E0) and GroupTime's return.
//
// 0x5B9C00's area fixup 0x492E80: a -1/-2 on an area order (kinds 7, 12,
// 15, 18, 19) binary-searches the largest nearest-first trim of its area
// (0x413A50 on the 40x32 block set; a 200x160 cell area is trimmed by
// blocks and re-masked, 0x402932/0x402D06) that GroupTime accepts: found ->
// -10 "Only this much" with the trimmed area handed back to the picker,
// else -2.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <utility>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"

namespace goc::core {

// city+0x86E8 (12000 sim-ms) — the per-team order-time budget
// GroupTime and 0x5679E0 compare against; a GoTo takes all of it.
inline constexpr int kGroupTimeBudget = 12000;
// dword_7C4750 (0x450F80): the bin grid's slots per person row. A slot lasts the week over
// this, 500 sim-ms (dword_7C4754).
inline constexpr int kGroupTimeSlots = 24;

// The shared list quicksort (moved here from group_time.cpp for the AI's
// team binding).
namespace detail {
inline std::uint32_t list_sort_pick(IRng* rng, std::size_t n) {
    return rng ? rng->below(static_cast<std::uint32_t>(n)) : 0u;
}

// 0x4A3BF0: the recursive arm of the list quicksort. cmp(pivot, e) > 0
// puts e before the pivot's class. Partitions are built by prepending.
template <class T, class Cmp>
void list_sort_rec(std::vector<T>& v, const Cmp& cmp, IRng* rng) {
    const std::size_t pi = list_sort_pick(rng, v.size());   // rand(0x271) % n
    const T p = v[pi];
    std::vector<T> gt, eq, lt;   // built back to front (prepends)
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i == pi) continue;
        const int c = cmp(p, v[i]);
        (c > 0 ? gt : c < 0 ? lt : eq).push_back(v[i]);
    }
    std::reverse(gt.begin(), gt.end());
    std::reverse(eq.begin(), eq.end());
    std::reverse(lt.begin(), lt.end());
    if (lt.size() <= gt.size())
        lt.insert(lt.begin(), p);
    else
        gt.insert(gt.begin(), p);
    if (gt.size() > 1) list_sort_rec(gt, cmp, rng);
    if (lt.size() > 1) list_sort_rec(lt, cmp, rng);
    v.clear();
    v.insert(v.end(), gt.begin(), gt.end());
    v.insert(v.end(), eq.begin(), eq.end());
    v.insert(v.end(), lt.begin(), lt.end());
}

// 0x4A1FB0 (thunk 0x402B53; the same body at 0x6E78A0 / 0x6E9D80, whose
// recursive arm 0x6EB0D0 is 0x4A3BF0's): the top level — pivot rand(0x272) % n stays
// in the list (it lands in its own equal class); the greater class sorts
// through the 0x4A3BF0 arm, the equal class keeps its prepend order.
template <class T, class Cmp>
void retail_list_sort(std::vector<T>& v, const Cmp& cmp, IRng* rng) {
    if (v.size() < 2) return;
    const T p = v[list_sort_pick(rng, v.size())];
    std::vector<T> gt, eq, lt;
    for (const T& e : v) {
        const int c = cmp(p, e);
        (c > 0 ? gt : c < 0 ? lt : eq).push_back(e);
    }
    std::reverse(gt.begin(), gt.end());
    std::reverse(eq.begin(), eq.end());
    std::reverse(lt.begin(), lt.end());
    if (gt.size() > 1) list_sort_rec(gt, cmp, rng);
    if (lt.size() > 1) list_sort_rec(lt, cmp, rng);
    v.clear();
    v.insert(v.end(), gt.begin(), gt.end());
    v.insert(v.end(), eq.begin(), eq.end());
    v.insert(v.end(), lt.begin(), lt.end());
}
}  // namespace detail
using detail::retail_list_sort;

// The read-only world the order-time calculator consults.
struct OrderTimeEnv {
    const CityGrid* grid = nullptr;
    const EntityStore* entities = nullptr;
    const data::CrimeTable* crimes = nullptr;
    // The shared LCG the 0x4A1FB0 list sorts draw their pivots from; null =
    // pivot 0 every time (one of the outcomes retail's draws can give).
    IRng* rng = nullptr;
    // 0x609060 (thunk 0x4058A3): the 0x608B00 nearest-cell snap's test —
    // a type-0 cell with +0x28 bit 0, shape != 54 and a walkable city+0x1220
    // quadrant row. Unset = no cell passes (the snap keeps its input).
    std::function<bool(int, int)> walkable;
    // Resolve compound parts before counting visits to a block (0x568080).
    std::function<bool(int, int)> is_anchor;
    // `walkable` without its pavement rolls; set only where that one draws (an imported play).
    std::function<bool(int, int)> walkable_still;
    // The same world for a trial: nothing in it draws.
    OrderTimeEnv without_draws() const {
        OrderTimeEnv e = *this;
        e.rng = nullptr;
        if (walkable_still) e.walkable = walkable_still;
        return e;
    }
    // The team's week: kGroupTimeBudget, or a custom game's own length.
    int week() const { return crimes ? crimes->week() : kGroupTimeBudget; }
};

// One team as 0x4917D0 sees it.
struct GroupTimeTeam {
    std::vector<const Order*> orders;   // the team list, new order included
    // Each order's +0x58 assignee (entity index + 1, 0 = none), parallel to orders
    // (shorter = the rest 0), and the team's +0x1A0 member list (index + 1) 0x407054 tests.
    std::vector<std::uint32_t> assignees;
    std::vector<std::uint32_t> members;
    long long others_money = 0;   // Σ +0x20 of kinds 6/8/9/0x11, other teams
    long long cash = 0;           // gang +0x514
    bool ai_gang = false;         // 0x46C4B0 (city+1532+g) byte
    int guns = 0;                 // Σ team +0x184..+0x194
    int bombs = 0;                // team +0x198
    // team +0x19C, written by every group_time_check on this team (the last run's count).
    mutable int bombs_counted = 0;
    int people = 0;               // team +0x1AC (member-list count)
    bool car = false;             // team +0x278 (vehicle list +0x22C > 0)
    // team +0x250 / +0x254, the position the pass-1 prices from. With route_start the
    // check computes it itself (0x499820, below) and these are ignored; without it they ARE the
    // start (a caller that already ran the route, 0x48FF60's commit, and the unit tests).
    int from_col = 0, from_row = 0;   // team +0x250 (fine cell)
    int from_sub_x = 48, from_sub_y = 48;   // team +0x254 / +0x255
    // 0x499820 (thunk 0x406F23): the team's start. The gang's HQ point (gang +0x2D0 /
    // +0x2D4) is the first candidate and each Office premises (+0x54 == 10) of the gang's +0x1FC
    // list, in list order, a later one: the start whose route over the sorted list is strictly
    // shorter wins. The route takes the records in list order (0x499D30 compares a record with
    // itself). The HQ's sub bytes are the Pos6 ctor's 48 / 48 (no site writes another pair).
    bool route_start = false;
    int hq_col = 0, hq_row = 0, hq_sub_x = 48, hq_sub_y = 48;
    std::vector<std::pair<int, int>> offices;   // +0x1FC list order: (col, row) of each Office
    // 0x48FF60 (the commit, via dispatch_team_orders) has no pass-2 sum loop: after each group it
    // puts +0x250 back to the pass-1 snapshot, so its packer starts there, not at the last
    // group's start as 0x4917D0's pass 3 does.
    bool commit = false;
    // team +0x250 / +0x254 as the last group_time_check on this team left it (0x492E80 reads it
    // once, before its own 0x4917D0 trials): the pass-1 start, the start of the group whose sum
    // was refused, the last group's start, or where the bin-packer's last order began.
    mutable bool left_set = false;
    mutable int left_col = 0, left_row = 0, left_sub_x = 48, left_sub_y = 48;
    // The pass-1 start of the last run (the position every whole-week order was priced from).
    mutable int pass1_col = 0, pass1_row = 0;
};

// 0x499820 over `recs` taken in the order given (retail: the list sorted by +0x68
// descending, newest booking first): the team's start. Without team.route_start it is the
// given from_* position.
struct TeamStart {
    int col = 0, row = 0, sub_x = 48, sub_y = 48;
};
TeamStart team_start(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                     const OrderTimeEnv& env);
// The start of a preferred man's group over his own records. With the fixes on, another base
// when his orders take longer than the week from that one.
TeamStart group_start(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                      const OrderTimeEnv& env);

// 0x4917D0 and 0x48FF60, the list both walk: the team list sorted by +0x68
// (0x493D10, the shared LCG), the start 0x499820 gives over it (team +0x250), then 0x493D40.
//
// 0x493D40 (thunk 0x404674) turns an area order of several men into one route per man, each
// within the week. It takes a Collect Protection (7), Explore (0xC) or Extort (0x12), and a
// Recruit (0xF) or Intimidate (0x13) with no target (+0x1C == 0), whose area has a cell and whose
// crew (+0x11) is not 1. A route is a copy of the order (its own id +6 and counter +0x68, the
// same +0x58 assignee) that 0x494270 fills: from the team's start the nearest cell of what is
// left, then the nearest to that one, until the next would price the route (0x5679E0, always from
// the start) over the week. A first cell already over it stays, alone. The routes share the
// order's men: crew / n each and one more for the first crew % n, so an area that takes more
// routes than men leaves one with no man, which 0x4917D0 refuses (-2). The copies follow the
// orders left whole, in the order they were made.
struct TeamList {
    std::vector<const Order*> orders;    // by +0x68, the oldest first
    std::vector<std::size_t> source;     // the team.orders index each comes from
    std::size_t routes_from = 0;         // orders from here on are 0x493D40's copies
    TeamStart start;
    std::deque<Order> routes;            // what those point to
    TeamList() = default;
    TeamList(TeamList&&) = default;
    TeamList& operator=(TeamList&&) = default;
    TeamList(const TeamList&) = delete;
    TeamList& operator=(const TeamList&) = delete;
    // Positions in `orders` as the list holds them: the newest whole order first, then the copies.
    std::vector<std::size_t> walk() const;
};
//
// 0x499820 goes by the newest order alone, so one more order can move the team to another
// base, where an area already booked takes a route more than it has men. With the fixes on a list
// that does not fit the week from there is made from the other bases, the shortest way first, and
// the first that fits is taken. Needs team.assignees and team.members, as group_time_check does.
TeamList team_list(const GroupTimeTeam& team, const OrderTimeEnv& env);

// 0x5679E0: one order's time cost from (from_col, from_row); -1 when a GoTo
// cannot reach its destination inside the budget.
int order_time_cost(const Order& o, int from_col, int from_row, bool car,
                    const OrderTimeEnv& env);

// 0x4917D0: when the team list fits, team +0x174 (>= 0, the share of the
// team's person-time the week grid uses, scaled to 12000); else the retail
// reason (-1 / -2 / -6 / -7 / -12, or a negative order time). `team.orders`
// is in booking order (the +0x68 counter). With the fixes on, a -1 or a -2 is the answer
// only when no base of the team does any better (team_list).
int group_time_check(const GroupTimeTeam& team, const OrderTimeEnv& env);

// One record's place on 0x4917D0's bin grid: the first person row and the
// first slot it fills; -1 / -1 for a record not on the grid (a whole-week
// order, kind 5).
struct GroupTimePlacement {
    int row = -1;
    int slot = -1;
};

// As above over a list already made; when it fits, `placed` (if given) gets the place of each
// of list.orders.
int group_time_check(const GroupTimeTeam& team, const TeamList& list, const OrderTimeEnv& env,
                     std::vector<GroupTimePlacement>* placed);

// 0x60ACF0 from (col, row) sub 48/48 to the order's 0x5674D0 location (the
// AI's order sort 0x6DA270 measures from the gang's HQ +0x2D0); 0 when the
// location is invalid.
int order_distance_from(const Order& o, int col, int row, const OrderTimeEnv& env);

// 0x5674D0: the cell where the order happens (the middle of its blocks, its person, its place);
// false when it has none. Kinds of its default arm (3-5, 0xA, 0xB, 0x16, 0x1D, 0x1E) have none.
bool order_place(const Order& o, const OrderTimeEnv& env, int& col, int& row);

// 0x608B00: the nearest cell to (col, row) passing env.walkable, in the
// ring order centre / 4 axis / edge pairs / 4 corners; false (unchanged)
// once the ring passes every map edge (200 x 160).
bool snap_walkable(int& col, int& row, const OrderTimeEnv& env);

// 0x413A50: trim a bitmap to `n` set bits by peeling the bounding-box edge
// farthest from (x, y) (first max of top / bottom / left / right), clearing
// the first set bit found along it, until n remain.
void trim_area_nearest(OrderArea& a, int n, int x, int y);

// 0x6756F0: moves blocks from `work` into `o.area` while the order's tour from
// (from_col, from_row) stays inside the budget, each block the nearest left to
// the last. The ring starts at the FINE from-cell read as a block (retail hands
// the office's position to the 40x32 walk). The block that overflows stays in
// `work`. o.dest is the 0x5674D0 location: the area's mean block, cell 2,2.
void collect_tour_fill(Order& o, OrderArea& work, int from_col, int from_row,
                       const OrderTimeEnv& env);

// 0x492E80: the area fixup. `team.orders` must hold `*order` (the refused
// area order, mutated in place to the accepted trim); returns -10 when a
// trim fits, else -2 (and -1 for a non-area kind).
int only_this_much(GroupTimeTeam& team, Order* order, const OrderTimeEnv& env);

}  // namespace goc::core
