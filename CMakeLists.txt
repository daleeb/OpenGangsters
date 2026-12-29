cmake_minimum_required(VERSION 3.20)

project(OpenGangsters
    VERSION 1.7
    DESCRIPTION "Faithful C++/x64 reimplementation of Gangsters: Organised Crime"
    LANGUAGES C CXX)   # C: the vendored libsmacker decoder

# ---- Global settings -------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# FetchContent archives get extraction-time timestamps (CMP0135 NEW; CMake
# 4 warns when unset). The 3.20 floor predates the policy and skips this.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(MSVC)
    add_compile_options(/W4 /permissive- /Zc:preprocessor /utf-8 /EHsc)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

option(GOC_BUILD_TESTS "Build the test suite" ON)
option(GOC_FETCH_SDL "Fetch SDL3 via FetchContent if not found" ON)
# Off: no network library is fetched or linked, and the game has no multiplayer.
# macOS has no OpenSSL of its own: name one with OPENSSL_ROOT_DIR (Homebrew's openssl@3 does for this Mac's
# processor; installer/package_macos.sh builds one for both).
option(GOC_MULTIPLAYER "Build multiplayer (fetches GameNetworkingSockets and protobuf)" ON)
# Release packaging: link the MSVC runtime statically so the shipped exe
# needs no Visual C++ redistributable (the setup build turns this on).
option(GOC_STATIC_CRT "Link the MSVC C/C++ runtime statically" OFF)
if(MSVC AND GOC_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
# Release packaging: drop the build machine's folders from __FILE__ (the
# assert / error strings libsmacker and SDL compile in), so the shipped
# binaries carry no local paths. Set before the SDL fetch so SDL gets it too.
option(GOC_TRIM_PATHS "Strip the source / build folder prefix from __FILE__ (MSVC; elsewhere the network libraries' only)" OFF)
# Release packaging: build OpenGangsters.exe as a windowed program, so no
# console window opens beside the game (the setup build turns this on; dev
# builds keep the console the tools read).
option(GOC_GUI_SUBSYSTEM "Build OpenGangsters.exe without a console window (Windows)" OFF)
if(MSVC AND GOC_TRIM_PATHS)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" _goc_src_native)
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}" _goc_bin_native)
    add_compile_options("/d1trimfile:${_goc_src_native}" "/d1trimfile:${_goc_bin_native}")
endif()

# ---- Dependencies ----------------------------------------------------------
# SDL3 is the platform backend (window/input/audio/2D). Kept behind the
# platform layer's interfaces so the backend choice stays reversible.
include(FetchContent)

find_package(SDL3 QUIET CONFIG)
if(NOT SDL3_FOUND AND GOC_FETCH_SDL)
    message(STATUS "SDL3 not found; fetching release 3.4.12 via FetchContent")
    set(SDL_SHARED ON  CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST   OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS  OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
        URL      https://github.com/libsdl-org/SDL/releases/download/release-3.4.12/SDL3-3.4.12.tar.gz
        URL_HASH SHA256=f07b958a9ac5020fb7a44cadb957f658b2149c3c8abb4f63145fac9303249db7)
    FetchContent_MakeAvailable(SDL3)
endif()

# GCC / Clang warnings: set after the SDL fetch so they cover our targets
# only, not SDL's own sources. Partial aggregate initialisers ({a, b} with
# later members defaulted) are a deliberate idiom here and MSVC /W4 accepts
# them, so -Wmissing-field-initializers stays off.
if(NOT MSVC)
    add_compile_options(-Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
    # No fused multiply-add: Clang fuses a * b + c by default where the CPU has it
    # (every Apple chip), which rounds differently from the x64 builds, so one
    # save could play on differently per machine. MSVC and x64 GCC do not fuse.
    add_compile_options(-ffp-contract=off)
    # GCC 12-13 at -O3 report -Wstringop-overflow inside libstdc++'s vector growth
    # (vector<LaneGoal>::push_back in MovementSystem::lane_route): a known false
    # positive of that pass, not a write past any buffer of ours.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-Wno-stringop-overflow)
    endif()
endif()

# ---- Subprojects -----------------------------------------------------------
add_subdirectory(src)

if(GOC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

message(STATUS "OpenGangsters ${PROJECT_VERSION} configured (${CMAKE_BUILD_TYPE}).")
