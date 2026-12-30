// The crew list (a head's retail +0x114), shared by the justice and police
// readers. Kept out of entity.h so its users alone rebuild.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

// 0x45C970,134-162: a new head goes to his team's +0x1C0
// tail. Call after setting +0xC0, only for a new record or a transfer.
// A man's +0x114 position is independent of his place on this list.
inline void append_team_head(const std::vector<Entity>& all, Entity& head) {
    head.team_head_seq = 0;
    if (!head.crew_leader_index1) return;
    for (const Entity& other : all)
        if (other.crew_leader_index1 == head.crew_leader_index1)
            head.team_head_seq = std::max(head.team_head_seq, other.team_head_seq);
    ++head.team_head_seq;
}

// +0x1C0 contains squad heads, separate from the idle pool at +0x1A0.
// Ties (including pre-stamp saves) retain their storage order.
inline std::vector<std::size_t> ordered_squad_heads(const std::vector<Entity>& all, std::size_t lt) {
    std::vector<std::size_t> heads;
    if (lt >= all.size()) return heads;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (i != lt && e.kind == EntityKind::Person && e.gang == all[lt].gang &&
            e.raw_tag == 28 && e.type_index != 31 && e.crew_leader_index1 == lt + 1 &&
            !e.detached && !e.delisted)
            heads.push_back(i);
    }
    std::stable_sort(heads.begin(), heads.end(), [&](std::size_t a, std::size_t b) {
        return all[a].team_head_seq < all[b].team_head_seq;
    });
    return heads;
}

// A crew head's +0x114 list, the ONE crew list every reader walks: the
// crime filer 0x4DB700 (suspects, heat, cop count), the class-29 challenge forward 0x6F8F90
// (to the +0xBC head), the submit's crew hold 0x4D9FB0 and the escort / weekly banks
// 0x746950 case 3 / 0x7425E0. Retail appends a man with +0xBC := head at the assembly 0x48FF60
// (@0x49134D-@0x491362), the meeting check-in 0x5226D0 (@0x5229FA / @0x522C32) and the row
// regroup 0x495C00; it unlinks him when he is regrouped under another head or heads
// his own row (0x495C00; 0x4D9C20's copy +0xBC := 0), at the lieutenant
// weekly 0x48E140 (@0x48E877-@0x48EA81, @0x48F03F-@0x48F07B) and at a death or demotion
// (0x4C7700, 0x496FF0 @0x49777D, 0x5226D0 case 28). The record's end 0x4C5D70 only marks the
// men (+0xB8 |= 2) and leaves the list. The recode's +0x114 is the +0xBC back-link itself
// (Entity::head_index1). head_seq tracks the current list position. The
// scenario reader appends the nested men in file order (0x449040),
// then resolves +0xBC separately (0x42F6F0, 0x42FB90).
// World::load binds the section-12 head IDs in fixup order. Do not infer
// a head from the combined lieutenant lists. The GOCS v97 tail has only store
// index and head id. Keep unstamped men in that order before later appends.
// Entity::squad is the live following set, emptied when the record ends.
// GUARD (named, kept from file_crime's team walk): only men of the head's own gang; a
// back-link across gangs is recode state a gang change left behind, never a retail list entry.
// The persons whose +0xBC names head1, in his +0x114 list's order (no gang guard: the meeting walks).
inline std::vector<std::uint32_t> crew_by_link(const std::vector<Entity>& all, std::uint32_t head1) {
    std::vector<std::uint32_t> out;
    if (head1 == 0 || head1 > all.size()) return out;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i + 1 != head1 && all[i].kind == EntityKind::Person && all[i].head_index1 == head1)
            out.push_back(static_cast<std::uint32_t>(i) + 1);
    std::stable_sort(out.begin(), out.end(), [&](std::uint32_t a, std::uint32_t b) {
        return all[a - 1].head_seq < all[b - 1].head_seq;
    });
    return out;
}

inline std::vector<std::uint32_t> crew_list(const std::vector<Entity>& all,
                                            std::uint32_t head1) {
    std::vector<std::uint32_t> out = crew_by_link(all, head1);
    if (out.empty()) return out;
    const int g = all[head1 - 1].gang;
    out.erase(std::remove_if(out.begin(), out.end(),
                             [&](std::uint32_t m1) { return all[m1 - 1].gang != g; }),
              out.end());
    return out;
}

// gaps1to1 r15: +0xBC := head1 as the append sites write it (0x40385F on the head's +0x114: a man already on
// the list keeps his place; a man put there afresh goes on at the tail). head1 == 0 unlinks him.
inline void link_head(std::vector<Entity>& all, std::size_t man, std::uint32_t head1) {
    Entity& m = all[man];
    if (head1 == 0) {
        m.head_index1 = 0;
        m.head_seq = 0;
        return;
    }
    if (m.head_index1 == head1) return;
    std::uint32_t top = 0;
    for (const Entity& e : all)
        if (e.head_index1 == head1 && e.head_seq > top) top = e.head_seq;
    m.head_index1 = head1;
    m.head_seq = top + 1;
}

}  // namespace goc::core
