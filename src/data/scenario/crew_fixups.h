// Section 12, steps 2 and 3. See, 0x432780 and 0x65EBC0.
// Keep this temporary schedule out of ScenarioExtras and native saves.
#pragma once

#include "data/scenario/section15.h"

namespace goc::data {

struct CrewFixups {
    enum class Kind { Opt, Raw, Mask, Pairs, Ids, Depot, Hood, Unsupported };
    struct Field { Kind kind; std::uint32_t value; };
    using List = std::vector<Field>;
    List city, doors, master, gangs;
    std::size_t after_spies = 0;
    std::size_t occupiers = 0;

    CrewLinks read(const Bytes& data, std::size_t start) const;
};

}  // namespace goc::data
