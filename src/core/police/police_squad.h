// A (POLICE): the police squad objects. Retail's class-18 squad head is its own
// 0xCC object (ctor 0x742380) that owns its members (+0x98 list), car (+0xB8), captive (+0xBC) and
// crime (+0xC0), and sits on one of the department's five lists; the men are class-17 records
// whose +0x88 names the head. The recode keeps one entity per man and re-tags the head in place
// (0x748A60 builds a NEW object that keeps the id: the same observable state); the old record is
// cloned (detached) only when a lawyer's payroll node names him, which is the one reader that
// still reaches the record retail leaves behind.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

class OrderQueue;

// The department's five lists (chief object at city+0x29C), in the order 0x56D5E0 walks them.
enum class SquadList : std::uint8_t {
    Guard = 0,          // +0x118 (0x575330, order kind 1)
    Patrol = 1,         // +0x138 (0x575F40 / beats 0x577450, kind 14)
    Investigation = 2,  // +0x158 (0x576B30, kind 33)
    Backup = 3,         // +0x178 (0x576F50, kind 14)
    Post = 4,           // +0x198 (0x574DF0, kind 30)
};
inline constexpr std::size_t kSquadListCount = 5;

struct PoliceSquad {
    std::uint32_t head_index1 = 0;      // the class-18 head (entity index + 1)
    SquadList list = SquadList::Guard;
    std::vector<std::uint32_t> members;  // +0x98, append order (entity index + 1)
    std::uint32_t car_index1 = 0;       // +0xB8
    std::uint32_t captive_index1 = 0;   // +0xBC
    std::uint32_t crime_serial = 0;     // +0xC0 (not carried to a new head: 0x7450F0)
    // The allocator record the squad belongs to (0x575330 / 0x575F40: the anchor's col / row, the
    // record's list at +8); 0xFFFF = none (posts, backup, investigation, the area beats 0x577450).
    std::uint16_t rec_col = 0xFFFF;
    std::uint16_t rec_row = 0xFFFF;
    // Lane squads: the squad's message list, 0x745E30 (vt+0x60) appends {man, code} nodes (0x401B13)
    // and vt+0x58 0x745DE0 drains them in order through vt+0x5C 0x745E70, which the head's
    // constable Update 0x516A70 calls every 16th tick (World::police_squad_drain). Code 7 is the
    // one the recode makes (a member's sighting, 0x51AFF0). GOCS v242.
    struct Msg {
        std::uint32_t man_index1 = 0;
        std::uint8_t code = 0;
    };
    std::vector<Msg> inbox;
};

// The department's lists and the pool (+0x1B8: formers take from the head, disbands append at the
// tail). Every list is in append order.
class PoliceSquads {
public:
    std::vector<PoliceSquad>& squads(SquadList l) { return lists_[static_cast<std::size_t>(l)]; }
    const std::vector<PoliceSquad>& squads(SquadList l) const {
        return lists_[static_cast<std::size_t>(l)];
    }
    std::vector<std::uint32_t>& pool() { return pool_; }
    const std::vector<std::uint32_t>& pool() const { return pool_; }

    // The squad a head leads (nullptr when none). Pointers are valid until the next change.
    PoliceSquad* find(std::uint32_t head_index1);
    const PoliceSquad* find(std::uint32_t head_index1) const;
    // The squad a man serves (his +0x88), nullptr for a head, a free man or an unknown man.
    PoliceSquad* of_member(const Entity& man);
    std::size_t total_squads() const;
    bool empty() const { return total_squads() == 0 && pool_.empty(); }
    void clear();

private:
    std::array<std::vector<PoliceSquad>, kSquadListCount> lists_;
    std::vector<std::uint32_t> pool_;
};

// C (0x748A60 / 0x519900 / 0x7450F0's new head): the man `man_index` (a live class-17 constable
// off any squad) becomes a squad head on `list`. `raw_tag := 18`, `police_stats[1..2] := 0`
// (0x519900 copies only +0x70 and +0x73), `payroll_flags := 0` (the ctor's zero), the squad link
// +0x88 := 0, the four squeal bytes `attitude_crime[k] := h - f - 6` (0x74A900), his order queue
// is the caller's to drop; he leaves the pool. Returns false (nothing changed) for a man who is
// not a free live constable. When a lawyer's payroll node names him a detached class-17 clone of
// his old record is minted and the nodes are re-pointed at it (retail's old record, still named
// by pointer; 0x75D6E0 / 0x75DA90 keep acting on it). Appends the squad to `list`.
bool promote_to_squad_head(EntityStore& ents, PoliceSquads& sq, std::size_t man_index,
                           SquadList list);

// D: `man_index` joins the squad of `head_index` (appended to +0x98, +0x88 := head). He leaves
// the pool.
bool squad_add_member(EntityStore& ents, PoliceSquads& sq, std::size_t head_index,
                      std::size_t man_index);

// 0x575330 (trim): the squad's first member leaves it (+0x88 := 0, off +0x98) and goes
// to the pool tail. Returns his entity index + 1 (0: no member).
std::uint32_t squad_trim_member(EntityStore& ents, PoliceSquads& sq, std::size_t head_index);

// E (0x7425E0's disband arms): the head goes back to a constable (class 17, skills stay 0,
// `attitude_crime[k] := 200 + h - f` via 0x51B0E0, payroll flags clear), off its list, to the
// pool tail with +0x88 := 0; each member leaves the squad (+0x88 := 0) to the pool tail. The
// squad's car / captive / crime links are cleared (0x74AAB0). A payroll node that names the head
// moves to a detached class-18 clone. Returns false when `head_index` leads no squad.
bool demote_squad_head(EntityStore& ents, PoliceSquads& sq, std::size_t head_index);

// G (0x7450F0): the head `head_index` died. The first member whose life state is clear of the
// dying / dead bits (here: alive) becomes the new head: the squad moves to him in place in its
// list (members re-linked, car and captive carried, the crime not), he takes the class-18 state
// of C. No live member: the squad leaves its list and the dead head is dropped; returns 0. The
// new head's entity index + 1 otherwise.
std::uint32_t squad_head_died(EntityStore& ents, PoliceSquads& sq, std::size_t head_index,
                              const OrderQueue* orders = nullptr);

}  // namespace goc::core
