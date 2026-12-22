// Precompiled header for the pure libraries (goc_data, goc_assets, goc_platform):
// the standard-library headers most of src/ includes, nothing project-specific.
// Build-speed only; every .cpp still includes what it uses. See GOC_USE_PCH in
// src/CMakeLists.txt.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
