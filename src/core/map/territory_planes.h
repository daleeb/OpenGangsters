// The City Plan / Rooftop territory planes city[610..613]
// (map+0x988..0x994), four W*H byte planes (index bx + W*by) that both views
// draw from, built by 0x5C3C80 (thunk 0x4082F6) - NOT per frame.
//
// Retail rebuilds them only from 0x5FD8A0 (@0x5FD96E, L37, before the paper
// 0x596640 at L69), i.e. at the HUD's creation (vt+0x08 0x5FD740): session
// start (0x72BA90), every week's management-screen entry (0x738AA0 via the
// week-ended interstitial), a load (0x703BC0), a new city (0x7045F0) and a
// restart (0x7047D0); and the section-3 load 0x450F80 fills them as read.
// Between those the draw shows the stored bytes, so mid-week claim or
// knowledge changes do not show until the next rebuild.
#pragma once

#include "core/map/city_grid.h"

namespace goc::core {

// 0x556020 (thunk 0x404BF6): gang g "shows" in block (bc, br) to the local
// gang: one of the block's inner 3x3 cells owned (vt+0x58) or protected
// (vt+0x60) by g is known to the local gang (vt+0x90).
bool block_shows_gang(const CityGrid& grid, int bc, int br, int local, int g);

// 0x5C3C80. `local` = map+0x505 (the human gang; -1 = none, every
// plane 0). The +0x53C bit grid the original also writes
// has no reader in play (a dead store) and is not modelled.
void rebuild_territory_planes(const CityGrid& grid, int local);

}  // namespace goc::core
