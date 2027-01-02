# Engine libraries + the game executable.
#
# Layering:
#   goc_data      : codecs + tables (no deps)         -> data/
#   goc_core      : simulation core (deps: goc_data)  -> core/
#   goc_platform  : SDL backend + vfs (deps: SDL3)    -> platform/
#   OpenGangsters     : the app (deps: all of the above)  -> game/, present/, assets/
#
# The pure layers (goc_data, goc_core) have NO platform/SDL dependency so they
# stay unit-testable and portable.

# ---- goc_util : dependency-free helpers (png, ...) ------------------------
add_library(goc_util STATIC
    util/png.cpp)
target_include_directories(goc_util PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_data : codecs + data tables (pure; no core dependency) -----------
add_library(goc_data STATIC
    data/codec/dat_codec.cpp
    data/xtx/xtx.cpp
    data/xtx/data_file.cpp
    data/xtx/table_copies.cpp
    data/xtx/xtx_tables.cpp
    data/xtx/constants.cpp
    data/xtx/combat_tables.cpp
    data/xtx/gen_tables.cpp
    data/xtx/unused_tables.cpp
    data/names/names_dat.cpp
    data/xtx/scenario_manifest.cpp
    data/xtx/actions_table.cpp
    data/xtx/vehicle_script.cpp
    data/section2/section2.cpp
    data/scenario/econ_state.cpp)
target_include_directories(goc_data PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_assets : original asset loaders (pal/tyl/spr) --------------------
add_library(goc_assets STATIC
    assets/pal/palette.cpp
    assets/tyl/tyl.cpp
    assets/spr/spr.cpp
    assets/locations_dat.cpp
    assets/furniture/furniture.cpp
    assets/damage/damage_dat.cpp
    assets/people/people.cpp
    assets/heads/heads.cpp
    assets/bmp/bmp.cpp
    assets/sound_dat.cpp
    assets/tooltips_dat.cpp)
# heads.cpp uses core/rng/rng.h (header-only Msvc1998Rng) — include path only,
# no link dependency; the layering stays assets-below-core.
target_include_directories(goc_assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_core : simulation core (+ the data->core scenario bridge) --------
add_library(goc_core STATIC
    core/rng/rng.cpp
    core/rules/custom_rules.cpp
    core/rules/characters.cpp
    core/rules/rule_tables.cpp
    core/rules/mod_tables.cpp
    core/map/city_grid.cpp
    core/map/city_gen.cpp
    core/map/road_vertex.cpp
    core/map/territory_planes.cpp
    core/sim/block_overlays.cpp
    core/tick/scheduler.cpp
    core/economy/economy.cpp
    core/economy/gang_finance.cpp
    core/economy/lot_churn.cpp
    core/combat/combat.cpp
    core/combat/choreo.cpp
    core/combat/bout.cpp
    core/move/birds.cpp
    core/move/movement.cpp
    core/move/ped_router.cpp
    core/move/civilian_director.cpp
    core/move/reporter_patrol.cpp
    core/move/spy_patrol.cpp
    core/move/traffic.cpp
    core/move/vehicle_mover.cpp
    core/move/vertex_queue.cpp
    core/move/traffic_mover.cpp
    core/move/driving.cpp
    core/move/car_planner.cpp
    core/move/rail.cpp
    core/orders/order_system.cpp
    core/orders/order_bout.cpp
    core/orders/group_time.cpp
    core/police/justice.cpp
    core/police/payroll.cpp
    core/police/witness.cpp
    core/police/police_squad.cpp
    core/police/raid_squad.cpp
    core/fire/fire_system.cpp
    core/fire/appearance_gen.cpp
    core/sim/meetings.cpp
    core/sim/legend_counts.cpp
    core/sim/ai_teams.cpp
    core/sim/news_digest.cpp
    core/sim/news_sections.cpp
    core/sim/street_look.cpp
    core/sim/police_look.cpp
    core/sim/keeper_attitudes.cpp
    core/sim/top_six.cpp
    core/sim/sim_log.cpp
    core/sim/world.cpp
    core/sim/booking.cpp
    core/sim/custom_scene.cpp
    core/sim/save_state.cpp
    data/scenario/scenario_load.cpp
    data/scenario/section15.cpp
    data/scenario/retail_save.cpp)
target_include_directories(goc_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_core PUBLIC goc_data)

# ---- goc_present : views + camera (no platform dep) -----------------------
add_library(goc_present STATIC
    present/camera/camera.cpp
    present/fx/transition_fade.cpp
    present/views/gang_art.cpp
    present/views/iso_view.cpp
    present/views/rooftop_view.cpp
    present/views/city_plan_view.cpp)
target_include_directories(goc_present PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_present PUBLIC goc_core goc_assets)

# ---- goc_platform : window / renderer / vfs / audio (SDL3 backend) --------
add_library(goc_platform STATIC
    platform/vfs/vfs.cpp
    platform/sdl/sdl_platform.cpp
    platform/stall_watchdog.cpp
    platform/double_click.cpp
    platform/audio/audio.cpp
    platform/update_check.cpp
    platform/shell_open.cpp
    platform/short_date.cpp
    platform/host_language.cpp)
target_include_directories(goc_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# UC1 update check: WinHTTP ships with Windows; on Linux libcurl is dlopen'd at
# run time (no link dependency; CMAKE_DL_LIBS is libdl on older glibc).
if(WIN32)
    target_link_libraries(goc_platform PRIVATE winhttp)
else()
    target_link_libraries(goc_platform PRIVATE ${CMAKE_DL_LIBS})
endif()
# dr_mp3 (vendored, single header): soundtrack decode in audio.cpp only.
target_include_directories(goc_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dr_mp3")
if(TARGET SDL3::SDL3)
    target_link_libraries(goc_platform PUBLIC SDL3::SDL3)
    target_compile_definitions(goc_platform PUBLIC GOC_HAVE_SDL3=1)
else()
    message(WARNING "SDL3 target not available; goc_platform builds in headless stub mode")
    target_compile_definitions(goc_platform PUBLIC GOC_HAVE_SDL3=0)
endif()

# ---- libsmacker : vendored Smacker (.smk) decoder (LGPL 2.1) ---------------
add_library(libsmacker STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/libsmacker/smacker.c")
target_include_directories(libsmacker PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/libsmacker")
if(MSVC)
    # Vendored code is not held to the project /W4 bar: silence its C4244/
    # C4267 narrowing + C4996 CRT-deprecation chatter (upstream style).
    target_compile_options(libsmacker PRIVATE /wd4244 /wd4267 /wd4996)
    target_compile_definitions(libsmacker PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---- goc_net : multiplayer connections. Knows nothing of the game or the sim. ----
add_library(goc_net STATIC
    net/auth.cpp
    net/gns_transport.cpp
    net/json.cpp
    net/lan_discovery.cpp
    net/memory_transport.cpp
    net/net_session.cpp
    net/web_winhttp.cpp)
target_include_directories(goc_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(WIN32)
    target_link_libraries(goc_net PRIVATE ws2_32 winhttp bcrypt)
endif()
target_compile_definitions(goc_net PRIVATE GOC_MULTIPLAYER=$<BOOL:${GOC_MULTIPLAYER}>)
if(GOC_MULTIPLAYER)
    include("${CMAKE_CURRENT_SOURCE_DIR}/net/gns.cmake")
    target_link_libraries(goc_net PRIVATE goc_gns)
    if(NOT WIN32)
        target_sources(goc_net PRIVATE net/web_openssl.cpp)   # the online list
        target_link_libraries(goc_net PRIVATE OpenSSL::SSL)
    endif()
endif()

# ---- goc_game : game-layer glue (cell info panel, menu font, ...) ---------
# The app shell's extracted modules live here too (FND: goc_tests
# links them); the game layer is the one layer that may link platform.
add_library(goc_game STATIC
    game/app_assets.cpp
    game/app_dumps.cpp
    game/update_check.cpp
    game/run_log.cpp
    game/manual.cpp
    game/mods.cpp
    game/cell_info.cpp
    game/mp/compat.cpp
    game/mp/match.cpp
    game/mp/match_setup.cpp
    game/mp/match_save.cpp
    game/mp/mp_front.cpp
    game/mp/online_list.cpp
    game/mp/online_room.cpp
    game/mp/mp_game.cpp
    game/mp/protocol.cpp
    game/display_modes.cpp
    game/menu_catalog.cpp
    game/page_transitions.cpp
    game/pixel_font.cpp
    game/qa_script.cpp
    game/reel_player.cpp
    game/session.cpp
    game/session_tick.cpp
    game/spr_font.cpp
    game/smk_player.cpp
    game/settings.cpp
    game/hof.cpp
    game/install_paths.cpp
    game/input_router.cpp
    game/sound_events.cpp
    game/soundtrack.cpp
    game/mixer_keys.cpp
    game/world_queries.cpp
    game/setup_cover.cpp
    game/sim_commands.cpp
    game/command_log.cpp
    game/ui/biz_popup.cpp
    game/ui/book/book_faces.cpp
    game/ui/book/book_paint.cpp
    game/ui/book/book_input.cpp
    game/ui/book/book_screen.cpp
    game/ui/book/book_state.cpp
    game/ui/book/drag_verbs.cpp
    game/ui/book/court_page.cpp
    game/ui/book/election_report.cpp
    game/ui/book/diplomacy_page.cpp
    game/ui/book/gang_tabs.cpp
    game/ui/book/accountant_page.cpp
    game/ui/book/payroll_card.cpp
    game/ui/book/captions.cpp
    game/ui/book/clipboard_panel.cpp
    game/ui/book/setup_picker.cpp
    game/ui/book/gang_page.cpp
    game/ui/book/graphs_page.cpp
    game/ui/book/graph_surface.cpp
    game/ui/book/hire_page.cpp
    game/ui/book/lawyer_page.cpp
    game/ui/book/ledger_page.cpp
    game/ui/book/map_page.cpp
    game/ui/press_label.cpp
    game/ui/book/news_page.cpp
    game/ui/book/objectives_page.cpp
    game/ui/book/resources_page.cpp
    game/ui/book/saveload_page.cpp
    game/ui/book/spread_chrome.cpp
    game/ui/bug_fixes.cpp
    game/easter_eggs.cpp
    game/ui/chrome.cpp
    game/ui/clock_window.cpp
    game/ui/custom_setup.cpp
    game/ui/drag_payload.cpp
    game/ui/match_panel.cpp
    game/ui/menu_custom_pages.cpp
    game/ui/menu_egg_pages.cpp
    game/ui/menu_mp_pages.cpp
    game/ui/menu_saves_page.cpp
    game/ui/menu_online_page.cpp
    game/ui/menu_screen.cpp
    game/ui/discord_link.cpp
    game/ui/update_notice.cpp
    game/ui/status_plate.cpp
    game/ui/msg_reader.cpp
    game/ui/tip_surface.cpp
    game/ui/quit_dialog.cpp
    game/ui/newspaper.cpp
    game/ui/street_overlays.cpp
    game/ui/order_box.cpp
    game/ui/street_screen.cpp
    game/ui/layout_file.cpp
    game/ui/focus_ring.cpp
    game/ui/watch_windows.cpp
    game/ui/rooftop_window.cpp
    game/ui/legend_windows.cpp
    game/ui/city_plan_window.cpp
    game/ui/window_stack.cpp
    game/ui/world_strip.cpp)
target_include_directories(goc_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_game PUBLIC goc_core goc_present goc_platform goc_util goc_net libsmacker)
# The title page's version tag reads the project version (one source for the
# game and the OpenGangsters setup). Only this file knows it, so a new version
# does not compile the whole game again.
set_source_files_properties(game/update_check.cpp PROPERTIES
    COMPILE_DEFINITIONS "GOC_VERSION_STRING=\"${PROJECT_VERSION}\"")
# install_paths: SHGetKnownFolderPath (shell32) + CoTaskMemFree (ole32).
if(WIN32)
    target_link_libraries(goc_game PRIVATE shell32 ole32)
endif()

# ---- OpenGangsters : the executable -------------------------------------------
add_executable(OpenGangsters
    game/main.cpp
    game/app.cpp)
target_include_directories(OpenGangsters PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(OpenGangsters PRIVATE goc_core goc_present goc_platform goc_game goc_util)
if(WIN32)
    target_sources(OpenGangsters PRIVATE game/res/OpenGangsters.rc)   # the program's icon
endif()
# No console window (GOC_GUI_SUBSYSTEM): the Windows subsystem, still entered
# through main(); main.cpp borrows the parent terminal's console when there is one.
if(WIN32 AND GOC_GUI_SUBSYSTEM)
    set_target_properties(OpenGangsters PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(OpenGangsters PRIVATE GOC_GUI_SUBSYSTEM=1)
    if(MSVC)
        target_link_options(OpenGangsters PRIVATE /ENTRY:mainCRTStartup)
    endif()
endif()

# ---- goc_render_scene : headless city->PNG render tool --------------------
add_executable(goc_render_scene game/render_scene_main.cpp)
target_include_directories(goc_render_scene PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_render_scene PRIVATE goc_present goc_platform goc_util goc_core)

# Copy the SDL3 shared lib next to the exe on Windows so it runs from the tree.
if(TARGET SDL3::SDL3 AND WIN32)
    add_custom_command(TARGET OpenGangsters POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:OpenGangsters>
        VERBATIM)
endif()

# Linux: the fetched libSDL3.so lands in bin/ beside the executables; an
# $ORIGIN rpath finds it there, in the build tree and in the release tarball.
if(UNIX AND NOT APPLE)
    set_target_properties(OpenGangsters goc_render_scene PROPERTIES
        BUILD_RPATH "\$ORIGIN" INSTALL_RPATH "\$ORIGIN")
endif()
# macOS: the same, plus the bundle's Contents/Frameworks.
if(APPLE)
    set_target_properties(OpenGangsters goc_render_scene PROPERTIES
        BUILD_RPATH "@executable_path"
        INSTALL_RPATH "@executable_path;@executable_path/../Frameworks")
endif()

# ---- Precompiled headers ---------------------------------------------------
# Build-speed only (no behaviour change): the STL set for the pure layers, the
# STL set + World for core / present / game. target_precompile_headers works
# for MSVC, GCC and Clang alike; GOC_USE_PCH=OFF restores the plain build.
# goc_present / goc_game / goc_assets reuse goc_core's / goc_data's PCH so each
# header is compiled once. (tests/CMakeLists.txt adds the goc_tests PCH.)
# Default ON for MSVC only: with GCC 13 the PCH build reports 17 -Warray-bounds
# false positives (std::string operator+ inlined through the PCH'd <string>) that
# the plain build does not, and the Linux build is held at 0 warnings. GCC /
# Clang can still opt in with -DGOC_USE_PCH=ON.
if(MSVC)
    set(_goc_pch_default ON)
else()
    set(_goc_pch_default OFF)
endif()
option(GOC_USE_PCH "Use precompiled headers (faster rebuilds)" ${_goc_pch_default})
if(GOC_USE_PCH)
    target_precompile_headers(goc_data PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pch_std.h")
    target_precompile_headers(goc_assets REUSE_FROM goc_data)
    target_precompile_headers(goc_platform PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pch_std.h")
    target_precompile_headers(goc_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pch_core.h")
    target_precompile_headers(goc_present REUSE_FROM goc_core)
    target_precompile_headers(goc_game REUSE_FROM goc_core)
endif()
