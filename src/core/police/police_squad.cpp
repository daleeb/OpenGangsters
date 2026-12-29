// A: the police squad objects - see police_squad.h.
#include "core/police/police_squad.h"
#include "core/orders/orders.h"

#include <algorithm>

namespace goc::core {

namespace {

std::uint8_t crime_byte_head(const Entity& e, std::size_t k) {   // 0x74A900: h - f - 6
    return static_cast<std::uint8_t>(static_cast<int>(e.attitude_hostility[k]) -
                                     static_cast<int>(e.attitude_fear[k]) - 6);
}
std::uint8_t crime_byte_constable(const Entity& e, std::size_t k) {   // 0x51B0E0: 200 + h - f
    return static_cast<std::uint8_t>(200 + static_cast<int>(e.attitude_hostility[k]) -
                                     static_cast<int>(e.attitude_fear[k]));
}

void pool_remove(PoliceSquads& sq, std::uint32_t index1) {
    auto& p = sq.pool();
    p.erase(std::remove(p.begin(), p.end(), index1), p.end());
}

// A lawyer's payroll node that names `index1` keeps naming the record retail leaves behind: mint
// a detached copy of `old` (taken before the change) and re-point those nodes at it.
void strand_payroll_nodes(EntityStore& ents, std::uint32_t index1, const Entity& old) {
    auto& all = ents.all_mutable();
    bool named = false;
    for (const Entity& l : all)
        for (const Entity::PayrollNode& n : l.payroll)
            if (n.officer_index1 == index1) named = true;
    if (!named) return;
    Entity clone = old;
    clone.detached = true;
    // A runtime record: the save must make it again before it reads the records by position. Under the
    // constable's own mark every save written after this was refused at the entity count.
    if (clone.source_section < 0xFE) clone.source_section = 0xFE;
    clone.squad_index1 = 0;
    clone.payroll.clear();
    clone.id = 0xFFC00000u + static_cast<std::uint32_t>(ents.id_size());
    ents.add(clone);
    const auto fresh = static_cast<std::uint32_t>(ents.size());
    for (Entity& l : ents.all_mutable())
        for (Entity::PayrollNode& n : l.payroll)
            if (n.officer_index1 == index1) n.officer_index1 = fresh;
}

}  // namespace

PoliceSquad* PoliceSquads::find(std::uint32_t head_index1) {
    for (auto& l : lists_)
        for (PoliceSquad& s : l)
            if (s.head_index1 == head_index1) return &s;
    return nullptr;
}
const PoliceSquad* PoliceSquads::find(std::uint32_t head_index1) const {
    return const_cast<PoliceSquads*>(this)->find(head_index1);
}
PoliceSquad* PoliceSquads::of_member(const Entity& man) {
    return man.squad_index1 == 0 ? nullptr : find(man.squad_index1);
}
std::size_t PoliceSquads::total_squads() const {
    std::size_t n = 0;
    for (const auto& l : lists_) n += l.size();
    return n;
}
void PoliceSquads::clear() {
    for (auto& l : lists_) l.clear();
    pool_.clear();
}

bool promote_to_squad_head(EntityStore& ents, PoliceSquads& sq, std::size_t man_index,
                           SquadList list, GangSlots gangs) {
    auto& all = ents.all_mutable();
    if (man_index >= all.size()) return false;
    Entity& m = all[man_index];
    if (m.kind != EntityKind::Person || m.raw_tag != 17 || !m.alive || m.detached ||
        m.squad_index1 != 0)
        return false;
    const auto i1 = static_cast<std::uint32_t>(man_index) + 1;
    if (sq.find(i1) != nullptr) return false;
    const Entity old = m;                  // the record retail leaves behind
    strand_payroll_nodes(ents, i1, old);   // may reallocate: re-take the reference
    Entity& h = ents.all_mutable()[man_index];
    h.raw_tag = 18;
    h.police_stats[1] = 0;                 // 0x519900 copies only +0x70 / +0x73
    h.police_stats[2] = 0;
    h.payroll_flags = 0;                   // the ctor's zero (0x5160D0)
    h.police_offer_mask = 0;   // 0x5160D0 L37
    h.squad_index1 = 0;                    // 0x748A60 L8
    for (std::size_t k = 0; k < gangs; ++k) h.attitude_crime[k] = crime_byte_head(h, k);   // 0x74A8D0
    pool_remove(sq, i1);
    PoliceSquad s;
    s.head_index1 = i1;
    s.list = list;
    sq.squads(list).push_back(std::move(s));
    return true;
}

bool squad_add_member(EntityStore& ents, PoliceSquads& sq, std::size_t head_index,
                      std::size_t man_index) {
    auto& all = ents.all_mutable();
    if (head_index >= all.size() || man_index >= all.size() || head_index == man_index)
        return false;
    PoliceSquad* s = sq.find(static_cast<std::uint32_t>(head_index) + 1);
    Entity& m = all[man_index];
    if (!s || m.raw_tag != 17 || m.detached || m.squad_index1 != 0) return false;
    const auto mi1 = static_cast<std::uint32_t>(man_index) + 1;
    s->members.push_back(mi1);            // 0x45CC70 append at +0x98
    m.squad_index1 = s->head_index1;      // @0x575105 +0x88 := head
    pool_remove(sq, mi1);
    return true;
}

std::uint32_t squad_trim_member(EntityStore& ents, PoliceSquads& sq, std::size_t head_index) {
    PoliceSquad* s = sq.find(static_cast<std::uint32_t>(head_index) + 1);
    if (!s || s->members.empty()) return 0;
    const std::uint32_t mi1 = s->members.front();
    s->members.erase(s->members.begin());
    if (mi1 != 0 && mi1 <= ents.size()) ents.all_mutable()[mi1 - 1].squad_index1 = 0;
    sq.pool().push_back(mi1);
    return mi1;
}

bool demote_squad_head(EntityStore& ents, PoliceSquads& sq, std::size_t head_index,
                       GangSlots gangs) {
    auto& all = ents.all_mutable();
    if (head_index >= all.size()) return false;
    const auto hi1 = static_cast<std::uint32_t>(head_index) + 1;
    PoliceSquad* s = sq.find(hi1);
    if (!s) return false;
    const PoliceSquad gone = *s;
    auto& lst = sq.squads(gone.list);
    lst.erase(std::remove_if(lst.begin(), lst.end(),
                             [hi1](const PoliceSquad& q) { return q.head_index1 == hi1; }),
              lst.end());
    const Entity old = all[head_index];
    // The squad record retires; a payroll node naming it keeps naming a class-18 record.
    strand_payroll_nodes(ents, hi1, old);
    Entity& h = ents.all_mutable()[head_index];
    h.raw_tag = 17;                        // 0x519950: class 17, skills stay 0
    h.payroll_flags = 0;
    h.police_offer_mask = 0;   // 0x5160D0 L37
    h.squad_index1 = 0;
    for (std::size_t k = 0; k < gangs; ++k) h.attitude_crime[k] = crime_byte_constable(h, k);
    sq.pool().push_back(hi1);              // the new constable goes to the pool tail
    for (const std::uint32_t mi1 : gone.members) {
        if (mi1 == 0 || mi1 > ents.size()) continue;
        ents.all_mutable()[mi1 - 1].squad_index1 = 0;   // +0x88 := 0
        sq.pool().push_back(mi1);
    }
    return true;
}

// 0x579850: the current Patrol wins. Otherwise the loop
// overwrites the pair on EVERY pending Patrol, so the last one wins.
// 0x411FF0 leaves both outputs alone on an empty bitmap.
// 0x579850 still divides both by four, including on failure.
// A first empty bitmap has no defined pair to use.
static bool beat_contains(const OrderQueue& q, std::uint16_t region) {
    int x = -1, y = -1, stride = 0;
    const auto read = [&](const Order& o) {
        if (o.kind != OrderKind::Patrol) return;
        if (!o.area.w || !o.area.h) {
            if (x >= 0) { x /= 4; y /= 4; }
            return;
        }
        std::uint64_t sx = 0, sy = 0, n = 0;
        for (std::size_t j = 0; j < o.area.bits.size(); ++j) {
            if (!o.area.bits[j]) continue;
            for (unsigned b = 0; b < 8; ++b) {
                if (!(o.area.bits[j] & (0x80u >> b))) continue;
                const auto bit = j * 8 + b;
                sx += bit % o.area.w;
                sy += bit / o.area.w;
                ++n;
            }
        }
        // Stock 40x32 maps index the 10x8 beat grid as 8*x + y.
        //Match World::region_list's stride on other sizes.
        if (n) {
            x = static_cast<int>(sx / n);
            y = static_cast<int>(sy / n);
            stride = (o.area.h + 3) / 4;
        }
        if (x >= 0) { x /= 4; y /= 4; }
    };
    if (q.current() && q.current()->kind == OrderKind::Patrol) read(*q.current());
    else for (const auto& o : q.pending()) read(o);
    return x >= 0 && x * stride + y == region;
}

std::uint32_t squad_head_died(EntityStore& ents, PoliceSquads& sq, std::size_t head_index,
                              const OrderQueue* orders, GangSlots gangs) {
    auto& all = ents.all_mutable();
    if (head_index >= all.size()) return 0;
    const auto hi1 = static_cast<std::uint32_t>(head_index) + 1;
    PoliceSquad* s = sq.find(hi1);
    if (!s) return 0;
    const SquadList list = s->list;
    auto& lst = sq.squads(list);
    const std::size_t slot = static_cast<std::size_t>(s - lst.data());
    // the first member with +0x24 & 0x38000000 == 0 (alive).
    std::size_t pick = SIZE_MAX;
    for (std::size_t k = 0; k < s->members.size(); ++k) {
        const std::uint32_t mi1 = s->members[k];
        if (mi1 == 0 || mi1 > all.size()) continue;
        if (all[mi1 - 1].alive) { pick = k; break; }
    }
    // 0x7450F0 L106/188 -> 0x579850,167-169: unlink from the
    // patrol grid, append the heir at its tail. The department list keeps
    // its own slot. rec_row caches the kind-14 region (World::region_list).
    constexpr std::uint16_t beat = 0x8000;
    const bool on_beat = list == SquadList::Patrol && (s->rec_col & beat) &&
                         s->rec_row != 0xffff && (!orders || beat_contains(*orders, s->rec_row));
    std::uint16_t tail = beat;
    if (on_beat) {
        for (auto& other : lst) {
            if (&other == s || !(other.rec_col & beat) || other.rec_row != s->rec_row) continue;
            if (other.rec_col > s->rec_col) --other.rec_col;
            ++tail;
        }
    }
    if (pick == SIZE_MAX) {
        // no live member - the squad is gone with the head (the members are dead men).
        for (const std::uint32_t mi1 : s->members)
            if (mi1 != 0 && mi1 <= all.size()) all[mi1 - 1].squad_index1 = 0;
        lst.erase(lst.begin() + static_cast<std::ptrdiff_t>(slot));
        return 0;
    }
    const std::uint32_t ni1 = s->members[pick];
    PoliceSquad moved;
    moved.head_index1 = ni1;
    moved.list = list;
    if (on_beat) {
        moved.rec_col = tail;
        moved.rec_row = s->rec_row;
    }
    moved.car_index1 = s->car_index1;
    moved.captive_index1 = s->captive_index1;
    moved.crime_serial = 0;                     // the crime is not carried (0x7450F0)
    for (std::size_t k = 0; k < s->members.size(); ++k)
        if (k != pick) moved.members.push_back(s->members[k]);
    Entity& n = all[ni1 - 1];
    n.raw_tag = 18;                             // a new squad copied from him
    n.police_stats[1] = 0;
    n.police_stats[2] = 0;
    n.payroll_flags = 0;
    n.police_offer_mask = 0;   // 0x5160D0 L37
    n.squad_index1 = 0;
    for (std::size_t k = 0; k < gangs; ++k) n.attitude_crime[k] = crime_byte_head(n, k);
    for (const std::uint32_t mi1 : moved.members)
        if (mi1 != 0 && mi1 <= all.size()) all[mi1 - 1].squad_index1 = ni1;
    lst[slot] = std::move(moved);               // it takes the old one's list slot
    return ni1;
}

}  // namespace goc::core
