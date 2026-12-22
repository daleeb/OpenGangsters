// Retail's ordered gang lists (the list object 0x45C670 / 0x4A1740 / 0x43D7F0 use).
//
// A retail list is a header {+0 head, +4 tail, +8 cursor, +0xC count, ...} over nodes
// {payload, next, prev}:
//  - append-unique, 0x45C670 (thunk 0x40385F; the same 615-byte template is 0x45C970, 0x68BE60,
//    0x434C60, 0x434960, 0x45F970, 0x434F60 / 0x435260 / 0x435560): search the list for
//    the payload and do nothing if it is found; otherwise the node goes on at the TAIL
//So a list keeps first-insertion order and is never sorted;
//  - remove, 0x4A1740 (thunk 0x40600A; the 289-byte template is 0x4A2910, 0x4A24D0, 0x4A8430,
//    0x523E30, 0x6716B0, 0x6E7DC0): unlinks the FIRST node holding the payload, keeping the
//    order: a cursor standing on that node moves to the previous node (or to the head
//    with +0x1C := 0 when there is none);
//  - walks, 0x43D840 / 0x43D7F0 0x43D860: the cursor advances node by node, so a walk
//    survives removing its current node and visits a node appended during it.
// The payload here is an entity index + 1 (a person) or a cell index (a cell list).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace goc::core {

struct OrderedList {
    std::vector<std::uint32_t> v;

    bool contains(std::uint32_t x) const { return std::find(v.begin(), v.end(), x) != v.end(); }
    // 0x45C670: a payload already on the list is left where it is; else it goes on at the tail.
    bool add(std::uint32_t x) {
        if (contains(x)) return false;
        v.push_back(x);
        return true;
    }
    // 0x4A1740: the first node holding x goes, the order of the rest is kept.
    bool remove(std::uint32_t x) {
        const auto it = std::find(v.begin(), v.end(), x);
        if (it == v.end()) return false;
        v.erase(it);
        return true;
    }
    // The position of x, SIZE_MAX when it is not listed.
    std::size_t rank(std::uint32_t x) const {
        const auto it = std::find(v.begin(), v.end(), x);
        return it == v.end() ? std::numeric_limits<std::size_t>::max()
                             : static_cast<std::size_t>(it - v.begin());
    }
    void clear() { v.clear(); }
    std::size_t size() const { return v.size(); }
    bool empty() const { return v.empty(); }

    // The cursor walk 0x43D840 / 0x43D7F0: `f(payload)` may add to the list (the new tail is
    // visited when the walk reaches it) and may remove the payload it stands on (the cursor
    // steps to the node after it, as 0x4A1740's cursor fix-up does).
    template <class F>
    void walk(F&& f) {
        std::size_t pos = 0;
        while (pos < v.size()) {
            const std::uint32_t x = v[pos];
            f(x);
            if (pos < v.size() && v[pos] == x) ++pos;   // else removed: the next node sits at pos
        }
    }
};

// Orders `items` by their place on `l` (key(item) -> payload): listed ones in list order, then
// the unlisted ones in their given order (the readers that cannot write the list).
template <class T, class K>
void order_by_list(const OrderedList& l, std::vector<T>& items, K&& key) {
    std::stable_sort(items.begin(), items.end(), [&](const T& a, const T& b) {
        return l.rank(key(a)) < l.rank(key(b));
    });
}

// The sim-side form: orders by the list and APPENDS the unlisted ones (in their given order) to
// it, so the next read sees the same order. Stale entries are kept (retail unlinks only at its
// removal sites; the weekly reconcile drops them).
template <class T, class K>
void settle_list(OrderedList& l, std::vector<T>& items, K&& key) {
    order_by_list(l, items, key);
    for (const T& it : items) l.add(key(it));
}

// The gang command's person lists (+0xFC, +0x11C, +0x13C, +0x15C, +0x1BC) and its cell lists
// (+0x1DC, +0x1FC, +0x21C, +0x23C, +0x25C); +0x27C is World::recruit_lists_.
struct GangLists {
    OrderedList lt_fc;     // +0xFC lieutenants (the gang page's tabs)
    OrderedList lt_11c;    // +0x11C second lieutenant list
    OrderedList pool;      // +0x13C hoods
    OrderedList parked;    // +0x15C parked men
    OrderedList posted;    // +0x1BC posted class-28 men
    // cell indices: [0] +0x1DC, [1] +0x1FC, [2] +0x21C, [3] +0x23C, [4] +0x25C
    std::array<OrderedList, 5> cells;
};
constexpr std::size_t kCellList1DC = 0, kCellList1FC = 1, kCellList21C = 2, kCellList23C = 3,
                      kCellList25C = 4;

// A lieutenant's / head's per-person lists: +0x1A0 his men, +0x1C0 his class-28 heads, +0x1E0 men
// found held; a head's +0x114 crew. The recode keeps one crew order per leader (entity index + 1):
// `crew` is the +0x1A0 / +0x114 order of the men whose crew_leader_index1 names him.
struct PersonLists {
    OrderedList crew;
};

}  // namespace goc::core
