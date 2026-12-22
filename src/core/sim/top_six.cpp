// / � the city's weekly top-6 most-wanted table (city+0x1E4,
// six Entity* slots, count city+0x2EE4; �1.3 / weekly step 39).
//
// The rebuild 0x5C4C20 (0x65FA00 @0x408A7B, between the power shares 0x6608E0
// and the stats row 0x43B370) zeroes the six slots and the count, then for
// each of the four gang commands city[127..130] submits to the ranker
// 0x5C52E0 (via 0x408201): the accountant +0x488, the lawyer +0x48C, the
// command himself, then each LIEUTENANT of his +0xFC list (L38 / L56, gang 2 through
// 0x40733D / 0x40947B, gang 3 through 0x5C4E20) and 0x5C5020 on him: his +0x1A0 team,
// then each of his +0x1C0 heads followed by that head's +0x114 crew. After the fourth gang
// the city's hood list +0x64. Not walked: the second-list lieutenants +0x11C,
// the pool +0x13C, the posted managers +0x1BC, the recruits +0x27C, the reserve +0x124.
//
// The ranker 0x5C52E0 takes a person when its i16 +0x7C (suspicion) >= 10 and
// +0x84 bit 7 (held) is clear, with no life, gang or duplicate test: a sorted insert,
// highest first, before the first slot that is STRICTLY lower (equals keep their
// submission order); when all six are full the newcomer must beat slot 5 strictly, and
// the shifted-out last slot falls off. The tail makes every slot's person known
// to all four gangs (top_six_mark_known).
//
// The tick purge 0x6635D0 compacts out every slot whose +0x24 bits 27-29
// (the destroyed state) are set; the recode filters dead persons at read
// time, which leaves the same survivors in the same order (nothing inserts
// between rebuilds). The table persists in the save (0x432780 reads count +
// ids; GOCS v50 here).
//
// Consumers (exhaustive scan of the corpus): the Most Wanted report fill 0x6C7390
// (book right page 8, 0x475DA0's six cards), the rebuild's own naming tail, the purge
// 0x6635D0 and the two save writers. The tag-36 spies (vtable 0x780D28) do NOT read it: the
// waypoint builder 0x631190 walks the four commands' HQ cells (core/move/spy_patrol).
//
// Recode representation: retail's lists are the roster links (Entity::crew_leader_index1 =
// +0xC0, head_index1 = +0xBC, the posted-manager runners, second_list). A dead man other than
// a not-yet-delisted lieutenant is off every list in retail (0x6F22D0's dead arm) where the
// recode keeps his links, so a dead man of a team / crew / the hood list is not submitted.
#include "core/sim/top_six.h"

#include <cstddef>

