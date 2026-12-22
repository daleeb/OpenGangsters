// Precompiled header for goc_core / goc_present / goc_game: the standard-library
// set plus World (core/sim/world.h pulls in most of the simulation headers, and
// 200+ translation units re-parsed it). Build-speed only; every .cpp still
// includes what it uses. See GOC_USE_PCH in src/CMakeLists.txt.
#pragma once

#include "pch_std.h"

#include "core/sim/world.h"
