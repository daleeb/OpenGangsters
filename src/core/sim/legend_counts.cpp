// The legend window's counts (0x543630) over the census words (0x669390).
#include <cstddef>
#include <vector>

#include "core/sim/world.h"

namespace goc::core {

// 0x543630 (054/00543630.txt). this+344 is the gang (0xFF = none), this+356 / +357 / +358 the three
// strip states (1 = the lit mode), this+340 the count array (one int per record: the legal records
// city[632] in order, then the 15 illegal records at city +0xA2C, 132 bytes each).
std::vector<int> World::legend_counts(int gang, int mode, int local_gang) const {
    std::vector<int> out;
    if (!econ_state_) return out;
    const auto& recs = econ_state_->records;
    const auto& ills = econ_state_->illegal_records;
    const std::size_t nl = recs.size();
    out.assign(nl + ills.size(), 0);
    if (gang == 0xFF) {
        // NumberPresent (+0x64) >> 6 per legal record.
        for (std::size_t k = 0; k < nl; ++k) out[k] = recs[k].number_present >> 6;
        // every tile of the map, kind 1, or kind 2 with vt+0x90(local) = 0, into the Empty
        // Land record this[625] (the store holds every cell of the 5 x 5 block, masters and parts).
        int lots = 0;
        if (grid_)
            for (const Cell& c : grid_->cells())
                if (c.type == 1 || (c.type == 2 && !c.known_to(local_gang))) ++lots;
        const int el = econ_state_->empty_land_index();
        if (el >= 0 && static_cast<std::size_t>(el) < nl) out[static_cast<std::size_t>(el)] = lots;
        // for gangs 0..3 (0x4017E9), each premises of the gang's +0x1FC list
        // (ai_premises_list's rule: the type-2 masters the gang owns) that the local gang knows
        // (vt+0x90) adds one to its illegal type (+0x54).
        if (grid_)
            for (int g = 0; g < 4; ++g)
                for (const Cell& c : grid_->cells())
                    if (c.premises && c.premises->owner_gang == g && c.premises->ill_type <= 14 &&
                        c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                        static_cast<std::size_t>(c.premises->ill_type) < ills.size() &&
                        c.known_to(local_gang))
                        ++out[nl + c.premises->ill_type];
        return out;
    }
    if (gang < 0 || gang > 3) return out;
    const auto gi = static_cast<std::size_t>(gang);
    // +356 the racket word (+0x78 / +0x5E), +357 the run word (+0x70 / +0x56), +358 the
    // racket word less the run word.
    for (std::size_t k = 0; k < out.size(); ++k) {
        int racket = 0, run = 0;
        if (k < nl) {
            racket = static_cast<std::int16_t>(recs[k].racket_per_gang[gi]);
            run = static_cast<std::int16_t>(recs[k].owned_per_gang[gi]);
        } else {
            racket = static_cast<std::int16_t>(ills[k - nl].racket_per_gang[gi]);
            run = static_cast<std::int16_t>(ills[k - nl].owned_per_gang[gi]);
        }
        out[k] = mode == 0 ? racket : mode == 1 ? run : racket - run;
    }
    return out;
}

bool World::legend_row_listed(int record, int gang, int mode) const {
    if (gang == 0xFF) return true;   // the whole row table
    if (!econ_state_ || gang < 0 || gang > 3 || record < 0) return false;
    const auto& recs = econ_state_->records;
    const auto& ills = econ_state_->illegal_records;
    const auto k = static_cast<std::size_t>(record);
    const auto gi = static_cast<std::size_t>(gang);
    int racket = 0, run = 0;
    if (k < recs.size()) {
        racket = static_cast<std::int16_t>(recs[k].racket_per_gang[gi]);
        run = static_cast<std::int16_t>(recs[k].owned_per_gang[gi]);
    } else if (k - recs.size() < ills.size()) {
        racket = static_cast<std::int16_t>(ills[k - recs.size()].racket_per_gang[gi]);
        run = static_cast<std::int16_t>(ills[k - recs.size()].owned_per_gang[gi]);
    } else {
        return false;
    }
    // +356 run or racket non-zero, +357 run non-zero, +358 racket - run > 0.
    if (mode == 0) return run != 0 || racket != 0;
    if (mode == 1) return run != 0;
    return racket - run > 0;
}

}  // namespace goc::core
