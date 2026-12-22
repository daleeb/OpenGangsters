// One Legal Proceedings node (0x6C6D00's 0x1C-byte record, appended by 0x6C70A0): the
// lawyer page's list at panel+15032 (head) / +15036 (count) / +15040 (current).
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace goc::core {

struct LegalNode {
    std::uint8_t state = 0;          // +8: 0 wanted, 1 arrested, 2 case dropped, 3 in court
    std::uint8_t agency = 0;         // +9: 0 the police, 1 the FBI (3: not written)
    std::uint32_t person1 = 0;       // +12: the suspect (entity index + 1); 0 for a court node
    std::uint32_t crime_serial = 0;  // +16: the crime
    int court_idx = -1;              // +20: the court case (index into court_cases()); -1 none
    // +24: the merged cells' bitmap (0x6C70A0 psL50-L100): fine cells of the crimes folded
    // into this node. The first crime's own cell is never in it.
    std::vector<std::pair<int, int>> merged_cells;
};

}  // namespace goc::core
