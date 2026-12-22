// Group D: the gang page's tabs.
//
// The tab builder 0x5FF5E0 (thunk 0x403EE0) zeroes the page's tab count +0x138
// (@0x5FF5EB) and fills its tab records +0x158 (stride 0x214, the person at +0) from
// the local gang's command (dword_7C0024[132]) +0xFC list, one record per
// non-null entry (@0x5FF644-@0x5FF66F). The command himself (class 30, the recode's
// raw_tag-31 boss) is on none of his own lists, so he is never a tab. The
// readers of those records:
//  - 0x682980 (the prisoner card's Assault): the best Fists +0xAD and
//    Intelligence +0x80 over the page's tabs (@0x682985);
//  - 0x6808C0 / 0x680980 (the Team hire, net cmd 15): the selected tab's person
//    (page +0x158 + 0x214 * +0x13C) is the 0x284 whose team method 0x48DE90
//    (thunk 0x4028BA, @0x680B79) takes the hire;
//  - the team assignment 0x67ED30 (the selected tab @0x67ED63, as the book's drag).
//
// The recode's +0xFC list (U13 / U17 / T1 / G2): the gang's rank-28 men (live, or a dead
// lieutenant the rollover has not released yet),
// less the section-15 team and owner records (on the city's mobile list, not a
// gang list), the authored owners (+0x1BC) and second list (+0x11C), a man the raid
// re-made onto +0x11C (0x6F8F90 @0x6F9239, Entity::second_list), and a
// promoted meeting host (class byte 28, a 0x160 on no list). In entity order.
// The authored lists are the human's, as the page reads; for another gang the
// AI's runtime +0x11C hires (0x6D7080) are not told apart (no reader needs it).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/world.h"

namespace goc::core {

// The gang page's tabs of gang `g` (entity indices), at most `cap` (the page has
// 8 records). g < 0 (no human gang) matches nobody, as the app's lookup did.
// 0x6D7AD0 may supply all potential lieutenants of g in store order.
// Keep the entire +0xFC set for order_lt_fc, including men without cars.
inline std::vector<std::size_t> command_tabs(const World& w, int g, std::size_t cap = 8,
                                            const std::vector<std::size_t>* candidates = nullptr) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    std::vector<std::uint32_t> owners;
    std::vector<std::uint32_t> second;
    if (g >= 0 && g < 4 && w.scenario_extras().gang_detail.ok) {
        const auto& gd = w.scenario_extras().gang_detail.gangs[static_cast<std::size_t>(g)];
        for (const auto& m : gd.owners) owners.push_back(m.id);
        for (std::size_t k = gd.lieutenants_first; k < gd.lieutenants.size(); ++k)
            second.push_back(gd.lieutenants[k].id);
    }
    const auto count = candidates ? candidates->size() : all.size();
    for (std::size_t k = 0; k < count; ++k) {
        const auto i = candidates ? (*candidates)[k] : k;
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        // (the user's ruling 2026-11-29): 0x5FF5E0 takes every
        // non-null +0xFC entry with no life test, and the Die writes no gang list, so a
        // dead lieutenant keeps his tab (his team listed under it) until the rollover's
        // release unlists him (0x48E140 L1247 / 0x6DF710, World::release_dead_heads:
        // Entity::delisted). A body (the death column, a fall, a burning run) only: a man
        // the verdict removed (alive cleared, no Die) or the card's execution (card_kill,
        // which releases his team at once) shows no tab, as before.
        if (!e.alive &&
            (e.delisted || !(e.action == 13 || e.falling || e.burning)))
            continue;
        if (e.gang != g) continue;
        if (e.raw_tag != 28) continue;
        // T1: a section-15 team / owner record (stream tags 31 / 28) is on the city's
        // mobile list (0x450F80 cases 28 / 31 @0x454500 / 0x4545B7), on no gang list.
        if (e.source_section == 15) continue;
        // U13: the sections 6-9 owner list (0x160 records on +0x1BC).
        // Teamsched round 10: a 0x6D5870 record of this week (fc_listed) is a fresh 0x284 on
        // +0xFC whatever authored id he carried before.
        if (!e.fc_listed && e.source_section == 6 + g &&
            std::find(owners.begin(), owners.end(), e.id) != owners.end())
            continue;
        // U17: the second authored list (+0x11C).
        if (!e.fc_listed && e.source_section == 6 + g &&
            std::find(second.begin(), second.end(), e.id) != second.end())
            continue;
        // U17: a meeting host the recode promoted to rank 28 is retail's
        // 0x160 (0x5226D0), class byte 28 on type_index. Every +0xFC man
        // carries class 31 (0x499F80, the listed hire, the authored 0x284 records,
        // citygen's v74 since G2, 0x6CC190).
        if (e.type_index == 28) continue;
        // Stage 2: a raided pool hood re-made a 0x284 is appended to
        // +0x11C (0x68BE60 @0x6F9239), not +0xFC.
        if (e.second_list) continue;
        out.push_back(i);
    }
    // 0x5FF5E0 walks the +0xFC list in insertion order (a promoted hood, appended at
    // the tail by 0x67DC90 @0x67DD7B / 0x680E40 @0x681020, is the last tab).
    w.order_lt_fc(g, out);
    if (out.size() > cap) out.resize(cap);
    return out;
}

// True when entity `i` is one of gang g's page tabs.
inline bool is_command_tab(const World& w, int g, std::size_t i) {
    const std::vector<std::size_t> tabs = command_tabs(w, g);
    return std::find(tabs.begin(), tabs.end(), i) != tabs.end();
}

}  // namespace goc::core
