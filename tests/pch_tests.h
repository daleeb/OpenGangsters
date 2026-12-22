// Precompiled header for goc_tests: the standard-library set, the test harness
// and the two project headers nearly every test pulls in (World, dat_codec).
// Build-speed only; every test file still includes what it uses. See
// GOC_USE_PCH in src/CMakeLists.txt.
#pragma once

#include "pch_std.h"

#include <iterator>
#include <sstream>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
