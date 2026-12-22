// The test set-ups' hire. The rolled hire pool is retired (no
// production caller rolled it); a test that needs a man in the human gang mints a free
// one (World::debug_mint_free_person, no RNG draw), lists him on the human's +0x27C list
// and hires him through the hire screen's register (World::hire_listed: cmd 26 Pool for a
// hood, the specialist slot for a 26 / 27; 0x6D8D10). Returns his entity index (the last
// in the store), SIZE_MAX when no man could be hired.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/sim/world.h"

namespace goctest {

// Existing, already placed gang actor in a test. Model the employer link
// written at 0x6D8D10 without moving the man back to HQ or changing
// his role, equipment or crew. A gang number alone does not qualify him
// for the +2EC4 update (0x663EF0). Use hire_test_man for a new hire.
inline bool link_test_man(goc::core::World& w, std::size_t i) {
    auto& all = w.entities_mutable().all_mutable();
    if (i >= all.size()) return false;
    auto& e = all[i];
    if (e.kind != goc::core::EntityKind::Person || !e.alive ||
        e.raw_tag < 26 || e.raw_tag > 31 || e.gang < 0 || e.gang > 3 ||
        static_cast<std::size_t>(e.gang) >= w.gangs().size()) return false;
    e.no_employer = false;
    return true;
}

inline std::size_t hire_test_man(goc::core::World& w, std::uint8_t tag) {
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].human) { human = g; break; }
    if (human == SIZE_MAX) return SIZE_MAX;
    const std::size_t i = w.debug_mint_free_person(tag);
    if (i == SIZE_MAX) return SIZE_MAX;
    w.debug_list_recruit(human, static_cast<std::uint32_t>(i + 1));
    if (!w.hire_listed(i, goc::core::World::ListedHire::Pool)) return SIZE_MAX;
    return i;
}

}  // namespace goctest
