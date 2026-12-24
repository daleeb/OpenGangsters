# The game's own transport between pretend home routers. Not part of the normal build: it needs
# GameNetworkingSockets' test library, which has a pretend network in it (loopback addresses only; nothing
# leaves the PC and no firewall asks). See, "Through routers".
#   cmake -S tests/nat -B <dir> -DGOC_BUILD=<a build folder of the game>
#   cmake --build <dir> --config Release
#   python tests/nat/nat_test.py <dir>/Release/nat_test.exe <GNS source>/tests/stun_server.py
cmake_minimum_required(VERSION 3.24)
project(goc_nat CXX C)
set(CMAKE_CXX_STANDARD 20)
set(GOC_BUILD "" CACHE PATH "A build folder of the game, for the sources and libraries it has fetched")
set(_net "${GOC_BUILD}/_net")
list(APPEND CMAKE_PREFIX_PATH "${_net}/pb")
set(Protobuf_USE_STATIC_LIBS ON)
set(BUILD_TESTS ON CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIB ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
if(WIN32)
    set(USE_CRYPTO BCrypt CACHE STRING "" FORCE)
endif()
add_subdirectory("${_net}/g/src/goc_gamenetworkingsockets" gns EXCLUDE_FROM_ALL)
set(_src "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
add_executable(nat_test nat_test.cpp ${_src}/net/gns_transport.cpp ${_src}/net/net_session.cpp ${_src}/net/auth.cpp)
target_compile_definitions(nat_test PRIVATE GOC_MULTIPLAYER=1)
target_include_directories(nat_test PRIVATE ${_src}
    "${_net}/g/src/goc_gamenetworkingsockets/include" "${_net}/g/src/goc_gamenetworkingsockets/src/steamnetworkingsockets/clientlib")
target_link_libraries(nat_test PRIVATE GameNetworkingSockets::static_mock)
if(WIN32)
    target_link_libraries(nat_test PRIVATE bcrypt)
endif()
