# Valve's GameNetworkingSockets and the protobuf it needs, built as static
# libraries in projects of their own, so neither side sees the other's compile flags.
# No runtime files come with them. Defines the target goc_gns.
#
# protobuf 3.21.12 is the last line without Abseil. protoc and the library are built
# from the same source, as GNS requires. Encryption is Windows' own BCrypt there and
# the system's OpenSSL elsewhere.
include(ExternalProject)

set(_goc_net "${CMAKE_BINARY_DIR}/_net")
set(_goc_net_args
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
set(GOC_NET_JOBS 4 CACHE STRING "Compiler processes for the network libraries' one-time build")
set(_goc_net_static_crt OFF)
if(MSVC)
    # Each library is one big project, which MSBuild alone compiles one file at a time.
    set(_goc_net_flags "/DWIN32 /D_WINDOWS /MP${GOC_NET_JOBS}")
    if(GOC_STATIC_CRT)
        set(_goc_net_static_crt ON)
        list(APPEND _goc_net_args
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    if(GOC_TRIM_PATHS)
        # __FILE__ in the libraries' asserts must not carry the build machine's folders.
        file(TO_NATIVE_PATH "${_goc_net}" _goc_net_native)
        string(APPEND _goc_net_flags " /d1trimfile:${_goc_net_native}")
    endif()
    list(APPEND _goc_net_args
        "-DCMAKE_C_FLAGS=${_goc_net_flags}"
        "-DCMAKE_CXX_FLAGS=${_goc_net_flags} /EHsc")
endif()
get_property(_goc_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _goc_multi)
    list(APPEND _goc_net_args -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})
endif()

set(_goc_pb "${_goc_net}/pb")
set(_goc_gns "${_goc_net}/gns")
if(MSVC)
    set(_goc_pb_lib "${_goc_pb}/lib/libprotobuf$<$<CONFIG:Debug>:d>.lib")
    set(_goc_gns_lib "${_goc_gns}/$<CONFIG>/lib/GameNetworkingSockets_s.lib")
else()
    set(_goc_pb_lib "${_goc_pb}/lib/libprotobuf$<$<CONFIG:Debug>:d>.a")
    set(_goc_gns_lib "${_goc_gns}/$<CONFIG>/lib/libGameNetworkingSockets_s.a")
endif()
# Ninja and Make want to know who makes a linked file; they build one configuration.
set(_goc_pb_made "")
set(_goc_gns_made "")
if(NOT _goc_multi)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_goc_d d)
    endif()
    set(_goc_pb_made BUILD_BYPRODUCTS "${_goc_pb}/lib/libprotobuf${_goc_d}${CMAKE_STATIC_LIBRARY_SUFFIX}")
    set(_goc_gns_made BUILD_BYPRODUCTS
        "${_goc_gns}/${CMAKE_BUILD_TYPE}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}GameNetworkingSockets_s${CMAKE_STATIC_LIBRARY_SUFFIX}")
endif()

ExternalProject_Add(goc_protobuf
    URL      https://github.com/protocolbuffers/protobuf/releases/download/v21.12/protobuf-cpp-3.21.12.tar.gz
    URL_HASH SHA256=4eab9b524aa5913c6fffb20b2a8abf5ef7f95a80bc0701f3a6dbb4c607f73460
    PREFIX   "${_goc_net}/p"
    CMAKE_ARGS ${_goc_net_args}
        -DCMAKE_POLICY_DEFAULT_CMP0091=NEW   # lets the static runtime choice through
        -DCMAKE_INSTALL_PREFIX=${_goc_pb}
        -DCMAKE_INSTALL_LIBDIR=lib
        -Dprotobuf_BUILD_TESTS=OFF
        -Dprotobuf_BUILD_SHARED_LIBS=OFF
        -Dprotobuf_WITH_ZLIB=OFF
        -Dprotobuf_MSVC_STATIC_RUNTIME=${_goc_net_static_crt}
    BUILD_COMMAND   ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel ${GOC_NET_JOBS}
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
    ${_goc_pb_made})

if(WIN32)
    set(_goc_crypto BCrypt)
else()
    find_package(OpenSSL 1.1.1 REQUIRED)
    set(_goc_crypto OpenSSL)
endif()

ExternalProject_Add(goc_gamenetworkingsockets
    DEPENDS  goc_protobuf
    URL      https://github.com/ValveSoftware/GameNetworkingSockets/archive/d534c19aa760df3fb75fd20db13ba1932b8a5463.tar.gz   # v1.6.1
    URL_HASH SHA256=099d4b0ff1837f0f27c83d4ce05869ec1d32136866f69a3336cc137e951189ab
    PREFIX   "${_goc_net}/g"
    CMAKE_ARGS ${_goc_net_args}
        -DCMAKE_INSTALL_PREFIX=${_goc_gns}
        -DCMAKE_INSTALL_LIBDIR=lib
        -DCMAKE_PREFIX_PATH=${_goc_pb}
        -DProtobuf_USE_STATIC_LIBS=ON
        -DUSE_CRYPTO=${_goc_crypto}
        -DBUILD_STATIC_LIB=ON
        -DBUILD_SHARED_LIB=OFF
    BUILD_COMMAND   ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel ${GOC_NET_JOBS}
    # Per configuration: the library has the same file name in all of them.
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
                    --prefix ${_goc_gns}/$<CONFIG>
    ${_goc_gns_made})

# Not IMPORTED targets: the files do not exist when CMake configures.
add_library(goc_gns INTERFACE)
add_dependencies(goc_gns goc_gamenetworkingsockets)
target_include_directories(goc_gns SYSTEM INTERFACE
    "${_goc_gns}/$<CONFIG>/include/GameNetworkingSockets")
target_compile_definitions(goc_gns INTERFACE STEAMNETWORKINGSOCKETS_STATIC_LINK)
target_link_libraries(goc_gns INTERFACE "${_goc_gns_lib}" "${_goc_pb_lib}")
if(WIN32)
    target_link_libraries(goc_gns INTERFACE ws2_32 crypt32 winmm iphlpapi bcrypt)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(goc_gns INTERFACE OpenSSL::Crypto Threads::Threads)
    if(APPLE)
        target_link_libraries(goc_gns INTERFACE "-framework CoreFoundation")
    endif()
endif()
