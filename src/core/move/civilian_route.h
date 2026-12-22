#pragma once

#include "core/move/civilian_director.h"
#include "core/move/movement.h"

namespace goc::core {

// 0x564060's door scan for MovementSystem::route_goals: CivilianDirector::door_exit_5c4610 (0x4065F0 =
// 0x6071E0 with the 0x408AEE master retry) and resolve_5c4610 (0x408AEE).
struct CivilianRouteArms final : MovementSystem::RouteArms {
    CivilianRouteArms(const CivilianDirector& c, const MovementSystem& m) : civ(c), mv(m) {}
    bool door_exit(int col, int row, IRng& rng, int& oc, int& orow, int& osx, int& osy) const override {
        CivilianDirector::DoorPoint p;
        if (!civ.door_exit_5c4610(col, row, mv, rng, p)) return false;
        oc = p.col;
        orow = p.row;
        osx = p.sub_x;
        osy = p.sub_y;
        return true;
    }
    void resolve_master(int& col, int& row) const override { civ.resolve_5c4610(col, row, mv); }
    const CivilianDirector& civ;
    const MovementSystem& mv;
};

}  // namespace goc::core