namespace goc::core {

bool top_six_submit(TopSix& t, const std::vector<Entity>& people,
                    std::uint32_t index1) {
    if (index1 == 0 || index1 > people.size()) return false;
    const Entity& e = people[index1 - 1];
    const std::int16_t v = e.suspicion;
    // 0x5C52E0 gate: (i16)+0x7C >= 10 and +0x84 bit 7 (held: arrested or in custody) clear; no
    // life test, no gang test, no duplicate test (a man on two lists may take two slots).
    if (v < 10 || e.arrested || e.custody) return false;
    const auto value = [&](std::uint32_t i1) {
        return people[i1 - 1].suspicion;
    };
    std::size_t at = 0;
    if (t.count == t.slot.size()) {
        if (value(t.slot[t.slot.size() - 1]) >= v) return false;
        while (at < t.slot.size() && value(t.slot[at]) >= v) ++at;
    } else {
        while (at < t.count && value(t.slot[at]) >= v) ++at;
        ++t.count;
    }
    for (std::size_t k = t.slot.size() - 1; k > at; --k) t.slot[k] = t.slot[k - 1];
    t.slot[at] = index1;
    return true;
}

TopSix top_six_rebuild(const std::vector<Entity>& people,
                       const std::array<GangSpecials, 4>& gangs,
                       const std::vector<char>* posted,
                       const std::vector<std::uint32_t>* hood_list) {
    TopSix t;
    const auto submit = [&](std::size_t i) {
        top_six_submit(t, people, static_cast<std::uint32_t>(i + 1));
    };
    const auto is_posted = [&](std::size_t i) {
        return posted != nullptr && i < posted->size() && (*posted)[i] != 0;
    };
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        const GangSpecials& s = gangs[g];
        if (!s.present) continue;
        const int gi = static_cast<int>(g);
        // 0x5C4C20: +0x488, +0x48C, the command (no life test: the purge ran first).
        for (const std::uint32_t i1 : {s.accountant1, s.lawyer1, s.command1})
            if (i1 > 0 && i1 <= people.size()) submit(i1 - 1);
        // The man stands on one of the gang's walked lists (jailed men are on the police jail
        // bank, section-15 units and no-employer men on none).
        const auto listed = [&](const Entity& e) {
            return on_gang_lists(e, gi, people) && !e.convicted &&
                   !(e.source_section == 15 && e.raw_tag == 28);
        };
        const auto lieutenant = [&](const Entity& e) {
            return listed(e) && e.raw_tag == 28 && e.type_index == 31 && !e.second_list &&
                   !e.delisted;
        };
        const auto head_of = [&](const Entity& e, std::size_t i, std::uint32_t l1) {
            return listed(e) && e.alive && e.raw_tag == 28 && e.type_index != 31 &&
                   e.crew_leader_index1 == l1 && !is_posted(i);
        };
        // The command's +0xFC list: each lieutenant, then 0x5C5020 on him.
        for (std::size_t li = 0; li < people.size(); ++li) {
            if (!lieutenant(people[li]) || people[li].gang != gi) continue;
            const auto l1 = static_cast<std::uint32_t>(li + 1);
            submit(li);
            // His +0x1A0 team. CHOICE (representation): the recode keeps a man's
            // team link (+0xC0) while he stands in a head's squad, where retail has him on
            // the head's +0x114 alone; a man whose squad leader (+0xBC) is a head of this
            // lieutenant is therefore walked under that head, not here.
            for (std::size_t i = 0; i < people.size(); ++i) {
                const Entity& m = people[i];
                if (i == li || !m.alive || !listed(m) || m.crew_leader_index1 != l1) continue;
                // A class-28 head is on +0x1C0 (walked below), a posted one on +0x1BC.
                if (m.raw_tag == 28) continue;
                const std::uint32_t h1 = m.head_index1;
                if (h1 != 0 && h1 <= people.size() && head_of(people[h1 - 1], h1 - 1, l1))
                    continue;
                submit(i);
            }
            // His +0x1C0 heads, each followed by the head's +0x114 crew.
            for (std::size_t hi = 0; hi < people.size(); ++hi) {
                if (!head_of(people[hi], hi, l1)) continue;
                const auto h1 = static_cast<std::uint32_t>(hi + 1);
                submit(hi);
                for (std::size_t i = 0; i < people.size(); ++i) {
                    const Entity& m = people[i];
                    if (i == hi || !m.alive || !listed(m) || m.head_index1 != h1) continue;
                    submit(i);
                }
            }
        }
    }
    // the city's hood list city+0x64, after the fourth gang.
    if (hood_list != nullptr)
        for (const std::uint32_t i1 : *hood_list) {
            if (i1 == 0 || i1 > people.size()) continue;
            const Entity& e = people[i1 - 1];
            if (e.kind != EntityKind::Person || !e.alive || e.convicted) continue;
            submit(i1 - 1);
        }
    return t;
}

// 0x5C4C20 (@0x5C4DDF-@0x5C4E12): every non-null slot is made known to the four
// gangs, 0x4077C0 = 0x4615A0 for g = 0..3 (OR only: +0x84 |= ((1 << g) & 0xF) << 8). The
// recode never stores a man's own gang bit (Entity::identity_known_to implies it).
void top_six_mark_known(const TopSix& t, std::vector<Entity>& people) {
    for (std::size_t k = 0; k < t.slot.size(); ++k) {
        const std::uint32_t i1 = t.slot[k];
        if (i1 == 0 || i1 > people.size()) continue;
        Entity& e = people[i1 - 1];
        std::uint8_t mask = 0x0F;
        if (e.gang >= 0 && e.gang < 4) mask = static_cast<std::uint8_t>(mask & ~(1u << e.gang));
        e.identity_known_mask = static_cast<std::uint8_t>(e.identity_known_mask | mask);
    }
}
std::vector<std::uint32_t> top_six_live(const TopSix& t,
                                        const std::vector<Entity>& people) {
    std::vector<std::uint32_t> out;
    for (std::size_t k = 0; k < t.count && k < t.slot.size(); ++k) {
        const std::uint32_t i1 = t.slot[k];
        if (i1 > 0 && i1 <= people.size() && people[i1 - 1].alive)
            out.push_back(i1);
    }
    return out;
}

}  // namespace goc::core
