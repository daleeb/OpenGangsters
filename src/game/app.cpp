#include "game/app.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/heads/heads.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/sound_dat.h"
#include "assets/spr/spr.h"
#include "assets/tooltips_dat.h"
#include "assets/tyl/tyl.h"
#include "core/economy/economy.h"
#include "core/fire/appearance_gen.h"   // Simworks ground mask
#include "core/map/city_gen.h"
#include "core/rng/rng.h"
#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/data_file.h"
#include "data/xtx/scenario_manifest.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "game/app_dumps.h"
#include "game/armed_orders.h"
#include "game/cell_info.h"
#include "game/command_log.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/outcome_flow.h"
#include "game/hof.h"
#include "game/input_router.h"
#include "game/instance_guard.h"
#include "game/manual.h"
#include "platform/shell_open.h"
#include "game/menu_catalog.h"
#include "game/playing_tables.h"
#include "game/run_log.h"
#include "game/menu_flow.h"
#include "game/modal_stack.h"
#include "game/music_director.h"
#include "game/news_seam.h"
#include "game/page_transitions.h"
#include "game/ui/backdrop.h"
#include "game/pick_mode.h"
#include "game/pixel_font.h"
#include "game/qa_script.h"
#include "game/reel_player.h"
#include "game/easter_eggs.h"
#include "game/session.h"
#include "game/session_tick.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/smk_player.h"
#include "game/mixer_keys.h"
#include "game/mp/lobby_server.h"
#include "game/mp/mp_front.h"
#include "game/sound_events.h"
#include "game/sound_director.h"
#include "game/soundtrack.h"
#include "game/spr_font.h"
#include "game/target_gate.h"
#include "game/update_check.h"
#include "game/world_queries.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book_tables.h"
#include "game/ui/chrome.h"
#include "game/ui/clock_window.h"
#include "game/ui/desk_surround.h"
#include "game/ui/drag_payload.h"
#include "game/ui/focus_ring.h"
#include "game/ui/match_panel.h"
#include "game/ui/fb_rgba.h"
#include "game/ui/hud_style.h"
#include "game/ui/layout_file.h"
#include "game/ui/menu_screen.h"
#include "game/ui/msg_reader.h"
#include "game/ui/newspaper.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/person_chip.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "game/ui/ui_cues.h"
#include "game/ui/watch_windows.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/verb_picker.h"
#include "game/ui/widget.h"
#include "game/ui/window_stack.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/quit_dialog.h"
#include "game/ui/status_plate.h"
#include "game/ui/update_notice.h"
#include "game/ui/view_words.h"
#include "game/ui/world_strip.h"
#include "game/ui/fast_forward_lock.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/update_check.h"
#include "platform/double_click.h"
#include "platform/host_language.h"
#include "platform/stall_watchdog.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "present/views/gang_text.h"
#include "present/views/iso_view.h"
#include "present/views/poi_icons.h"
#include "util/path_text.h"
#include "util/png.h"

namespace goc::game {
namespace {

using goc::assets::Rgba;
namespace poi = goc::present::poi;   // T17 POI frame semantics
using ui::BookLeft;    // the setMode page pair (ui/book_tables.h)
using ui::BookRight;
using ui::PageSpace;   // the book's window transform (ui/page_space.h)
using ui::page_space;

// The shell palette (kBg .. kAccent) and the hud_text helpers live in
// game/ui/hud_style.h, shared with the extracted screen modules.

enum class AppState { Menu, Playing };

// The street selection (Selection) lives in game/frame_context.h.

// The sound-event playback adapter (SoundDirector) lives in game/
// sound_director.h, shared with the frame driver's sound feed.

// The nearest-neighbour stretch blits (game/ui/scaled_blit.h, shared
// with the extracted dump drivers).
using ui::draw_sprite_scaled;
using ui::draw_tile_scaled;

// Scene stems flow into save FILENAMES ("save:Week 1.011",
// "tutorial:Tutorial1") — on Windows the ':' turns the path into an NTFS
// alternate data stream on a 0-byte host file: the payload is invisible to
// every directory scan and silently lost on any non-NTFS copy. Every
// save-path composition routes the stem through core::sanitize_save_stem
// (save_state.h; Windows-illegal chars -> '_'). The GOCS header keeps the
// ORIGINAL stem, so loads and Continue resolve the right scene regardless
// of the filename.
using core::sanitize_save_stem;

// Bottom-left selection panel (in-window version of the click printf).
[[maybe_unused]] void draw_selection_panel(present::Framebuffer& fb, const Selection& sel,
                          const SprFont* font) {
    if (!sel.active) return;
    const int pad = 10, scale = 2;
    const int lh = hud_line_height(font, scale);
    std::vector<std::string> lines;
    // U1: the place row is the retail street form; the raw
    // cell reference never reaches the player surface.
    std::string pos = sel.location;
    if (sel.info.is_business) {
        lines.push_back(sel.info.kind_name);
        lines.push_back("PROFIT " + game::format_money(sel.info.profit) + "/WK" +
                        (sel.info.bankrupt ? "  [BANKRUPT]" : ""));
        lines.push_back("VALUE " + game::format_money(sel.info.value));
        lines.push_back("SECURITY " + sel.info.security_text);
    } else {
        lines.push_back(sel.info.kind_name.empty() ? "CITY GROUND" : sel.info.kind_name);
        if (!sel.info.type_text.empty()) lines.push_back(sel.info.type_text);
    }
    if (!pos.empty()) lines.push_back(pos);
    int w = 0;
    for (const auto& l : lines) w = std::max(w, hud_text_width(font, l, scale));
    const int h = static_cast<int>(lines.size()) * lh + pad * 2;
    const int x = 12, y = fb.h - h - 12;
    fill_rect_alpha(fb, x, y, w + pad * 2, h, kPanel, 215);
    outline_rect(fb, x, y, w + pad * 2, h, 2, kAccent);
    int ty = y + pad;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        hud_text(fb, font, x + pad, ty, scale, i == 0 ? kAccent : kWhite, lines[i]);
        ty += lh;
    }
}

// Hire / personnel card rows (640-space, right page) — game/ui/
// book/hire_page.h (shared with the drag machine's row-portrait registrar).

}  // namespace

int run(const AppConfig& cfg) {
    platform::Vfs vfs(cfg.game_root);

    // A fatal boot failure on an INTERACTIVE launch also
    // raises a modal error box (platform::show_fatal_error) — the single
    // stderr line was invisible to a player starting the game from Explorer
    // or PLAY.cmd. QA / tooling launches (the dumps, --qa-script,
    // --autoplay, --frames) stay stderr-only so an unattended run never
    // blocks on a dialog. Returns the exit code (1).
    const auto fatal_boot = [&](const std::string& what) {
        if (!tooling_launch(cfg))
            platform::show_fatal_error("OpenGangsters", what);
        return 1;
    };
    const std::string game_dir = util::path_text(vfs.root());

    // --- art + data tables (scene-independent) ---
    // game/app_assets owns the loads (palette, tiles, fonts, the
    // data tables, the mg_*/mh_* 640/800 book banks, the menu BMPs, the UI
    // sounds); false = the fatal art set is missing. run() keeps its
    // historical names as references into the one AppAssets object.
    AppAssets app_assets;
    // 0x72BA90 hands 0x5C2780 `dword_902860 == 7` (0x729EF0).
    app_assets.host_german = platform::host_is_german();
    if (!app_assets.load(vfs))
        return fatal_boot(
            "The original game's art could not be loaded (Graphics\\game.pal "
            "and the locations.tyl / locations.dat tile set).\n\nGame "
            "folder: " +
            game_dir +
            "\n\nOpenGangsters plays from an installed copy of "
            "Gangsters: Organised Crime. Check that install, or start the "
            "game with --game-root <folder>."
#ifndef _WIN32
            "\n\nOn Linux, copy the game's folder (from a Windows install, a "
            "Wine prefix, or the GOG installer unpacked with innoextract) to "
            "the folder named above, or set OPENGANGSTERS_GAME_ROOT."
#endif
            );
    auto& pal = app_assets.pal; auto& names_dat = app_assets.names_dat;
    auto& ui_font = app_assets.ui_font;
    // (tip_font: read by the StreetScreen's chip sizing.)
    // (The menu page BMPs + Menu Buttons.spr are read by game/ui/
    // menu_screen through the AppContext.)
    auto& ui_chrome = app_assets.ui_chrome;
    auto& heads_cat = app_assets.heads_cat;
    // (The 800 twins mh_* resolve inside game/ui/book/book_paint.)
    auto& sound_dat = app_assets.sound_dat;
    auto& help_topics = app_assets.help_topics;
    auto& mgmt_ok = app_assets.mgmt_ok;
    // --dump-help N (QA/tooling): print one Help.dat topic and exit
    // (game/app_dumps).
    if (cfg.dump_help_topic >= 0) {
        print_help_topic(help_topics, cfg.dump_help_topic);
        return 0;
    }

    // The audio device (the UI sound buffers it plays are app_assets').
    platform::AudioSystem audio;
    // The UI cues the extracted screen modules ring (click / deny /
    // telegram) behind game/ui/ui_cues.h; app.cpp rings them through it too
    // (one retail buffer volume, set below from the Log.dat curve).
    ui::AudioUiCues ui_cues{audio, app_assets};

    // Speech barks (Samples\{Male,Female}\*.wav via Speech_BarkNameTable),
    // positional one-shots and looping engine/footstep voices run through
    // the SoundEventService (game/sound_events) with the SoundDirector
    // adapter mapping its commands onto the device; buffers decode lazily.
    SoundDirector snd;
    snd.audio = &audio;
    snd.vfs = &vfs;
    snd.dat = sound_dat ? &*sound_dat : nullptr;
    snd.service.set_sound_dat(snd.dat);
    {
        std::filesystem::path log_path;
        if (auto p = vfs.resolve("Data/Log.dat")) log_path = *p;
        snd.service.set_pan_curve(PanCurve::from_file_or_synthetic(log_path));
        // The UI raws' buffer volume = Log.dat entry 2000 (0x6A57B0).
        ui_cues.set_gain(ui::ui_raw_gain(snd.service.pan_curve()));
        std::printf("[app] Log.dat pan curve %s\n",
                    log_path.empty() ? "absent - synthetic fallback" : "loaded");
    }


    // --- per-scene state; reloadable from the scenario menu ---
    // `sim_world` IS the World. Only the session lifecycle (the
    // Session below — scene load / generate, the GOCS snapshot apply, the
    // table injection) and the frame driver (advance + the sound
    // observer's feed drains) name it directly; the dump modes reach it
    // through the labelled QA-ONLY
    // `qa_world` alias (the --qa-script sim ops go through SimCommands' QA
    // verbs). The UI layer READS the const
    // `world` view and WRITES through `cmd` (game/sim_commands.h: stable
    // command ids, CmdResult refusals, ONE post-command hook installed
    // beside clip_rebuild_roster below) — compile-time purity.
    core::World sim_world;
    const core::World& world = sim_world;
    SimCommands cmd(sim_world, &snd.service);
    // GOC_CMD_LOG=<path> records the session's commands (tick + id +
    // payload, game/command_log) and writes the log at exit — the bug-repro
    // seam (replay() reproduces the sim from the same start). Each session
    // build restarts the log with that start's state hash; off = no log.
    const std::string cmd_log_path = []() -> std::string {
#if defined(_MSC_VER)
        char v[512] = {};
        std::size_t len = 0;
        if (getenv_s(&len, v, sizeof(v), "GOC_CMD_LOG") != 0 || len == 0)
            return {};
        return v;
#else
        const char* v = std::getenv("GOC_CMD_LOG");
        return v ? v : "";
#endif
    }();
    CommandLog cmd_log;
    if (!cmd_log_path.empty()) cmd.set_log(&cmd_log);
    // GOC_LAYOUT=<path> overrides the geometry tables from a
    // layout file (game/ui/layout_file.h) before any screen lays out; unset
    // = the built-in retail layout.
    {
#if defined(_MSC_VER)
        char lp[512] = {};
        std::size_t lpn = 0;
        const bool have = getenv_s(&lpn, lp, sizeof(lp), "GOC_LAYOUT") == 0 &&
                          lpn > 1;
#else
        const char* lp = std::getenv("GOC_LAYOUT");
        const bool have = lp != nullptr && lp[0] != '\0';
#endif
        if (have) {
            const ui::LayoutLoadResult lr = ui::load_layout_file(lp);
            std::printf("[layout] %s: %d table(s) applied, %zu refused\n", lp,
                        lr.applied, lr.errors.size());
            for (const std::string& e : lr.errors)
                std::printf("[layout]   %s\n", e.c_str());
        }
    }
    // The cut-away master (map+0x2534) lives on the session's view
    // (IsoView::cutaway): ON at every session start (Session::rebuild_view,
    // retail 0x650EE0), toggled by B below.

    // ---- persistent settings store ------------
    // Keys are the ORIGINAL registry value names; the file sits beside the
    // saves/ dir in the working directory. First run without an ini imports
    // the original HKLM registry group so an install's options carry over.
    Settings settings("settings.ini");
    if (!settings.loaded_from_disk()) {
        const int imported = settings.import_registry();
        if (imported > 0)
            std::printf("[settings] imported %d original registry values\n",
                        imported);
    }
    // SP_SOUND master gate applies from boot (I2 consumer).
    audio.set_sfx_enabled(settings.get_int("SP_SOUND", 1) != 0);
    // Mixer volumes + mutes (0x4BB6C0 at App_Init: the
    // MIXER_* keys applied to the mixer, seeded 200 / 100 / 0 / 0 when
    // missing) apply from boot; the Game Options Volume panel (book tab
    // 707) drives them live and the shutdown writes them back (0x4BB7A0).
    // 0x4BB6C0 - seed, then the carried-value chain and the low byte (game/mixer_keys.h).
    const MixerKeys mixer_boot = read_mixer_keys(settings);
    audio.set_sfx_volume(static_cast<float>(mixer_boot.sfx_vol) / 255.0f);
    audio.set_music_volume(static_cast<float>(mixer_boot.cd_vol) / 255.0f);
    audio.set_sfx_muted(mixer_boot.sfx_mute);
    audio.set_music_muted(mixer_boot.cd_mute);

    // ---- the session lifecycle (game/session) ----------------------
    // Every world build — the scenario/save/tutorial loader, the procedural
    // New Game, the in-session GOCS reload, the boot session, the menu
    // start's pick dispatch — runs through ONE Session, the owner-side
    // handle of the World for those paths. run() keeps the historical
    // names as references / thin forwards.
    // The shell's shared services as ONE explicit context the
    // extracted modules take (game/app_context.h) — the Session today, the
    // screens extract them.
    const AppContext app_ctx{cfg, vfs, app_assets, settings,
                             sim_world, world, cmd};
    Session session(app_ctx);
    auto& view_ptr = session.view;
    auto& scene_name = session.scene_name;
    auto& minx = session.minx;
    auto& miny = session.miny;
    auto& maxx = session.maxx;
    auto& maxy = session.maxy;
    auto echo_sim_config = [&](const char* origin) {
        session.echo_sim_config(origin);
    };
    auto reload_session_from_save = [&](const std::string& spath,
                                        core::SaveView& sv,
                                        bool* rebuilt) -> bool {
        return session.reload_from_save(spath, sv, rebuilt);
    };

    // The front end's scenario / save / tutorial browsing model
    // (game/menu_catalog — the boot scan of the install's Scenarios / Saved
    // Games / Tutorials + the local saves\, the row labels, the retail-slot
    // peeks, the per-entry GOCS rescan). `manifest` keeps its name for the
    // book's objectives page (the briefing tail).
    MenuCatalog catalog(vfs, cfg.scene);
    auto& manifest = catalog.manifest;
    session.set_manifest(&manifest);   // The scenario description source
    // The boot scene is described by the manifest too, so the boot runs after it.
    if (!session.boot())
        return fatal_boot(
            (cfg.new_game ? std::string("The starting city could not be "
                                        "generated.")
                          : "The starting scenario \"" + cfg.scene +
                                "\" could not be loaded (Scenarios "
                                "folder of the install).") +
            "\n\nGame folder: " + game_dir);

    // ---- options-page Screen Resolution state (the retail F7 row, re-armed)
    // game/display_modes owns the selectable mode list, the window-
    // mode mirror and the resize-persistence watcher (the cycler's retail
    // notes live there); run() keeps the historical names as references.
    DisplayModes display;
    auto& win_mode_fs = display.fullscreen;

    // A session is "live" once a scene has been started (Playing entered).
    // Quit Game keeps it warm: Continue then RESUMES it instead of
    // reloading the newest save (the original only loads from disk when no
    // game is running - cold boot).

    // The book's window-space transform (the presentation ladder) and
    // its hit tests live in ui/page_space.h (PageSpace / page_space /
    // PageProbe).

    // Hall of Fame data (game/hof: 11 x 104B records, layout).
    // Reads prefer a LOCAL override next to settings.ini — Program Files
    // installs are read-only without elevation, so Clear / the end-of-game
    // writer fall back there; the install file is still tried first for
    // writes (the original's home). Missing everywhere -> regenerate from
    // Data\DefaultHST.xtx (HallOfFame_resetFromDefaults 0x646FA0).
    const std::filesystem::path hof_local = "Hall Of Fame.local.dat";
    auto hof_defaults = [&]() -> std::vector<game::HofRecord> {
        // 0x646FA0 @0x64700A opens "Data\\DefaultHST.txt" through
        // 0x701470 (plain .txt first, the decoded .xtx as the fallback).
        const data::DataFile f = data::read_data_file(
            vfs.root(), data::retail_name(0x7B7B84, "Data\\DefaultHST.txt"));
        if (f.ok()) {
            if (auto rows = game::hof_defaults_from_hst(f.text)) return *rows;
        } else {
            std::fprintf(stderr, "[app] %s\n", f.why().c_str());
        }
        // / 0x646FA0: retail always holds 11 records - the zero-filled 11 x 104
        // image when DefaultHST gives none (the pages then draw empty slots with zeros).
        return game::hof_parse(
            std::vector<std::uint8_t>(game::kHofRecords * game::kHofRecordSize, 0));
    };
    auto hof_write = [&](const std::vector<game::HofRecord>& rows) -> bool {
        const std::vector<std::uint8_t> img = game::hof_serialize(rows);
        const auto try_write = [&](const std::filesystem::path& p) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write(reinterpret_cast<const char*>(img.data()),
                    static_cast<std::streamsize>(img.size()));
            return static_cast<bool>(f);
        };
        if (auto p = vfs.resolve("Data/Hall Of Fame.dat"))
            if (try_write(*p)) {
                std::error_code ec;
                std::filesystem::remove(hof_local, ec);   // install file wins
                return true;
            }
        return try_write(hof_local);
    };
    auto hof_load = [&]() -> std::vector<game::HofRecord> {
        std::error_code ec;
        if (std::filesystem::exists(hof_local, ec)) {
            std::ifstream f(hof_local, std::ios::binary);
            std::vector<std::uint8_t> raw(
                (std::istreambuf_iterator<char>(f)),
                std::istreambuf_iterator<char>());
            if (raw.size() >= game::kHofRecordSize) return game::hof_whole(game::hof_parse(raw));
        }
        // / 513: 0x634B20 @0x634CDA opens the literal aDataHallOfFame
        // (0x7B7B54, shared with 0x63C090) through 0x403067: a miss re-spells it
        // "...txt" for the rest of the run and reads that plain; the rebuild
        // (0x646FA0) writes the file, then the second literal (0x7B7B6C) is read.
        const auto open_hof = [&](std::uint32_t addr) -> std::optional<std::vector<game::HofRecord>> {
            const data::DataFile f = data::read_data_bytes(
                vfs.root(), data::retail_name(addr, "Data\\Hall Of Fame.dat"));
            if (!f.ok()) return std::nullopt;
            const std::vector<std::uint8_t> raw(f.text.begin(), f.text.end());
            if (raw.size() < game::kHofRecordSize) return std::nullopt;   // HOF-02: an empty file is none
            return game::hof_whole(game::hof_parse(raw));
        };
        if (auto h = open_hof(0x7B7B54)) return *h;
        auto d = hof_defaults();
        if (!d.empty()) hof_write(d);   // regen like 0x634B20 step 4
        if (auto h = open_hof(0x7B7B6C)) return *h;
        return d;
    };
    std::vector<game::HofRecord> hof = hof_load();
    EggWatch egg_watch;              // What the player finds of the Easter Eggs
    float egg_wait = 0.0f;
    EggWatch::look_at_hall(settings, hof);
    // Newest personal entry (dword_80CB94): red row until the process ends.
    int hof_highlight = -1;

    // ---- the front-end menu (game/ui/menu_screen) ------------------
    // The original page flow: the page state,
    // the per-frame layout / paint / input, the face editor's identity
    // helpers and the briefing deck, seeded from the settings store (§A.8
    // defaults on read-miss). Its page swaps run through the one
    // PageTransitions service (game/page_transitions); the app-level actions
    // (resume, Continue, start, quit, the credits reel, the HoF rewrite, the
    // leader's voice set) are MenuHooks installed once the session machinery
    // exists below. run() keeps `menu_state` as its page state's name.
    PageTransitions transitions;
    ui::MenuScreen menu(app_ctx, catalog, transitions, display, audio, ui_cues,
                        hof, hof_highlight);
    auto& menu_state = menu.state;
    // B143: what an older mod left in the Data folder: the tables it changes, and those nobody can read.
    for (const std::string& table : data::check_tables(vfs.root()))
        std::printf("[app] %s is a mod's table: its numbers are used\n", table.c_str());
    for (const data::LeftTable& t : data::left_tables())
        std::fprintf(stderr, "[app] %s %s: %s is read instead. An older mod may have left it there; delete it or give it "
                     "another name and this line goes away\n", t.file.c_str(),
                     t.broken ? "cannot be read" : "is not a whole table", t.used.c_str());
    if (std::string banner = left_tables_banner(data::left_tables(), run_log_active()); !banner.empty()) {
        menu_state.status = std::move(banner);
        menu_state.status_t = 12.0;
    }
    // multiplayer. Nothing of it runs before the player opens the Multiplayer page.
    mp::MpFront mp_front({cfg.mp_this_pc,
                          static_cast<std::uint16_t>(cfg.mp_port ? cfg.mp_port : net::kDefaultPort),
                          net::kLanPort, [] { return net::make_gns_transport({}, mp::kStunServers); },
                          [&] { return mp::local_compat(vfs); },
                          [&cfg]() -> std::unique_ptr<net::Web> {
                              net::WebServer s;
                              if (!net::parse_web_server(cfg.mp_lobby.empty() ? mp::kLobbyUrl : cfg.mp_lobby, s)) {
                                  std::fprintf(stderr, "[online] not a usable server: %s\n", cfg.mp_lobby.c_str());
                                  return nullptr;
                              }
                              return net::make_web(s, update_check::user_agent(update_check::built_in_version()));
                          },
                          cfg.mp_lobby.empty() ? mp::kLobbyKey : "test",
                          std::filesystem::path("saves") / instance_folder("multiplayer", cfg.instance)});
    menu.attach_multiplayer(mp_front);
    bool mp_in_play = false;         // the running session is a match
    ui::ChatBox mp_chat;             // ..17: what a match shows over the book and the street
    ui::LeaveBox mp_leave_box;
    ui::MatchStrip mp_strip;
    ui::PlanningWarnings mp_warnings;
    ui::SeatNames mp_names;
    // UC1 (OpenGangsters, user-requested): the opt-in update check - the
    // daily check's question and the title page's new-version note
    // (game/ui/update_notice.h). Off under every QA / dump switch.
    ui::UpdateNotice update_notice(settings, app_assets, cfg);

    // ---- management clipboard (panel 13) -------------
    // The book's page state lives in game/ui/book/book_state.h (the
    // page modules under game/ui/book/ read and write it); run() keeps the
    // historical `clip` name.
    ui::book::BookState clip;
    // Lane MAN1: F9 = the player's own Manual.pdf (game/manual.h). Opens
    // only in interactive play (or a GOC_MANUAL_STAGE=1 live check); a
    // failure shows the menu's status plate (menu_state.status) on the menu
    // and the same plate over the street / book (manual_plate below).
    ManualOpener manual_opener(manual_open_allowed(cfg) || manual_open_staged());
    std::string manual_plate;
    double manual_plate_t = 0.0;
    // (0x703260 at book ctor time): the Volume panel's state reads
    // the mixer — the boot-applied MIXER_* values.
    clip.opt.sfx_vol = mixer_boot.sfx_vol;
    clip.opt.cd_vol = mixer_boot.cd_vol;
    clip.opt.sfx_mute = mixer_boot.sfx_mute;
    clip.opt.cd_mute = mixer_boot.cd_mute;
    // ---- gang-book drag-and-drop person management -------------
    // The shared payload slot + latch (game/ui/drag_payload.h, the
    // 0x62F800-family engine) and the book confirm dialog (the retail
    // 2-button factory dialog 0x406F32, confirm callback slot book[1327]).
    // While a confirm is up the WHOLE book denies except the two buttons —
    // the retail "+272 net verb pending" window, which the SP
    // recode previously kept structurally empty; the drag verbs' confirms
    // are its first live occupant.
    ui::DragLatch drag_latch;
    ui::DragPayload drag;
    // In-game HELP (the retail "?"-mode, widget 438 +
    // dword_7C0BD8 + the case-11 popup): armed by the gold ? baked on
    // the book's top-right curl; the NEXT book click opens the authored
    // Help.dat topic for the clicked widget instead of acting (the
    // retail click-conversion); any click dismisses the popup. The
    // record help ids are 1-BASED over the .dat tables (the wave's
    // pinned convention: array row = id - 1).
    bool help_mode = false;
    std::string help_popup;
    using BookConfirm = ui::book::BookConfirm;   // game/ui/book/book_state.h
    BookConfirm book_confirm;
    // Confirm dialog furniture + the ghost art switch — game/ui/
    // book/spread_chrome.
    using ui::book::kCfPlX, ui::book::kCfPlY, ui::book::kCfPlW,
        ui::book::kCfPlH, ui::book::kCfYesX, ui::book::kCfYesY,
        ui::book::kCfBtnW, ui::book::kCfBtnH, ui::book::kCfNoX,
        ui::book::kCfNoY;
    // Ink colours = game.pal indices (spec §2.2 notes).
    [[maybe_unused]] const Rgba kInk = (*pal)[21], kInkBlue = (*pal)[87], kInkRed = (*pal)[176];

    // The roster rows — game/ui/book/book_state (rebuild_roster).
    auto clip_rebuild_roster = [&]() { ui::book::rebuild_roster(clip, world); };
    // The ONE post-command hook — the hand-written
    // `clip_rebuild_roster(); clip.map_dirty = true;` pair that followed the
    // UI's world writes, now run after every command that applied
    // (refusals change nothing; the clock commands move no roster/map
    // content and never carried the pair; game/sim_commands.h).
    cmd.set_post_hook([&](CmdId id, const CmdResult& r) {
        if (!r.ok || is_clock_command(id) || is_qa_command(id)) return;
        clip_rebuild_roster();
        clip.map_dirty = true;
        // GU27: the hire commands set +14084 (0x680980 L162, 0x680E40 L184, 0x681460
        // L164 / L169, 0x681980 L180 / L184) and run 0x602230, whose rebuild ends in the
        // card fill 0x405759: the cards follow the tab byte again.
        if (id == CmdId::HireAsMember || id == CmdId::HireAsLieutenant ||
            id == CmdId::HireToPool || id == CmdId::HireAllToPool) {
            clip.pers_card_tab = -1;
            clip.pers_dirty = true;   // carry r16: +14084 := 1, the next 0x602230 rebuilds the snapshot lists
        }
    });

    // The setMode port (0x414BA0) — game/ui/book/book_state
    // (set_pages); run() keeps the historical name.
    auto clip_set_pages = [&](BookLeft l, BookRight r) {
        ui::book::set_pages(clip, book_confirm, l, r);
    };

    // The read-only query layer over the live world — the person
    // identity / place / order / business-popup lookups (game/
    // world_queries.h). Names.dat + the Economics table load once at boot.
    // (the queries answer from the playing game's tables; a custom game may bring its own.)
    const WorldQueries wq{world, names_dat ? &*names_dat : nullptr,
                          app_assets.econ ? &*app_assets.econ : nullptr};
    // The panel font as the text queries' measure (null when absent).
    [[maybe_unused]] const auto ui_font_ptr = [&]() -> const SprFont* {
        return ui_font ? &*ui_font : nullptr;
    };

    // ---- the book's page modules (game/ui/book/) ------------------
    // One module per page, each owning ONE enumeration of its live widgets
    // per pass (game/ui/book/book_page.h); the draw / cursor / click passes
    // below call each moved page at its own site.
    // Spine (roster-tab) hover — id = 1 + tab index, 0 = none.
    // Same 400 ms arm/decay model as the popup captions (ui::BizHover); the
    // plate names the tab's member (retail help.dat 131 is the static
    // "LIEUTENANT TAB." caption — the identity tooltip is a recode
    // legibility aid).
    ui::BizHover spine_hover;
    ui::book::BookScreen book_screen{
        ui::book::BookContext{app_ctx, wq, ui_cues, clip, book_confirm,
                              ui::book::book_inks(app_assets),
                              [&](int reason) {   // B134: in the voice of whoever leads the gang now
                                  const auto g = world.local_gang();
                                  const std::uint32_t boss =
                                      g < 0 ? 0 : world.designated_boss_index1(static_cast<std::size_t>(g));
                                  const auto& all = world.entities().all();
                                  snd.play_refusal(reason, boss > 0 && boss <= all.size() &&
                                                               person_female(all[boss - 1]));
                              },
                              [&](int reason, bool female) { snd.play_refusal(reason, female); }},
        ui::book::BookShell{manifest, scene_name, session},
        ui::book::ChromeShell{help_mode, help_popup, spine_hover, drag},
        ui::book::GangShell{drag}};



    // The MoneyClip digit renderer (§6) — game/ui/book/book_paint.
    using ui::book::draw_digits;

    // ---- floating window chrome (wnd_draw_chrome 0x736FA0, spec §1/§2) -----
    // Themed frame from Sprites.spr: cap fr 17 (one close box) + fr 1 corner +
    // fr 2 top tiles; fr 3/4 side columns; fr 5/6 bottom corners + fr 7 tiles.
    // Geometry: borders L/R 4px, title 21px, bottom 4px; outer = (w+8, h+25).
    //
    // The popup/reader/toast chrome SCALE is a client-size TIER,
    // like retail's two interface banks (Interface\640 vs \800 select by
    // resolution): 1x below the certified 1280x720 baseline (at the
    // 640x480 floor the 2x popup covered ~2/3 of the client and the toast
    // clipped), 2x from 1280x720 up — that presentation is unchanged.
    // Updated each frame from the output size (draw + hit paths share it);
    // every headless dump picks it from its own output size too (the menu /
    // clipboard dumps used to keep the initial tier 2). The tier
    // rule is game::wnd_tier (game/frame_context.h).
    int kWndScale = 2;
    // The chrome draw + title-bar hit test (wnd_draw_chrome 0x736FA0 /
    // wnd_hit_test 0x735820) live in game/ui/chrome.h, shared by every
    // extracted floating window.

    // The composed-portrait cache (entities: id+1; a loaded news lead's
    // subject_name: the name hash) — game/ui/book/book_faces (the cache rides the book
    // state). Consumers: the clipboard pages, the drag ghost, and the
    // popup's occupier plate.
    // An entity seed (id+1) composes the PERSON's portrait
    // (0x53D690 inputs: +0x24 parts, the kind's outfit class, srand(id));
    // other seeds are name hashes (book_faces.h name_seed).
    // The city+0x16E0 seed bias (section-2 header +20). Read from the live world at use
    // (ui::book::face_seed_bias) - the
    // old boot-time capture seeded every later session's faces with the
    // boot scene's word.
    auto cached_portrait = [&](std::uint32_t seed) -> const assets::Sprite* {
        for (const core::Entity& e : world.entities().all())
            if (e.id != 0 && e.id + 1 == seed)
                return ui::book::person_portrait(
                    clip, app_assets, e, ui::book::face_seed_bias(world), &world);
        return ui::book::cached_portrait(clip, app_assets, seed);
    };
    // The business popup's occupier plate is always the InterfaceƠ bank at 64 px
    // (0x6B4BC0: dword_7C0018), whatever rung the book last drew at.
    auto popup_face = [&](const core::Entity& e) -> const assets::Sprite* {
        return ui::book::popup_portrait(clip, app_assets, e, ui::book::face_seed_bias(world), &world);
    };
    auto clip_portrait = [&](std::size_t ent_idx) -> const assets::Sprite* {
        const auto& all = world.entities().all();
        if (ent_idx >= all.size()) return nullptr;   // a stale index: no face
        return ui::book::person_portrait(clip, app_assets, all[ent_idx],
                                         ui::book::face_seed_bias(world), &world);
    };
    using ui::book::name_seed;

    // ---- business info popup (factory case 10; spec §8)
    // game/ui/biz_popup.{h,cpp} (a Screen for the window stack): the
    // layout, the draw, the hover captions, the cursor slots, the click
    // routing (strip / triplet / wage page / the confirm page) and
    // its commands, all through SimCommands. The target is the frame's
    // street selection; the occupier plate reads the book's face cache and
    // the order recipient the book's roster. run() keeps `biz` for the
    // state the world click, the Esc ladder and the dump pins still write.
    ui::BizPopupWindow biz_popup{
        app_ctx, wq, ui_cues,
        [&](const core::Entity& e) { return popup_face(e); },
        clip.roster};
    auto& biz = biz_popup.state;
    ui::BizCaptionWindow biz_captions{biz_popup};
    // The popup was opened from the open book's map, so it sits over
    // the book (made after it, on top of the z-list). One opened on the street
    // before the book came up stays under it until the book goes. Cleared
    // whenever the book is down (each open puts the book on top again).
    bool biz_over_book = false;

    // ---- person WATCH WINDOWS (retail type 6, 0x4A89E0,
    // opened by 0x752820) + the type-8 tagged
    // list (106) — game/ui/watch_windows.{h,cpp} (a
    // Screen for the window stack: the registry, the z-order, drag / edge
    // resize, the follow view). run() keeps the historical names for the
    // registry the book's watch button and the session reset still touch.
    ui::WatchWindows watch_windows{world, app_assets, wq, view_ptr};
    auto& watch_wins = watch_windows.wins;
    // The double-click time is the OS setting, read once (retail WM_CREATE ->
    // 0x764A70). QA scripts / fixed-dt runs keep 500 ms (a harness setting, so
    // scripted double-clicks are machine-independent).
    if (cfg.qa_script.empty() && cfg.fixed_dt <= 0.0)
        watch_windows.set_double_click_ms(platform::system_double_click_ms());

    // ---- clock window (0x74DD30 family) ----------
    // game/ui/clock_window.{h,cpp} (a Screen for the window stack):
    // face + 25-angle hand + day disc + gauge + speed buttons. run()
    // keeps the historical `clock` name for the state the frame driver's
    // drag follow and press-latch release still write.
    ui::ClockWindow clock_window{world, app_assets, cmd, ui_cues};
    auto& clock = clock_window.state;

    // ---- the drag-and-drop verb set — game/ui/
    // book/drag_verbs (BookScreen::verbs; every verb commits through
    // SimCommands).


    // ---- message inbox (Inbox 0x47FF60, enqueue 0x481C20,
    // reader panel 21 0x69A8E0) — game/ui/msg_reader.{h,cpp} owns
    // the model (Msg / Inbox, the insert, the reader's nav) and its street
    // surfaces. Declared BEFORE the book draw lambdas — the REPORTS
    // BOOK pages read the retained message log (the retail 0x4ADxxx report
    // pages read the same per-gang inbox lists).
    ui::MsgReader msg_reader{app_ctx, ui_cues};
    auto& inbox = msg_reader.inbox;
    // The gang page's shell services (the card's demote verbs, the
    // face cache, the REPORTS pages' message log).
    book_screen.gang.set_hooks(ui::book::GangHooks{
        [&](std::size_t e) { book_screen.verbs.drag_demote_lieutenant(e); },
        [&](std::size_t e) { book_screen.verbs.drag_demote_member(e); },
        [&](std::size_t e) { return clip_portrait(e); }, &msg_reader.inbox,
        [&](std::size_t e) { book_screen.verbs.drag_promote_member(e); }});
    book_screen.chrome.set_report_enabled([&](int t) {
        return ui::book::gang_report_enabled(book_screen.context(), book_screen.gang.inbox(), t);
    });
    book_screen.lawyer.set_portrait([&](std::size_t e) { return clip_portrait(e); });
    book_screen.court.set_portrait([&](std::size_t e) { return clip_portrait(e); });
    book_screen.diplomacy.set_portrait([&](std::size_t e) { return clip_portrait(e); });
    // The hoods / personnel buttons 157 / 159 reuse the drag verbs'
    // gates and confirms (0x5EDA60 / 0x67ED30 / 0x5EDC40 / 0x5EDE80).
    book_screen.hire.set_hooks(ui::book::HireHooks{
        [&](std::size_t e) { book_screen.verbs.drag_promote_member(e); },
        [&](std::size_t e) { book_screen.verbs.drag_assign_to_team(e); },
        [&](int r) { book_screen.verbs.drag_hire_as_lieutenant(r); },
        [&](int r) { book_screen.verbs.drag_hire_as_member(r); }});
    // The accountant page's face cache.
    book_screen.accountant.set_hooks(ui::book::AccountantHooks{
        [&](std::size_t e) { return clip_portrait(e); }});
    using ui::Msg;
    using ui::Inbox;

    // ---- the newspaper page (mode 11) — game/ui/newspaper.{h,cpp}
    // (the masthead pick, the front page's lead + the photo layout,
    // the six section pages, the page art, the hatless photo cache) over the
    // sim-side rollover digest (core/sim/news_digest.h, World::news_digest()).
    // `news_qa_stage` = the --dump-clipboard newsphotos smoke's staged
    // digest (QA-only; empty in play).
    ui::Newspaper newspaper{app_ctx, wq};
    std::optional<core::NewsDigest> news_qa_stage;
    // An Easter Egg has a paper of its own, before the week's or, at a game's end, the menu.
    const auto draw_extra = [&](present::Framebuffer& out, Secret what) {
        const ui::Newspaper::Lead lead = newspaper.secret_lead(what);
        newspaper.draw(out, 0, world.news_digest(), 0, &lead);
    };
    menu.hooks.draw_extra = draw_extra;
    const auto extra_read = [&]() {
        if (const auto what = secret_in_the_news(settings)) secret_was_in_the_news(settings, *what);
    };
    // The book screen paints the paper through the module above.
    book_screen.set_hooks(ui::book::BookHooks{
        [&](present::Framebuffer& out) {
            if (const auto what = secret_in_the_news(settings); clip.news_auto && what) return draw_extra(out, *what);
            newspaper.draw(out, clip.news_tab,
                           news_qa_stage ? *news_qa_stage : world.news_digest(),
                           clip.news_tab >= 1 && clip.news_tab <= 6
                               ? clip.news_sub[static_cast<std::size_t>(
                                     clip.news_tab - 1)]
                               : 0);
        },
        // The card photo's plain click opens the watch window.
        [&](const FrameContext& fc, std::size_t sel_e) {
            watch_windows.open(static_cast<std::uint32_t>(sel_e) + 1,
                               fc.fb.w / kWndScale,
                               fc.fb.h / kWndScale, kWndScale);
            ui_cues.play(ui::UiCue::Click);
            std::printf("[watch] window opened for entity %zu"
                        " (%zu open)\n",
                        sel_e, watch_wins.size());
        }});

    // The Save & Load spread (mode 13: the slot paths + labels, the vault
    // draw, its widgets) — game/ui/book/saveload_page.

    // Headless portrait sheet (--dump-portraits): all heads, variation 0
    // (game/app_dumps).
    if (!cfg.dump_portraits_png.empty() && heads_cat) {
        write_portrait_sheet(*heads_cat, cfg.dump_portraits_png);
        return 0;
    }

    // Headless menu snapshot (--dump-menu [--menu-page P]).
    if (!cfg.dump_menu_png.empty()) {
        // The --menu-page token grammar (game/app_dumps).
        menu.apply_dump_page(parse_menu_dump_page(cfg.menu_page));
        present::Framebuffer mfb;
        mfb.w = cfg.width;
        mfb.h = cfg.height;
        mfb.px.assign(static_cast<std::size_t>(mfb.w) * mfb.h, kMenuBg);
        kWndScale = wnd_tier(mfb.w, mfb.h);   // The live tier
        // The screen over the dump's own target; no pointer (hover off).
        present::Camera mcam;
        Selection msel;
        FrameContext mfc{mfb, mcam, kWndScale, msel};
        menu.layout(mfc);
        menu.hit(mfc, -1.0f, -1.0f);
        menu.draw(mfc);
        const std::vector<std::uint8_t> mrgba = ui::fb_to_rgba(mfb, false);
        if (!util::write_png_rgba(cfg.dump_menu_png, mfb.w, mfb.h, mrgba)) return 1;
        std::printf("[app] dumped menu to %s (%dx%d)\n", cfg.dump_menu_png.c_str(),
                    mfb.w, mfb.h);
        return 0;
    }

    // QA-ONLY: the dump modes' sim pokes (debug_run_ticks, the
    // quick-week rolls, the planning + popup pins) write the world through
    // this alias, never through the UI's const view — no live-session path
    // runs them (each dump returns). The --qa-script simorder / simworks
    // ops left it (game/qa_script -> SimCommands' QA verbs).
    core::World& qa_world = sim_world;

    // Headless clipboard snapshot (--dump-clipboard [--menu-page news]).
    if (!cfg.dump_clipboard_png.empty()) {
        if (cfg.sim_ticks > 0) qa_world.debug_run_ticks(cfg.sim_ticks);
        clip.second_gangs = cfg.second_gangs;
        if (cfg.menu_page == "graphs") {
            // Graphs need weekly history: roll 8 quick weeks.
            qa_world.set_ticks_per_week(100);
            qa_world.scheduler().set_speed_level(0);
            while (world.week() < 8) qa_world.advance(0.001);
        }
        if (cfg.menu_page.rfind("ledger", 0) == 0) {
            // The accountant page shows the finance snapshot: roll six quick
            // weeks so the last rollover has figures. The
            // sixth rollover halts into the planning window (World::enter_planning,
            // as a played session halts at every rollover), so the Finances fill
            // 0x51FA90 reads the closed week's live block. Planning-off, the
            // rollover tail runs the week planners (WK1, 0x7669D0 -> 0x6D6860) and
            // 0x6D6860 zeroes that block (@0x6D6AA2) before the dump: every income
            // and outgoing row read $0 (pin: wk1_planning_purchase_shows_that_week_
            // and_is_not_levied).
            qa_world.set_ticks_per_week(100);
            qa_world.scheduler().set_speed_level(0);
            while (world.week() < 5) qa_world.advance(0.001);
            qa_world.set_planning_enabled(true);
            while (world.week() < 6) qa_world.advance(0.001);
        }
        clip_rebuild_roster();
        clip.map_dirty = true;
        if (cfg.menu_page.rfind("news", 0) == 0) {   // news / news1..news6
            clip.news = true;
            if (cfg.menu_page.size() > 4 && cfg.menu_page != "newsphotos")
                clip.news_tab =
                    std::clamp(cfg.menu_page[4] - '0', 0, 6);
        }
        if (cfg.menu_page == "newsphotos") {
            // Photo-layout smoke (the jobcard staging precedent).
            // The grid's one writer is VICTIMS OF HATE! 0x59D310
            // (the old staged casualty ids drew a grid retail never draws
            // behind another lead), so the stage builds that lead over eight
            // gang members, whose own faces fill the grid - without waiting
            // out a week of eight deaths. A QA-only copy of the digest
            // keeps the ladder's other channels as the boot scene has them.
            clip.news_tab = 0;
            news_qa_stage = world.news_digest();
            core::World::NewsLead hate;
            hate.headline = "VICTIMS OF HATE!";
            hate.subline = "THE LATEST DEATH TOLL IN THE GANG WARS";
            hate.week = world.week();
            const auto& all = world.entities().all();
            for (std::size_t i = 0; i < all.size() && hate.photos.size() < 8;
                 ++i) {
                const auto& e = all[i];
                if (e.kind == core::EntityKind::Person && e.gang >= 0 &&
                    e.raw_tag >= 26)
                    hate.photos.push_back(static_cast<std::uint32_t>(i) + 1);
            }
            qa_world.debug_set_news_late_lead(hate);
        }
        if (cfg.menu_page.rfind("ledger", 0) == 0) {
            // The ledger is the accountant page's Finances report
            // (left 7 + right 7, report 719 lit).
            clip.left_mode = BookLeft::Accountant;
            clip.right_mode = BookRight::Ledger;
            clip.acct_report = 0;
            clip.acct_fin = true;
        }
        // views: the accountant page (7,2) — "accountant" (Reports
        // column), "acctorders" (Orders column), "accttax" (Tax Evasion
        // panel), "acctaudit" (Audit panel over the first lieutenant, written into the
        // accountant's acct+0xF4 as the Audit exec 0x4C0780 ph2 would; a QA view).
        if (cfg.menu_page.rfind("acc", 0) == 0) {
            clip.left_mode = BookLeft::Accountant;
            clip.right_mode = BookRight::Map;
            if (cfg.menu_page == "acctorders")
                clip.acct_strip = ui::book::BookState::kAcctStripOrders;
            if (cfg.menu_page == "accttax") {
                clip.acct_report = 3;
                clip.acct_tax = true;
            }
            if (cfg.menu_page == "acctaudit") {
                auto& all = qa_world.entities_mutable().all_mutable();
                const int hgi = human_gang_idx(world);
                const std::uint32_t a1 =
                    hgi >= 0 ? world.gangs()[static_cast<std::size_t>(hgi)].accountant_index1 : 0;
                for (std::size_t i = 0; i < all.size() && a1 != 0 && a1 <= all.size(); ++i)
                    if (all[i].alive && all[i].raw_tag == 28 && all[i].type_index == 31 &&
                        static_cast<int>(all[i].gang) == hgi) {
                        all[a1 - 1].audit_target1 = static_cast<std::uint32_t>(i) + 1;
                        break;
                    }
                clip.acct_report = 4;
                clip.acct_audit = true;
            }
        }
        if (cfg.menu_page == "citymap") {   // the (2,2) full-spread map
            clip.left_mode = BookLeft::Map;
            clip.right_mode = BookRight::Map;
        }
        if (cfg.menu_page == "objectives")
            clip.left_mode = BookLeft::Objectives;
        // "lawyer" = setMode(8,2) when a lawyer is retained (the
        // 0x414BA0 guard keeps 8 otherwise); "lawyer_wanted" / "_crimes" /
        // "_legal" open the Most Wanted / Crimes / Legal Proceedings reports.
        if (cfg.menu_page.rfind("lawyer", 0) == 0) {
            clip.left_mode = BookLeft::Lawyer;
            clip.right_mode = ui::book::lawyer_retained(world)
                                  ? BookRight::Map
                                  : BookRight::Court;
            if (cfg.menu_page == "lawyer_orders") {   // smoke
                clip.law_orders = true;
                clip.law_order = 0;
                clip.law_pick = 1;
            }
            if (cfg.menu_page == "lawyer_wanted") {
                clip.law_report = ui::book::kLawRepMostWanted;
                clip.right_mode = BookRight::Court;
            }
            if (cfg.menu_page == "lawyer_crimes")
                clip.law_report = ui::book::kLawRepCrimes;
            if (cfg.menu_page == "lawyer_legal")
                clip.law_report = ui::book::kLawRepLegal;
        }
        if (cfg.menu_page == "saveload") clip.saveload = true;
        // The Game Options view's sub-panels:
        // "optsave" / "optquit" / "optvolume" / "optcd" / "optobjectives".
        if (cfg.menu_page.rfind("opt", 0) == 0) {
            clip.saveload = true;
            clip.left_mode = BookLeft::SaveLoad;
            clip.right_mode = BookRight::SaveLoad;
            ui::book::OptionsState& o = clip.opt;
            if (cfg.menu_page == "optsave") {
                o.panel = ui::book::OptPanel::SlotList;
                o.slot_mode = 4;
                clip.slot_sel = 2;
            } else if (cfg.menu_page == "optquit") {
                o.panel = ui::book::OptPanel::Quit;
            } else if (cfg.menu_page == "optvolume") {
                o.panel = ui::book::OptPanel::Volume;
            } else if (cfg.menu_page == "optcd") {
                o.panel = ui::book::OptPanel::Cd;
                const MusicDirector jb;   // the registry-default jukebox
                cd_panel_open(jb, o.cd);
                cd_panel_frame(jb, o.cd);
            } else if (cfg.menu_page == "optobjectives") {
                o.objectives = true;
            }
        }
        // "hire" / "personnel" = the market (right 6), "hoods" =
        // the pool page (right 5).
        if (cfg.menu_page == "hire" || cfg.menu_page == "personnel")
            clip.right_mode = BookRight::Personnel;
        if (cfg.menu_page == "hoods") clip.right_mode = BookRight::Hoods;
        // "resources" = the Weapons bookmark's entry (741
        // -> 0x531030), "vehicles" = the Vehicles one (740 -> 0x5312D0), the
        // (10,10) spread; "_bm" / "_shop" open the two shop sections.
        if (cfg.menu_page.rfind("resources", 0) == 0 ||
            cfg.menu_page.rfind("vehicles", 0) == 0) {
            const bool veh = cfg.menu_page.rfind("vehicles", 0) == 0;
            clip.left_mode = BookLeft::Resources;
            clip.right_mode = BookRight::Resources;
            clip.res_section =
                veh ? ui::book::BookState::kResSectionVehicles
                    : ui::book::BookState::kResSectionWeapons;
            clip.res_view = veh ? ui::book::kResVehiclePool
                                : ui::book::kResWeaponPool;
            if (cfg.menu_page == "resources_bm")
                clip.res_view = ui::book::kResBlackMarket;
            if (cfg.menu_page == "vehicles_shop")
                clip.res_view = ui::book::kResVehiclePurchase;
        }
        if (cfg.menu_page == "graphs") {
            clip.left_mode = BookLeft::Graphs;   // The graphs SPREAD
            clip.right_mode = BookRight::Graphs;
        }
        if (cfg.menu_page.rfind("diplomacy", 0) == 0)   // The dump runs the tab fill (all three live)
            ui::book::snitch_fill_tabs(clip, world);
        if (cfg.menu_page.rfind("diplomacy", 0) == 0) clip.right_mode = BookRight::Diplomacy;
        if (cfg.menu_page.rfind("diplomacy", 0) == 0) clip.left_mode = BookLeft::Diplomacy;
        if (cfg.menu_page == "diplomacy_gang") {   // smoke
            clip.dip_gang = 1;
            clip.dip_card = 0;
        }
        if (cfg.menu_page == "diplomacy_snitch") {
            clip.dip_gang = -1;
            clip.dip_snitch = 0;
            clip.dip_toggle[1] = true;                 // Two targets toggled, the offer text
            clip.dip_toggle[4] = true;
            ui::book::snitch_text(clip, world, app_assets);
        }
        if (cfg.menu_page.rfind("orders", 0) == 0) {
            // "orders" / "orders3" (category tab 0..3) — the gang-page
            // book with the right-page verb strip (map page hosts it).
            clip.book_open = true;
            if (cfg.menu_page.size() > 6)
                clip.book_cat = std::clamp(cfg.menu_page[6] - '0', 0, 3);
        }
        if (cfg.menu_page.rfind("report", 0) == 0 && cfg.menu_page.size() == 7)
            clip.report_tab = cfg.menu_page[6] - '0';   // smoke: report0..5
        if (cfg.menu_page == "teamrows" || cfg.menu_page == "hoodsheet") {
            // smoke: a team under the first tab, its rows and hood sheet.
            auto& ents = qa_world.entities_mutable().all_mutable();
            for (std::size_t m = 1; m < clip.roster.size() && m < 3; ++m)
                ents[clip.roster[m]].crew_leader_index1 =
                    static_cast<std::uint32_t>(clip.roster[0]) + 1;
            if (cfg.menu_page == "hoodsheet" && clip.roster.size() > 1)
                clip.team_sel = clip.roster[1];
        }
        // Smoke tokens: not in the golden list.
        if (cfg.menu_page.rfind("clipb", 0) == 0) {
            const auto& cctx = book_screen.context();
            if (cfg.menu_page == "clipb_kidnap") {
                clip.book_open = true;
                clip.order_pending = static_cast<int>(core::OrderKind::Kidnap);
            }
            if (cfg.menu_page == "clipb_lawyer") {
                clip.left_mode = BookLeft::Lawyer;
                clip.law_orders = true;
                clip.law_order = 0;
            }
            ui::book::clipboard_open(cctx);
            if (cfg.menu_page == "clipb_bld") {
                clip.cb.mode = 1;
                clip.cb.cat = -1;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "clipb_gang") {
                clip.cb.cat = 3;
                clip.cb.sub = -1;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "clipb_citizens") {
                clip.cb.cat = 7;
                clip.cb.sub = -1;
                ui::book::clipboard_refresh(cctx);
                clip.cb.sel = 2;
            }
        }
        if (cfg.menu_page.rfind("report", 0) == 0 && cfg.menu_page.size() == 7) {
            clip.report_tab = cfg.menu_page[6] - '0';
        }
        // Smoke tokens, not in the golden list: a filled Prisoners card
        // (with the 743 card open, and closed), a walk-out on Deaths, a rival seen on
        // Other Gangs, a failed order with 228 lit, the Accountant's 720 Clipboard.
        if (cfg.menu_page.rfind("b24_", 0) == 0) {
            auto& ents = qa_world.entities_mutable().all_mutable();
            const auto h24 = static_cast<int>(human_gang_slot(world));
            std::size_t rival = SIZE_MAX;
            std::size_t mine = clip.roster.empty() ? SIZE_MAX : clip.roster[0];
            for (std::size_t i = 0; i < ents.size() && rival == SIZE_MAX; ++i)
                if (ents[i].kind == core::EntityKind::Person && ents[i].alive && ents[i].gang >= 0 &&
                    ents[i].gang != h24 && ents[i].raw_tag == 28 && ents[i].type_index == 31)
                    rival = i;
            if (cfg.menu_page.rfind("b24_prison", 0) == 0 && rival != SIZE_MAX && mine != SIZE_MAX) {
                core::Abduction ab;
                ab.captor_index1 = static_cast<std::uint32_t>(mine) + 1;
                ab.captive_index1 = static_cast<std::uint32_t>(rival) + 1;
                ab.held = true;
                ents[rival].age_base = 80;   // ten names, five sites
                qa_world.orders().draw_prisoner_told(ab, qa_world.entities_mutable());
                qa_world.orders().abductions_mutable().push_back(ab);
                ents[rival].arrested = true;
                ents[mine].intimidation = 255;
                ents[rival].loyalty = 0;
                clip.report_tab = 4;
                if (cfg.menu_page != "b24_prison") {
                    qa_world.debug_run_weekly_knowledge();
                    const std::size_t ai = qa_world.orders().abductions().size() - 1;
                    if (cfg.menu_page != "b24_prison_talked")
                        cmd.set_prisoner_action({static_cast<std::uint32_t>(ai),
                                                 core::kPrisonerInterrogate,
                                                 static_cast<std::uint32_t>(h24)});
                    if (cfg.menu_page == "b24_prison_place")
                        cmd.set_prisoner_read_cursor(
                            {static_cast<std::uint32_t>(ai),
                             static_cast<std::int32_t>(qa_world.orders().abductions()[ai].told_persons.size())});
                    if (cfg.menu_page == "b24_prison_killed")
                        cmd.set_prisoner_action({static_cast<std::uint32_t>(ai), core::kPrisonerKill,
                                                 static_cast<std::uint32_t>(h24)});
                }
            }
            if (cfg.menu_page == "b24_desert" && clip.roster.size() > 1) {
                core::Entity& e = ents[clip.roster[1]];
                e.deserted_gang = static_cast<std::int8_t>(h24);
                e.gang = -1;
                clip.report_tab = 2;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(h24)].colour_index;
            }
            if (cfg.menu_page == "b24_seen" && rival != SIZE_MAX && mine != SIZE_MAX) {
                qa_world.orders().book_seen_rival(static_cast<std::uint32_t>(mine) + 1,
                                                  static_cast<std::uint32_t>(rival) + 1,
                                                  ents[rival].fine_col, ents[rival].fine_row);
                ents[rival].identity_known_mask |= static_cast<std::uint8_t>(1u << h24);
                clip.report_tab = 3;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(ents[rival].gang)].colour_index;
            }
            // B25: a sighting with its order copy (0x4C9A60 case 20, 0x4ADFD0).
            if (cfg.menu_page == "b24_seen_order" && rival != SIZE_MAX && mine != SIZE_MAX) {
                core::SeenRival sr;
                sr.looker_index1 = static_cast<std::uint32_t>(mine) + 1;
                sr.seen_index1 = static_cast<std::uint32_t>(rival) + 1;
                sr.col = ents[rival].fine_col;
                sr.row = ents[rival].fine_row;
                sr.has_order = true;
                sr.kind = core::OrderKind::Recruit;
                sr.dest_col = ents[rival].fine_col;
                sr.dest_row = ents[rival].fine_row;
                qa_world.orders().book_seen_rival(sr);
                ents[rival].identity_known_mask |= static_cast<std::uint8_t>(1u << h24);
                clip.report_tab = 3;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(ents[rival].gang)].colour_index;
            }
            if (cfg.menu_page == "b24_retry" && mine != SIZE_MAX) {
                qa_world.orders().log_order_result(mine, ents[mine], core::OrderKind::KillPerson,
                                                   ents[mine].fine_col, ents[mine].fine_row,
                                                   core::kResultFailed, {},
                                                   rival != SIZE_MAX
                                                       ? static_cast<std::uint32_t>(rival) + 1
                                                       : 0);
                clip.report_tab = 1;
            }
            // B25: the Clipboard's Officials tab on the Mayor (and, with _fbi, the FBI
            // Head), armed with Bribe Officials and the row picked: the job card's rows.
            if (cfg.menu_page.rfind("b24_officials", 0) == 0) {
                clip.left_mode = BookLeft::Lawyer;
                clip.law_orders = true;
                clip.law_order = 0;
                const bool fbi = cfg.menu_page == "b24_officials_fbi";
                clip.law_pick = fbi ? ui::book::kClipOfficialFbiHead : ui::book::kClipOfficialMayor;
                clip.law_pick_ent = SIZE_MAX;
                qa_world.debug_set_official_bribed(fbi ? 1 : 0, static_cast<std::uint8_t>(1u << h24));
                auto cctx = book_screen.context();
                ui::book::clipboard_open(cctx);
                clip.cb.cat = 0;
                clip.cb.sub = fbi ? 2 : 0;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "b24_bribes") {
                for (auto& e : ents)
                    if (e.kind == core::EntityKind::Person && e.alive && e.raw_tag == 17) {
                        e.payroll_flags = static_cast<std::uint8_t>(1u << h24);
                        break;
                    }
                clip.left_mode = BookLeft::Accountant;
                clip.acct_report = 1;
                ui::book::clipboard_open_bribed(book_screen.context());
            }
        }
        // Smoke token (not in the golden list): the Clipboard's Officials tab with
        // Bribe Officials armed, on the D.A.s-on-case list (cat 0, sub 6 = list 6), after a
        // case against the human gang is staged in court with its prosecuting attorney (the
        // state the live pipeline reaches, tests/test_lane_jt1.cpp). "jt1_prosecutors0" shows
        // the same list with no case in court.
        if (cfg.menu_page.rfind("jt1_prosecutors", 0) == 0) {
            const auto hj = static_cast<int>(human_gang_slot(world));
            auto& ents = qa_world.entities_mutable().all_mutable();
            if (cfg.menu_page == "jt1_prosecutors") {
                std::size_t man = SIZE_MAX, da = SIZE_MAX, judge = SIZE_MAX;
                for (std::size_t i = 0; i < ents.size(); ++i) {
                    const auto& e = ents[i];
                    if (e.kind != core::EntityKind::Person || !e.alive) continue;
                    if (man == SIZE_MAX && e.gang == hj && e.raw_tag == 29) man = i;
                    if (da == SIZE_MAX && e.raw_tag == 22) da = i;
                    if (judge == SIZE_MAX && e.raw_tag == 21) judge = i;
                }
                if (man != SIZE_MAX && da != SIZE_MAX && judge != SIZE_MAX) {
                    auto& js = qa_world.justice();
                    core::CrimeEvent c;
                    c.serial = js.next_serial();
                    js.set_next_serial(c.serial + 1);
                    c.order_type = 0x1A;
                    c.state = core::CrimeState::InCourt;
                    c.owner = 0;
                    c.gang = hj;
                    c.col = ents[man].fine_col;
                    c.row = ents[man].fine_row;
                    c.suspects.push_back(static_cast<std::uint32_t>(man) + 1);
                    c.judge_index1 = static_cast<std::uint32_t>(judge) + 1;
                    c.attorney_index1 = static_cast<std::uint32_t>(da) + 1;
                    js.crimes_mutable().push_back(c);
                }
            }
            clip.left_mode = BookLeft::Lawyer;
            clip.law_orders = true;
            clip.law_order = 0;
            auto cctx = book_screen.context();
            ui::book::clipboard_open(cctx);
            clip.cb.cat = 0;
            clip.cb.sub = 6;
            ui::book::clipboard_refresh(cctx);
        }
        if (cfg.menu_page == "jobcard") {
            // smoke: the orders book with a staged violent card —
            // the job-card option chips, MEN spinner and risk readout.
            clip.book_open = true;
            clip.book_cat = 3;
            clip.order_pending =
                static_cast<int>(core::OrderKind::BombBusiness);
            clip.target_staged = true;
            clip.target_fc = 50;
            clip.target_fr = 50;
            clip.opt_priority = true;
            clip.opt_private = true;
            clip.opt_crew = 3;
        }
        if (cfg.menu_page.rfind("planning", 0) == 0) {
            // PRE-WEEK PLANNING dump ("planning" = orders book open,
            // "planning0" = book closed / squad-plate list; "planningN"
            // N=1..9 = book open with N orders per member - the
            // row-berth matrix needs 1 / 2 / full-page counts): force the
            // halt, book a demo plan for the first two roster members,
            // open the gang page so the plan rows + roster badges + the
            // begin-week gate render.
            int per_member = 2;
            if (cfg.menu_page.size() > 8 && cfg.menu_page != "planning0")
                per_member =
                    std::clamp(cfg.menu_page[8] - '0', 1, 9);
            qa_world.set_planning_enabled(true);
            qa_world.enter_planning();
            const int hgi = human_gang_idx(world);
            if (hgi >= 0) {
                const std::size_t hg = static_cast<std::size_t>(hgi);
                const auto& all = world.entities().all();
                for (std::size_t m = 0; m < clip.roster.size() && m < 2;
                     ++m) {
                    const core::Entity& e = all[clip.roster[m]];
                    for (int k = 0; k < per_member; ++k) {
                        core::Order o;
                        o.kind = k % 2 == 0
                                     ? core::OrderKind::CollectProtection
                                     : core::OrderKind::GoTo;
                        o.dest_col = e.fine_col;
                        o.dest_row = e.fine_row;
                        qa_world.plan_append(hg, clip.roster[m], o);
                    }
                }
            }
            clip.open = true;
            clip.left_mode = BookLeft::Gang;
            clip.book_open = cfg.menu_page != "planning0";
            clip.order_status = "Planned: Go to";
        }
        present::Framebuffer cfb;
        cfb.w = cfg.width;
        cfb.h = cfg.height;
        cfb.px.assign(static_cast<std::size_t>(cfb.w) * cfb.h, kBg);
        kWndScale = wnd_tier(cfb.w, cfb.h);   // The live tier
        // The book screen over the dump's own target; no pointer.
        present::Camera ccam;
        Selection csel;
        FrameContext cfc{cfb, ccam, kWndScale, csel};
        book_screen.set_pointer(-1.0f, -1.0f);
        book_screen.draw(cfc);
        const std::vector<std::uint8_t> crgba = ui::fb_to_rgba(cfb, false);
        if (!util::write_png_rgba(cfg.dump_clipboard_png, cfb.w, cfb.h, crgba))
            return 1;
        std::printf("[app] dumped clipboard to %s (%dx%d)\n",
                    cfg.dump_clipboard_png.c_str(), cfb.w, cfb.h);
        return 0;
    }

    // Debug: render ONE frame exactly like the interactive loop would (same
    // camera default, same culling) and write it to a PNG. No window needed.
    if (!cfg.dump_png.empty()) {
        if (cfg.sim_ticks > 0) {
            qa_world.debug_run_ticks(cfg.sim_ticks);
            std::printf("[app] ran %d sim ticks before dump\n", cfg.sim_ticks);
        }
        present::Framebuffer dfb;
        dfb.w = cfg.width;
        dfb.h = cfg.height;
        dfb.px.assign(static_cast<std::size_t>(dfb.w) * dfb.h, kBg);
        // Dumps pick the same chrome tier the live frame would.
        kWndScale = wnd_tier(dfb.w, dfb.h);
        present::Camera dcam;
        dcam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
        if (cfg.focus_col >= 0 && cfg.focus_row >= 0) {
            // The cell's diamond centre.
            float vx = 0.0f, vy = 0.0f;
            present::IsoView::cell_centre_view(cfg.focus_col, cfg.focus_row,
                                               vx, vy);
            dcam.set_focus(vx, vy);
        }
        if (cfg.dump_zoom != 1.0f) dcam.set_zoom(cfg.dump_zoom);
        // The frame dumps keep their explicit switch (--cutaway); the live
        // session starts with it ON.
        view_ptr->set_cutaway(cfg.dump_cutaway);
        // Signal phases + train/tram followers step on the
        // sim clock in dumps exactly like the interactive frame.
        // debug_run_ticks does not advance the scheduler clock, so the
        // requested tick count joins it (the goc_render_scene convention).
        view_ptr->set_anim_time(static_cast<std::uint64_t>(
                                    std::max(0, cfg.sim_ticks)) +
                                world.sim_ticks());
        view_ptr->render(dfb, dcam);
        // --no-hud (QA P2e): pure city render - skip the clock and the
        // pinned sample popup. (the interactive frame's chrome is the
        // retail set - the clock - so the dump draws no week strip, gang
        // panel or minimap either.)
        if (!cfg.no_hud) {
            Selection dump_none;   // the clock reads no selection
            FrameContext dfc{dfb, dcam, kWndScale, dump_none};
            clock_window.draw(dfc);
            if (const data::EconomicsTable* econ = wq.economics()) {
                Selection dsel;
                const core::CityGrid& g = *world.grid();
                if (cfg.popup_col >= 0 && cfg.popup_row >= 0) {
                    // Popup QA: pin the popup to a requested cell, optionally
                    // stamping a racket binding for the display-state shot
                    // (QA-ONLY dump pins: the grid is written through
                    // qa_world's grid — World has no non-const accessor).
                    if (cfg.popup_racket_gang >= 0) {
                        const core::Cell* c =
                            g.at(static_cast<std::uint32_t>(cfg.popup_col),
                                 static_cast<std::uint32_t>(cfg.popup_row));
                        const core::Cell* m =
                            c ? game::resolve_master(g, *c) : nullptr;
                        core::Cell* mut =
                            m ? const_cast<core::CityGrid*>(qa_world.grid())
                                    ->at_mutable(
                                    m->fine_col, m->fine_row)
                              : nullptr;
                        if (mut) {
                            mut->racket_gang = static_cast<std::int8_t>(
                                cfg.popup_racket_gang);
                            mut->racket_level = static_cast<std::uint8_t>(
                                std::clamp(cfg.popup_racket_level, 0, 4));
                            int prot = 20;
                            if (world.econ_state() &&
                                mut->biz_kind <
                                    world.econ_state()->records.size())
                                prot = world.econ_state()
                                           ->records[mut->biz_kind]
                                           .protection;
                            mut->biz_prot_demand = static_cast<std::uint32_t>(
                                prot * mut->racket_level / 2);
                        }
                    }
                    auto info = make_cell_info(g, *econ, cfg.popup_col,
                                               cfg.popup_row,
                                               world.economy());
                    if (info) {
                        dsel.active = true;
                        dsel.fc = cfg.popup_col;
                        dsel.fr = cfg.popup_row;
                        dsel.info = *info;
                        dsel.location = world.location_text(cfg.popup_col,
                                                            cfg.popup_row);
                        if (cfg.popup_rate) {
                            // Wage-page pin: mode 4 needs OUR manager
                            // occupying — stamp the human gang's first live
                            // person as the runner for the display shot.
                            const core::Cell* c2 = g.at(
                                static_cast<std::uint32_t>(cfg.popup_col),
                                static_cast<std::uint32_t>(cfg.popup_row));
                            const core::Cell* m2 =
                                c2 ? game::resolve_master(g, *c2) : nullptr;
                            core::Cell* mut2 =
                                m2 ? const_cast<core::CityGrid*>(
                                         qa_world.grid())
                                         ->at_mutable(m2->fine_col,
                                                     m2->fine_row)
                                   : nullptr;
                            const int hg = human_gang_idx(world);
                            const auto& all_p = world.entities().all();
                            std::size_t mgr = SIZE_MAX;
                            for (std::size_t i = 0;
                                 i < all_p.size() && mgr == SIZE_MAX; ++i)
                                if (all_p[i].kind ==
                                        core::EntityKind::Person &&
                                    all_p[i].alive && all_p[i].gang == hg)
                                    mgr = i;
                            if (mut2 && mgr != SIZE_MAX) {
                                mut2->runner_gang =
                                    static_cast<std::int8_t>(hg);
                                mut2->runner_entity =
                                    static_cast<std::uint32_t>(mgr + 1);
                                biz.mode = 4;
                                biz.wage = all_p[mgr].paid_wage();
                            }
                        }
                    }
                } else {
                    // Sample selection: first business cell near map centre.
                    const int cfc = static_cast<int>(g.fine_width()) / 2;
                    const int cfr = static_cast<int>(g.fine_height()) / 2;
                    for (int r = 0; r < 40 && !dsel.active; ++r) {
                        for (int dc = -r; dc <= r && !dsel.active; ++dc) {
                            for (int dr = -r; dr <= r && !dsel.active; ++dr) {
                                auto info = make_cell_info(g, *econ, cfc + dc,
                                                           cfr + dr,
                                                           world.economy());
                                if (info && info->is_business) {
                                    dsel.active = true;
                                    dsel.fc = cfc + dc;
                                    dsel.fr = cfr + dr;
                                    dsel.info = *info;
                                    dsel.location = world.location_text(
                                        cfc + dc, cfr + dr);
                                }
                            }
                        }
                    }
                }
                FrameContext dpc{dfb, dcam, kWndScale, dsel};
                biz_popup.draw(dpc);
            }
        }
        const std::vector<std::uint8_t> drgba = ui::fb_to_rgba(dfb, false);
        if (!util::write_png_rgba(cfg.dump_png, dfb.w, dfb.h, drgba)) {
            std::fprintf(stderr, "[app] dump-frame write failed\n");
            return 1;
        }
        std::printf("[app] dumped frame to %s (%dx%d)\n", cfg.dump_png.c_str(), dfb.w, dfb.h);
        return 0;
    }

    platform::WindowConfig wc;
    wc.title = DisplayModes::window_title();
    wc.width = cfg.width;
    wc.height = cfg.height;
    // Restore the persisted window size (options-page Screen Resolution).
    // DEFAULT_SCREENRES is the retail key (width tiers 640/800/1024) so an
    // imported registry preference maps to its retail pair via the height
    // fallback; the recode-new DEFAULT_SCREENRESH completes modern sizes.
    // Explicit --width/--height wins (the QA/scripting surface stays
    // deterministic); the 640x480 floor matches set_minimum_size below.
    DisplayModes::restore_size(settings, cfg.size_from_cli, wc.width,
                               wc.height);
    platform::Window window(wc);
    if (!window.valid()) {
        std::fprintf(stderr, "[app] window failed\n");
        return fatal_boot(
            "The game window could not be created (SDL video / renderer "
            "initialisation failed).");
    }
    // Belt-and-braces: keep the resize grip from producing degenerate
    // clients (the original ran a fixed 640x480; every HUD layout assumes at
    // least that). The dot-plot fb clamp covers externally forced sizes.
    window.set_minimum_size(640, 480);
    // Apply the persisted SP_VSYNC state (ctor default ON).
    if (!menu_state.opt_vsync) window.set_vsync(false);
    // The options page drives the window (vsync, the resolution cycler, the
    // window-mode toggle) from here on.
    menu.attach_window(window);

    // ---- Screen Resolution machinery (the options-page cycler) ------------
    // How scaled frames reach the window (0 nearest, 1 sharp bilinear,
    // 2 linear, the default: the original reaches a modern panel through a
    // display scaler).
    window.set_present_filter(static_cast<platform::Window::PresentFilter>(
        std::clamp(settings.get_int("PRESENT_FILTER", 2), 0, 2)));
    // game/display_modes (rebuild / the live applies / the boot
    // restore: mode list log, oversize clamp, window-mode restore); the
    // cycler's rebuild + resolution applies live in the menu screen.
    auto apply_window_mode = [&](bool fs) {
        display.apply_window_mode(window, settings, fs);
    };
    display.boot(window, settings, cfg.size_from_cli);

    // Smacker playback (libsmacker): intro/credits/outcome reels. Pass 1
    // pre-decodes the audio track into one buffer; pass 2 streams the video
    // paced by the file's usf. Any click/ESC/Enter skips. Returns false only
    // when the file is missing/unreadable (caller falls through silently).
    const bool videos_enabled = cfg.max_frames == 0 && !window.headless() &&
                                cfg.dump_png.empty() &&
                                cfg.dump_menu_png.empty() &&
                                cfg.dump_clipboard_png.empty() &&
                                cfg.dump_portraits_png.empty();

    // ---- soundtrack (the original CD audio: game/soundtrack — the
    // background decode of Music\1..7.mp3 + the MusicDirector jukebox).
    Soundtrack soundtrack;
    soundtrack.start(vfs, !window.headless() && audio.valid());
    soundtrack.seed(settings);

    // ---- reels (game/reel_player — prep + playback + the env-gated
    // [video] instrumentation; Alt+Enter stays live during a reel).
    ReelPlayer reels(vfs, window, audio, videos_enabled,
                     [&] { apply_window_mode(!win_mode_fs); });
    auto play_video = [&](const std::string& rel) -> bool {
        return reels.play_video(rel);
    };
    if (window.headless()) {
        std::printf("[app] headless build: map extent %dx%d iso px; no display\n",
                    maxx - minx, maxy - miny);
        std::printf("[app] this exe was built WITHOUT SDL3 (CI/tooling build).\n"
                    "[app] to play, run build_sdl\\bin\\RelWithDebInfo\\gangsters.exe"
                    " (or PLAY.cmd in the repo root).\n");
        return 0;
    }

    // Custom cursor set: Sprites.spr frames 8-24 are the shipped cursor bank
    // (contact sheet
    // cursor_sheet.png). Registered as reusable platform cursor slots at 2x
    // for modern DPI; the engine blits frames at mouse+hot, so the SDL
    // hotspot (the pointed-at pixel) is -hot. Contexts wired below (frame
    // tail): fr 8 arrow (widgets/book, wnd_cursor_for_hit 0x735F80 default),
    // fr 9 deny (non-movable title, 0x735F80 hit 402), fr 10 crosshair
    // (window/world client, hit 9 -> 10), fr 11 move arrows (movable title,
    // hit 402 -> 11). Adds the armed-order target frames
    // 21-24 (StreetView_CursorForHit 0x707860: client + mode 0-3 armed ->
    // fr 21+mode) and fr 19, the rotate pivot-pick arm (+0x148). The menu
    // selects slot -1 = the OS arrow (the original front-end used
    // IDC_ARROW, 0x62E520).
    //
    // Fr 25-36 are the animated busy pocket
    // watch. Retail runs a watchdog thread (0x62EED0 @0x62EFB8) that swaps
    // cursor id 25 in when the frame stamp goes stale > 500 ms and advances
    // the phase every 200 ms; same model here — the frames feed the platform
    // StallWatchdog (native cursor twins of the slot art) and every pump()
    // stamps it, so scene loads / big saves show the ticking watch and
    // normal frames never trip it.
    platform::StallWatchdog stall_watchdog;
    if (ui_chrome) {
        for (int fr : {8, 9, 10, 11, 12, 13, 14, 15, 19, 21, 22, 23, 24, 25, 26, 27, 28, 29,
                       30, 31, 32, 33, 34, 35, 36}) {
            if (ui_chrome->size() <= static_cast<std::size_t>(fr)) continue;
            const goc::assets::Sprite& ar = (*ui_chrome)[static_cast<std::size_t>(fr)];
            if (ar.w <= 0 || ar.h <= 0) continue;
            const int cs = 2;
            std::vector<std::uint8_t> cur(static_cast<std::size_t>(ar.w * cs) *
                                          (ar.h * cs) * 4);
            for (int y = 0; y < ar.h * cs; ++y)
                for (int x = 0; x < ar.w * cs; ++x) {
                    const Rgba c =
                        ar.pixels[static_cast<std::size_t>(y / cs) * ar.w + x / cs];
                    const std::size_t o =
                        (static_cast<std::size_t>(y) * ar.w * cs + x) * 4;
                    cur[o + 0] = c.r; cur[o + 1] = c.g;
                    cur[o + 2] = c.b; cur[o + 3] = c.a;
                }
            const int hx = std::clamp(-ar.hotspot_x * cs, 0, ar.w * cs - 1);
            const int hy = std::clamp(-ar.hotspot_y * cs, 0, ar.h * cs - 1);
            window.register_cursor(fr, ar.w * cs, ar.h * cs, cur.data(), hx, hy);
            if (fr >= 25 && fr <= 36)
                stall_watchdog.add_frame(ar.w * cs, ar.h * cs, cur.data(),
                                         hx, hy);
        }
        window.select_cursor(8);   // arrow until the frame loop takes over
    }
    stall_watchdog.start();            // no-op if the watch frames are absent
    window.set_heartbeat(&stall_watchdog);
    int cursor_slot = 8;
    bool pointer_shown = true;   // The fast-forward pointer hide
    // (spec 3b; 0x738AA0): a ramp that sets dword_7B3B7C = 1
    // freezes the cursor sprite where it was. The OS pointer is hidden and
    // the sprite is drawn into the held image at that spot.
    bool frozen_cur_on = false;
    float frozen_cur_x = 0.0f, frozen_cur_y = 0.0f;
    const bool cursor_debug = []() {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_CURSOR_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_CURSOR_DEBUG") != nullptr;
#endif
    }();
    // The [perf] / [driving] 5-second telemetry rows are a QA
    // instrument (fps + sim/draw cost, the tick profile, the per-window
    // executed-tick count the QA drivers read as the pause oracle, the
    // driver-model assert) — off in release play; GOC_PERF=1 turns them on
    // (*.ps1 set it; lists it).
    const bool perf_log = []() {
#if defined(_MSC_VER)
        char v[8] = {};
        std::size_t len = 0;
        if (getenv_s(&len, v, sizeof(v), "GOC_PERF") != 0 || len == 0)
            return false;
        return v[0] != '\0' && v[0] != '0';
#else
        const char* v = std::getenv("GOC_PERF");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
#endif
    }();

    present::Camera cam;
    cam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
    if (cfg.focus_col >= 0 && cfg.focus_row >= 0) {
        // QA drivers: start the windowed camera on a known fine cell (the
        // dump path honours these already). Its diamond centre.
        float vx = 0.0f, vy = 0.0f;
        present::IsoView::cell_centre_view(cfg.focus_col, cfg.focus_row, vx,
                                           vy);
        cam.set_focus(vx, vy);
    }
    float zoom = 1.0f;
    cmd.set_speed({0});
    cmd.set_paused({true});  // sim starts when Play is clicked

    // Facade-aware click pick (the sprite-accurate
    // refinement): now IsoView::pick_cell — the probe runs in the view's
    // RENDER frame so it stays correct under the R7 flipped map (the old
    // in-app lambda probed normal-frame candidates only; view lane hunk,
    // logic unchanged for normal views).
    auto pick_cell = [&](float px, float py, const present::Framebuffer& pfb,
                         const present::Camera& pcam, int& fc, int& fr) -> bool {
        return view_ptr->pick_cell(px, py, pfb, pcam, fc, fr);
    };

    // ---- page-transition fades ------------
    // game/page_transitions (`transitions`, declared with the menu above —
    // the menu's page swaps need it from construction): the fade ramp, the
    // deferred page swap (run once at black by the frame driver below) and
    // the buffered click — every transition site calls
    // transitions.begin(out_step, swap).

    present::Framebuffer fb;
    // The composed Framebuffer presents DIRECTLY — Rgba's byte
    // layout {r,g,b,a} is exactly the ABGR8888 stream present_frame()
    // uploads, so the old per-frame repack into a second byte buffer was
    // pure memory traffic (profiled at 5.5-6.5 ms/f at 1920x1200, ~24% of
    // the frame). The asserts pin the layout the reinterpret_cast relies
    // on; fade/screenshots operate on the same bytes in place.
    static_assert(sizeof(assets::Rgba) == 4 &&
                      offsetof(assets::Rgba, r) == 0 &&
                      offsetof(assets::Rgba, g) == 1 &&
                      offsetof(assets::Rgba, b) == 2 &&
                      offsetof(assets::Rgba, a) == 3,
                  "present_frame passes Framebuffer::px as raw RGBA bytes");
    const auto fb_bytes = [&fb]() -> std::uint8_t* {
        return reinterpret_cast<std::uint8_t*>(fb.px.data());
    };
    AppState state = AppState::Menu;
    if (cfg.autoplay) {   // QA shortcut: the scene is already loaded
        state = AppState::Playing;
        cmd.set_paused({false});
        if (cfg.speed_level > 0)   // QA: start fast-forwarded (--speed 0..4)
            cmd.set_speed({std::clamp(cfg.speed_level, 0, 4)});
        // The roster selection exists from frame 0 (the §5.5 ring + the
        // armed-order selection both read it; interactive
        // sessions built it lazily on the first book open).
        clip_rebuild_roster();
        // Banner names the LOADED scene (scene_name tracks the world;
        // cfg.scene printed the default stem on --new-game boots).
        std::printf("[menu] PLAY -> %s (autoplay, speed level %d)\n",
                    scene_name.c_str(), world.scheduler().speed_level());
    }
    Selection sel;
    // ---- armed-order target modes + rotate glide ----------
    // ONE PickMode variant (game/pick_mode.h): Armed = street-view
    // +0x1E0 (0 kill / 1 assault / 2 tail / 3 move-to-cell; mode 4 stop
    // never persists — End issues immediately and auto-disarms, per §2.2),
    // Rotate = +0x148 (the strip-108 arm; F is the recode binding), Glide =
    // the 0x707EB0 flight. Retail keeps separate flags but its cursor/click
    // chains only ever service one, so arming one drops the other — the
    // variant makes that exclusivity structural.
    PickMode pick;
    // (the table + cursor ride StreetScreen::kCheatHanson /
    // cheat_pos.)
    // Rotate glide state (0x707EB0) = PickGlide: scroll target
    // +0x120/+0x124 (world px, x quantised &~3), glide-active +0x144 (the
    // variant holding PickGlide), pending-flip +0x140. The working point
    // glides in INTs (retail scroll coords) at the retail per-present
    // cadence — a 60 Hz accumulator, dt-scaled so high-refresh displays keep
    // the retail speed. Input is modal during flight (dword_7B3B7C);
    // numpad-5 aborts glide+flip (DIK 0x4C), Esc = recode ergonomic twin.
    // Plan-view tooltip chip (planview_click 0x754420 / tooltip 0x754570):
    // the first click on a cell shows a name chip anchored above the click
    // point for 4 s; a second click on the same cell — or on the chip
    // itself, which acts as a button — opens the info window.
    // game/ui/street_overlays.{h,cpp} paints it; the street click arms and
    // fires it through the historical `chip` state.
    ui::TooltipChip chip_window{app_assets};
    auto& chip = chip_window.state;
    // The recode-only centre notice banner (`week_banner`)
    // is gone with the WEEK/SPEED bar it was drawn in. Each notice either
    // rides its retail channel (the armed / pivot cursors, the reader's
    // Weekly report message + the week-end interstitial) or was dropped
    // where retail shows nothing - the cues and the [armed] / [rotate] /
    // [save] / [load] / [autosave] log lines stay. The second-
    // instance warning keeps its main.cpp log line.
    // The weekly rotating autosave is the management screen's exit save (Begin YES /
    // the Ctrl+Q quit chord, below); a failed write raises retail's error box (0x7044B0) and
    // keeps the planning screen. (The Invalid-cue-on-the-first-failed-rollover path is
    // gone: the rollover writes no autosave.)

    // ---- week-ended interstitial (factory type 18, ctor 0x43DCE0 / update
    // 0x43DE20) — game/ui/street_overlays.{h,cpp}. Spawned at the
    // rollover; RETURN / the OK widget (408) / the autoplay auto-advance
    // open the management book on the newspaper; ESC does nothing
    // (0x43DE20 has no street exit).
    ui::WeekEndWindow week_end_window{app_assets};
    auto& week_end = week_end_window.state;
    // Week-end newspaper presentation: the original's rollover
    // chain is WeekEndedPanel OK/RETURN -> clipboard open 0x738AA0 ->
    // Hud_enterNewspaperView setMode(11,11). The recode presents the news
    // front page
    // directly at the boundary (the interstitial's auto-advance path).
    // (SETTLED live): retail holds the sim on the
    // week-complete latch city+0x16E8 from "Week N has ended" through the
    // paper and the planning book until "Begin the Working Week" clears it
    // (0x738C50); the UI flag +0x14E4 is only the Pause toggle. The recode's
    // halt is the Planning phase below (planning on whenever the paper
    // auto-presents and the session is not autoplay). Live play only:
    // never in --frames smokes or headless runs (dump modes exit earlier).
    // (--shot-after soak runs keep the city visible: no auto paper.)
    const bool auto_present_news =
        mgmt_ok && cfg.max_frames == 0 && !window.headless() &&
        cfg.shot_after == 0;
    // PRE-WEEK PLANNING policy (week_plan.h): interactive sessions halt
    // into the planning phase at each weekly rollover; autoplay/QA soaks
    // keep the continuous flow (the attract-mode analog).
    cmd.set_planning_enabled({auto_present_news && !cfg.autoplay});
    // Close the book back to the city with the §1.3 player-HQ scroll.
    auto close_clipboard_home = [&]() {
        clip.open = false;
        clock.shown = true;   // 0x738C50 L55 (dword_7C0034 = 1)
        // 0x5E4500,133-151 normal state 7 calls 0x4168E0:
        // setMode(9,9) before the clipboard close. This is a hidden state,
        // not the newspaper fold that requests Restore/Restore.
        clip_set_pages(BookLeft::Objectives, BookRight::Blank);
        clip.news_auto = false;
        clip.target_victim = SIZE_MAX;
        clip.target_place = 0;   // econ2: an entity row or none
        clip.order_status.clear();
        clip.map_dirty = true;
        // Leaving the Organizer shuts the Clipboard
        // (0x5E4500 exit state 7 -> 0x50ED00(0)); its search box would
        // otherwise still hold the keyboard at the next week's book.
        ui::book::clipboard_close(book_screen.context());
        for (const core::GangDef& g : world.gangs())
            if (&g == local_gang_def(world) && g.hq_col >= 0) {
                // The HQ cell's diamond centre.
                float vx = 0.0f, vy = 0.0f;
                present::IsoView::cell_centre_view(g.hq_col, g.hq_row, vx, vy);
                cam.set_focus(vx, vy);
                break;
            }
    };
    // The auto paper's Esc dismisses to the city through it.
    book_screen.set_close_home(close_clipboard_home);
    // The paper's exits to the city (game/ui/book/news_page).
    book_screen.news.set_hooks(
        ui::book::NewsHooks{[&]() { close_clipboard_home(); },
                            // The tab disable + the pager.
                            [&](int tab) {
                                return static_cast<int>(
                                    newspaper
                                        .section_pages(
                                            tab, news_qa_stage
                                                     ? *news_qa_stage
                                                     : world.news_digest())
                                        .size());
                            },
                            [&]() { return secret_in_the_news(settings).has_value(); }, extra_read});
    // ---- the explicit start-the-week action -------------------
    // Retail gates the planning->working transition behind the modal "Begin
    // the Working Week?" prompt (UI_ShowBeginWorkingWeekDialog 0x5EE370,
    // titled "Week %i" — "Week %i of %i" in the type-3 power campaign — with
    // week# city+0x2594 printed +1). The week-cycle FSM (mgmt+0x4298,
    // answers/coverage_06_10): the GO/exit commands request the week start
    // (state 4), the dialog waits (state 3), and ONLY the confirm callback
    // 0x5EE440 commits it (state 5 -> run the week). The dialog is a type-14
    // two-option window — the recode's book_confirm IS that family (§1.4), so both begin-week
    // controls raise it over the management book.
    // The management screen's exit save (0x5E4500 states 4-6: 0x704420 "Saving game."
    // then 0x7041E0). Bound once SessionTick exists (below); false = the write failed.
    std::function<bool()> write_exit_autosave;
    // 0x7044B0: the error box the failed save opens (0x5E4500 f.179-f.181, state 8); the screen
    // stays up and the next GO / quit sets state 4 again, which retries.
    auto raise_autosave_error = [&]() {
        book_confirm = BookConfirm{};
        book_confirm.active = true;
        book_confirm.buttons = 9000;
        book_confirm.text =
            "There was an error saving the game. Please check that you have sufficient disk "
            "space.";
        ui_cues.play(ui::UiCue::Invalid);
    };
    // The exit save runs while the planning screen holds the world (Begin YES, the Ctrl+Q quit
    // chord); returns true when the leave may go on.
    auto exit_autosave_ok = [&]() {
        if (!world.planning() || !write_exit_autosave) return true;
        if (write_exit_autosave()) return true;
        raise_autosave_error();
        return false;
    };
    // 0x5EE440 and 0x5E4500 show 0x704420
    // before 0x7041E0. Keep the book modal through one presentation.
    enum class BookExit { None, BeginWeek, Quit };
    BookExit pending_exit = BookExit::None;
    auto request_book_exit = [&](BookExit next) {
        pending_exit = next;
        book_confirm = BookConfirm{};
        book_confirm.active = true;
        book_confirm.buttons = ui::book::kConfirmNoButtons;
        book_confirm.text = "Saving game.";
    };
    // In a match Begin says "ready"; the week starts when everybody has said so.
    bool mp_wait_box = false;
    const auto raise_mp_wait_box = [&] {
        book_confirm = BookConfirm{};
        book_confirm.active = true;
        book_confirm.buttons = 0;
        book_confirm.text = "Waiting for the other players.";
        book_confirm.on_yes = [&] {
            mp_wait_box = false;
            if (mp::Match* m = mp_front.match()) m->set_week_ready(false);
        };
        mp_wait_box = true;
    };
    auto begin_week_commit = [&]() {
        ui_cues.play(ui::UiCue::Click);
        if (mp_in_play) {
            if (mp::Match* m = mp_front.match()) {
                m->set_week_ready(true);
                raise_mp_wait_box();
            }
            return;
        }
        // (0x5E4500 case 7): the book fades out (step 10);
        // at black the Begin phases run (the command, 0x738C50's close) and
        // the city's own fade-in (step 7 + 2-frame arm, sim locked) is the
        // driver's default. The Loading / Prison art 0x5E4500 binds
        // at that black is invisible in either reading (c3): not drawn.
        transitions.begin(10, FadeSite{true, false, false}, [&] {
            cmd.begin_working_week();
            ui::book::drop_job_card(clip);
            clip.order_status.clear();
            close_clipboard_home();
        });
    };
    auto open_begin_week_confirm = [&]() {
        if (!world.planning()) return;
        if (!clip.open) {
            // The prompt rides the management screen (retail: the dialog is
            // a mgmt-owned window; the view-side GO commands route into the
            // same FSM) — a world-side request opens the book under it.
            clip.open = true;
            week_end.active = false;
            week_end.ok = false;
            clip_set_pages(BookLeft::Restore, BookRight::Restore);
            clip_rebuild_roster();
            ui::book::team_line_drop(clip);   // A new store, no commit
            ui::book::pay_clip_drop(clip);    // likewise
            clip.map_dirty = true;
        }
        char t[96];
        if (world.victory().type == 3 && world.victory().target_weeks > 0)
            std::snprintf(t, sizeof(t),
                          "Week %u of %d. Begin the Working Week?",
                          world.week() + 1, world.victory().target_weeks);
        else
            std::snprintf(t, sizeof(t), "Week %u. Begin the Working Week?",
                          world.week() + 1);
        book_confirm.active = true;
        book_confirm.text = t;
        book_confirm.on_yes = [&] { request_book_exit(BookExit::BeginWeek); };
        ui_cues.play(ui::UiCue::Click);
    };
    // The spread chrome's shell services (the drag ghost's face
    // cache, the planning curl's begin-week confirm).
    book_screen.chrome.set_hooks(ui::book::ChromeHooks{
        [&](std::uint32_t seed) { return cached_portrait(seed); },
        [&]() { open_begin_week_confirm(); }});
    // PRE-WEEK PLANNING plaque (world layer, top-centre) — game/ui/
    // street_overlays.{h,cpp}. The bracketed begin-week hotspot is a view-
    // side GO command: it requests the week start (retail FSM state 4) and
    // raises the "Begin the Working Week?" confirm over the management book
    // the plaque hides under the book and the interstitial.
    ui::PlanningPlaque planning_plaque{world, app_assets, clip.open, week_end,
                                       [&] { open_begin_week_confirm(); }};
    // The street view's floating windows as ONE stack (game/ui/
    // window_stack.h), walked in today's three orders — the click routing,
    // the cursor ladder, the paint — preserved exactly.
    // The street view's icon strip — retail window type 2's
    // STYLE-1 strip (WindowIcons fr 0, ids 100..111; game/ui/
    // world_strip.h). Live slots: 100 Pause
    // (Game_TogglePause 0x46AF90 -> the scheduler pause, the P/Space keys'
    // command), 101 Help (the shared '?' latch), 105 Center on
    // Headquarters (0x709380 'i': vtable+0x74 on the local gang's HQ tile
    // — the recode centres immediately, the book-close HQ focus formula),
    // 108 Flip Screen (the +0x148 rotate arm, F's twin) and 109 Remove
    // Buildings (map+0x984). The other slots are documented no-ops.
    // The ROOFTOP VIEW (retail window type 1; game/ui/
    // rooftop_window.h). The views are exclusive full-screen windows: the
    // street's 103 / Space open it on the street camera's world point
    // (0x707B80 -> 0x754180 mode 1, the footprint flash); its Space / a
    // 104-armed footprint click reopen the Street view (0x754E30
    // 0x753FD0). The strip restyles with the view (style 1 <-> 2).
    ui::RooftopWindow rooftop{app_assets};
    ui::WorldStripWindow* world_strip_ptr = nullptr;   // bound below
    // The quit dialog behind the close box (0x738EB0).
    ui::QuitDialogWindow quit_dialog{app_assets};
    int title_fc = -1, title_fr = -1;   // the cell the title was last asked for
    const present::IsoView* rooftop_owner = nullptr;   // the session's view
    // The street window's carried layer word (+0x214, 0x70E7B0):
    // never drawn by the street (0x7074E0 has no layer), only handed to the
    // Rooftop / City Plan on open and taken back on close (0x754E30,
    // 0x753FD0, 0x4EB730). A new session builds a new street
    // window (0x706E30 zeroes it), so the word is keyed to the session's view.
    ui::StreetWord street_layers;
    const auto street_word = [&]() -> unsigned {
        return street_layers.get(view_ptr.get());
    };
    const auto open_rooftop = [&]() {
        if (!world.grid() || !view_ptr) return;
        int wx = 0, wy = 0;
        ui::RooftopWindow::focus_to_world(cam.x(), cam.y(), wx, wy);
        rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, true);
        // 0x707B80: the layer word carries over ({1, mask & ~0x128}
        // + the 8/0x20/0x100 re-toggles = the whole word).
        rooftop.layers = street_word();
        rooftop_owner = view_ptr.get();
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Rooftop);
    };
    const auto close_rooftop = [&](int wx, int wy) {
        float fx = 0.0f, fy = 0.0f;
        ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
        cam.set_focus(fx, fy);
        street_layers.set(view_ptr.get(), rooftop.layers);   // 0x754E30
        rooftop.close();
        rooftop_owner = nullptr;
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Street);
    };
    // 102: the CITY PLAN (retail window type 0; game/ui/
    // city_plan_window.h). The street's 102 opens it on the street camera's
    // world point (0x707B80 -> 0x4EBB10 mode 1), the Rooftop's 102
    // on the Rooftop's view centre (0x753DD0, mode 3), both carrying
    // the layer word; Insert forces 102 in both. On the plan, an armed
    // 103 / 104 footprint press opens the Rooftop / Street view on the
    // footprint centre (0x4EB730, vt+0x74 mode 4: no flash).
    ui::CityPlanWindow city_plan{app_assets};
    rooftop.legends.set_face(popup_face);
    city_plan.legends.set_face(popup_face);
    const present::IsoView* city_plan_owner = nullptr;
    const auto open_city_plan = [&]() {
        if (!world.grid() || !view_ptr || city_plan.active()) return;
        int wx = 0, wy = 0;
        unsigned word = 0;
        int mode = 1;
        if (rooftop.active()) {
            rooftop.centre_world(fb.w, fb.h, kWndScale, wx, wy);
            word = rooftop.layers;
            mode = 3;
            rooftop.close();
            rooftop_owner = nullptr;
        } else {
            ui::RooftopWindow::focus_to_world(cam.x(), cam.y(), wx, wy);
            word = street_word();
        }
        city_plan.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, mode);
        city_plan.layers = word;
        city_plan_owner = view_ptr.get();
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::CityPlan);
    };
    // 0x4EB730: the plan closes and the footprint's view opens on (wx, wy).
    const auto leave_city_plan = [&](bool to_rooftop, int wx, int wy) {
        const unsigned word = city_plan.layers;
        if (!to_rooftop) {   // 0x4EB730: the street takes the word
            street_layers.set(view_ptr.get(), word);
        }
        city_plan.close();
        city_plan_owner = nullptr;
        float fx = 0.0f, fy = 0.0f;
        ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
        cam.set_focus(fx, fy);
        if (to_rooftop && world.grid()) {
            rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, false);
            rooftop.layers = word;
            rooftop_owner = view_ptr.get();
            if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Rooftop);
            return;
        }
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Street);
    };
    ui::WorldStripWindow world_strip{
        app_assets,
        ui::StripStyle::Street,
        {[&] { cmd.set_paused({!world.scheduler().paused()}); },
         [&] {
             for (const core::GangDef& g : world.gangs())
                 if (&g == local_gang_def(world) && g.hq_col >= 0) {
                     if (city_plan.active() && world.grid()) {
                         // 0x4EC770 'i': vt+0x74 0x4EBB10 mode 1.
                         city_plan.open(*world.grid(), 96 * g.hq_col + 48,
                                        96 * g.hq_row + 48, fb.w, fb.h,
                                        kWndScale, 1);
                         break;
                     }
                     if (rooftop.active() && world.grid()) {
                         // 0x754E30 105: vt+0x74 0x754180 on the HQ tile.
                         rooftop.open(*world.grid(), 96 * g.hq_col + 48,
                                      96 * g.hq_row + 48, fb.w, fb.h,
                                      kWndScale, true);
                         break;
                     }
                     // The HQ cell's diamond centre, the street twin of
                     // the 96 * hq + 48 above.
                     float vx = 0.0f, vy = 0.0f;
                     present::IsoView::cell_centre_view(g.hq_col, g.hq_row,
                                                        vx, vy);
                     cam.set_focus(vx, vy);
                     break;
                 }
         },
         // 108-117 -> 0x754960 on the view's layer word: the Rooftop's
         // own word.
         [&](unsigned mask) {
             if (city_plan.active()) {   // 0x4EBF00 on the plan's word
                 city_plan.layers = ui::WorldStripWindow::toggle_layers_rooftop(
                     city_plan.layers, mask, ui::strip_grey_face(world, human_gang_idx(world), 109));
                 return;
             }
             if (rooftop.active()) {
                 rooftop.layers = ui::WorldStripWindow::toggle_layers_rooftop(
                     rooftop.layers, mask, ui::strip_grey_face(world, human_gang_idx(world), 109));
                 return;
             }
             // The street arm is gone: 0x709380's press switch has no layer
             // arm; the strip only sends Layer on the other two.
         },
         // 108 'l': toggle the rotate arm (the F key's chain);
         // a glide in flight is input-modal (dword_7B3B7C).
         [&] {
             if (gliding(pick)) return;
             const bool now_armed = !rotate_armed(pick);
             if (now_armed)
                 pick = PickRotate{};
             else
                 pick = PickIdle{};
             std::printf("[rotate] %s\n", now_armed ? "armed (strip 108)"
                                                    : "disarmed (strip 108)");
         },
         // 109 'm': toggle map+0x984 (Remove Buildings).
         [&] {
             view_ptr->set_buildings_removed(!view_ptr->buildings_removed());
         },
         // The latched faces (0x7074E0 L130; the Rooftop's
         // 0x756FE0 104/100 + its set filter bits).
         [&](int id) {
             if (city_plan.active()) {   // 0x4EE5B0
                 if (id == 100) return world.scheduler().paused();
                 if (id == 103)
                     return city_plan.footprint_armed() &&
                            city_plan.footprint_rooftop();
                 if (id == 104)
                     return city_plan.footprint_armed() &&
                            !city_plan.footprint_rooftop();
                 const int m = ui::WorldStripWindow::layer_mask(id);
                 return m > 0 &&
                        (city_plan.layers & static_cast<unsigned>(m)) != 0;
             }
             if (rooftop.active()) {
                 if (id == 100) return world.scheduler().paused();
                 if (id == 104) return rooftop.footprint_armed();
                 const int m = ui::WorldStripWindow::layer_mask(id);
                 return m > 0 && (rooftop.layers & static_cast<unsigned>(m)) != 0;
             }
             switch (id) {
                 case 100: return world.scheduler().paused();
                 case 108: return rotate_armed(pick);
                 case 109: return view_ptr->buildings_removed();
                 default: return false;
             }
         },
         // Street 103 -> the Rooftop; rooftop 104 -> the footprint.
         [&] { open_rooftop(); },
         [&] {
             if (city_plan.active())
                 city_plan.toggle_footprint(false);   // 0x4EB620 104
             else
                 rooftop.toggle_footprint();
         },
         // 102 -> the City Plan; on the plan 103 -> the rooftop
         // footprint (0x4EB620).
         [&] { open_city_plan(); },
         [&] { city_plan.toggle_footprint(true); },
         // 106 / 107 (all three views): raise / open the type-8
         // tagged list; 0x753150 closes every type-6 watch window.
         [&] { watch_windows.open_tag_list(kWndScale); },
         [&] { watch_windows.close_all(); },
         // The message strip 0x482800 (faces) and its presses —
         // 408-411 open the reader on the category (0x482770), 412 toggles
         // Override (0x482930). The RMB-hold centring 0x482960 is
         // MsgReader::strip_rmb_centre (GH-BATCH3 #6) + Ctrl+F5-F8.
         [&](int slot) { return msg_reader.strip_face(slot); },
         [&](int id) {
             if (id == 412)
                 inbox.mute_all = !inbox.mute_all;
             else
                 msg_reader.open_on_category(id - 408);
             ui_cues.play(ui::UiCue::Click);
         },
         // The close box (0x709380 -> 0x407F13). The week-ended box holds
         // no grab (its init 0x43DDB0 calls 0x4A5830, not 0x4A5800 - the only +0x3C writer), so the
         // dialog rises over it.
         [&] { quit_dialog.raise(); },
         // The grey faces (0x7074E0 @0x7077AD, 0x759B90 / 0x4F01D0)
         // : 109 = the gang command's +0xFC list (+0x108) is empty, 106 = that and
         // no accountant (+0x488) and no lawyer (+0x48C).
         [&](int id) { return ui::strip_grey_face(world, human_gang_idx(world), id); }},
        &help_mode};
    world_strip_ptr = &world_strip;
    // The watch strip's 100 'd' (0x4A97F0) centres the main view on
    // the person (vt+0x74 at 96*cell + sub; the plan / Rooftop mode 2).
    // The edge-resize cursor warps (0x62EB10 / 0x62EB30 / 0x62EB50, 0x7366F0): design px
    // through the same letterbox mapping as the focus ring (window.warp_cursor).
    watch_windows.warp_cursor = [&](int x, int y) {
        window.warp_cursor(static_cast<float>(x * kWndScale), static_cast<float>(y * kWndScale));
    };
    // The map windows' drag edge warp / press-point restore (0x4090CF).
    city_plan.warp_cursor = rooftop.warp_cursor = watch_windows.warp_cursor;
    // The City Plan / the Rooftop goes to a world point, with its flash (vt+0x74 0x4EBB10 / 0x754180);
    // false with the street up.
    const auto centre_map_view = [&](int wx, int wy, int mode) {
        if (!world.grid()) return false;
        if (city_plan.active()) city_plan.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, mode);
        else if (rooftop.active()) rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, true);
        else return false;
        return true;
    };
    msg_reader.centre_map_view = [&](int wx, int wy) { return centre_map_view(wx, wy, 1); };
    watch_windows.locate = [&](std::uint32_t id1) {
        const auto& all = world.entities().all();
        if (id1 == 0 || id1 > all.size() || !world.grid()) return;
        const core::Entity& e = all[id1 - 1];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        if (!centre_map_view(wx, wy, 2)) {
            float fx = 0.0f, fy = 0.0f;
            ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
            cam.set_focus(fx, fy);
        }
    };
    // 0x752BD0: the business window of a cell, asked for by a rooftop's name plate (the book's map or the view).
    const auto open_business_window = [&](int fc, int fr) -> bool {
        if (!world.grid() || !wq.economics()) return false;
        const auto info = make_cell_info(*world.grid(), *wq.economics(), fc, fr, world.economy());
        if (!info) return false;
        biz_popup.save_wage_page(sel);   // BIZ-02
        sel.active = true;
        sel.fc = fc;
        sel.fr = fr;
        sel.info = *info;
        sel.location = world.location_text(fc, fr);
        biz.mode = 1;
        biz.confirm_text.clear();
        return true;
    };
    // The open city's world pass + its input phases.
    ui::StreetScreen street{world, wq, app_assets, rooftop, city_plan};
    {
        ui::StreetHooks sh{open_city_plan, leave_city_plan, open_rooftop,
                           close_rooftop, {}};
        sh.cheat_used = [&]() { EggWatch::cheat_used(settings); };
        sh.open_business = [&](int fc, int fr) { (void)open_business_window(fc, fr); };
        // The clock rect the Order Box steps aside from
        // (dword_7C0020 +0..+12: the berth and Clock.spr fr 48's size,
        // 0x74DE10), at the clock's chrome tier.
        sh.clock_rect = [&]() {
            ui::OrderBox::ClockRect r;
            const auto& cb = app_assets.clock_bank;
            if (clock.x < 0 || !cb || cb->size() <= 48) return r;
            r.x = static_cast<int>(clock.x);
            r.y = static_cast<int>(clock.y);
            r.w = (*cb)[48].w * clock.scale;
            r.h = (*cb)[48].h * clock.scale;
            return r;
        };
        // 0x752820 from the street press (a label press / the sprite's double
        // click); no cue.
        sh.open_watch = [&](std::size_t ent) {
            watch_windows.open(static_cast<std::uint32_t>(ent) + 1, fb.w / kWndScale,
                               fb.h / kWndScale, kWndScale);
        };
        street.set_hooks(std::move(sh));
    }
    // The watch strip's 102..104 (0x4A97F0 'f' / 'g' / 'h' ->
    // entity sub-commands 14 / 15 / 16 through the SimCommands watch verbs).
    watch_windows.strip_cmd = [&](int id, std::size_t man) {
        const int hgi = human_gang_idx(world);
        const StopUnitCmd c{static_cast<std::uint32_t>(hgi < 0 ? 0 : hgi),
                            static_cast<std::uint32_t>(man)};
        ui_cues.play(ui::UiCue::Click);
        if (id == 102) cmd.watch_cancel_order(c);
        else if (id == 103) cmd.watch_wait_continue(c);
        else if (id == 104) cmd.watch_leave_vehicle(c);
    };
    // SetTarget / 0x4A8C90's write of the man's +0x84 0x800000.
    // B40: not in a match, where World::set_watch_scatter takes no mark (world.h) and the refusal would sound.
    watch_windows.scatter_mark = [&](std::size_t man, bool on) {
        if (world.multiplayer()) return;
        const StopUnitCmd c{0, static_cast<std::uint32_t>(man)};
        if (on) cmd.watch_scatter_mark(c);
        else cmd.watch_scatter_clear(c);
    };
    ui::WindowStack overlays;
    overlays.bind(ui::WindowId::Strip, world_strip);
    overlays.bind(ui::WindowId::Quit, quit_dialog);
    overlays.bind(ui::WindowId::WeekEnd, week_end_window);
    overlays.bind(ui::WindowId::Plaque, planning_plaque);
    overlays.bind(ui::WindowId::Watch, watch_windows);
    overlays.bind(ui::WindowId::Reader, msg_reader);
    overlays.bind(ui::WindowId::BizPopup, biz_popup);
    overlays.bind(ui::WindowId::BizTooltip, biz_captions);
    overlays.bind(ui::WindowId::Chip, chip_window);
    overlays.bind(ui::WindowId::Clock, clock_window);
    auto last = std::chrono::steady_clock::now();
    int frames = 0;
    bool running = true;
    bool outcome_reel_played = false;   // one cutscene per latched outcome
    bool hof_scored = false;            // one HoF write per latched outcome
    // city+0x16D4, the session's HoF slot of the local player's
    // record (0x667DA0 @0x66824C writes it only for the gang at city+0x210;
    // -1 at every session build, 0x650EE0 @0x651C4F).
    int session_hof_rank = -1;
    // The career id (retail cmd+2084 — the gang ctor's GetTickCount
    // stamp). Rolled once per career at session start, serialized in the
    // GOCS v26 tail, and used as the HoF same-person dedupe key + the
    // record's person-id portrait seed. |1 keeps it nonzero (0 = the
    // core's "unstamped" sentinel, which fresh test boots keep for
    // determinism).
    auto career_roll = []() -> std::uint32_t {
        return static_cast<std::uint32_t>(std::chrono::steady_clock::now()
                                              .time_since_epoch()
                                              .count()) |
               1u;
    };
    // HoF_ScoreAndWrite (0x667DA0), ported whole — runs at EVERY
    // weekly rollover per the retail chain (Victory_EvaluateWeekly →
    // score per human-controlled gang → the
    // outcome subcode reads the fresh rank), plus the final game-over
    // pass that folds the outcome bonus in. Four exact 21-entry threshold
    // buckets over the retail composites — live metric + the authored s15
    // baseline (+1236/+1240/+1244), crime = the +1248 base + the LIFETIME
    // +1264/+1268 income accumulators — the humBonus/type-0-loss modifier
    // (hof_outcome_bonus), clamp 0..100; kills = the +1232 base + the
    // session's attributed kills; the record dedupes by career stamp and
    // insert-sorts into the 11 slots (hof_insert), newest personal row
    // highlighted red (dword_80CB94), file rewritten per write exactly
    // like retail.
    auto hof_score_write = [&]() {
        const int hgi = human_gang_idx(world);
        if (hgi < 0) return;
        if (world.custom_game()) return;   // Its scores do not compare with a normal game's
        const std::size_t hg = static_cast<std::size_t>(hgi);
        if (world.career_stamp() == 0)   // belt-and-braces (start paths stamp)
            cmd.set_career_stamp({career_roll()});
        // (app wiring; 3.19): 0x667DA0
        // scores each live metric + its +1236/+1240/+1244 weekly high-water
        // base, reads the wealth metric from the 0x6DD2A0 total-wealth
        // rating (the treasury was a recode substitution), and STORES the
        // raw v58 / v59 / v60 at +4/+8/+12, the gang command's person id
        // (cmd+64) at +80 and the career id (cmd+2084) at +96 — the dedupe
        // key (game/hof.h hof_fill_scored, game/world_queries.h).
        const game::HofLiveMetrics hm = hof_live_metrics(world, hg);
        const int bonus =
            world.outcome() == core::Outcome::None
                ? 0
                : game::hof_outcome_bonus(static_cast<int>(world.outcome_for(world.local_gang())),
                                          world.victory().type);
        game::HofRecord nr;
        game::hof_fill_scored(nr, hm, bonus, command_person_id(world, hg),
                              world.career_stamp());
        game::hof_fill_leader(nr, world, hg, session.start_leader(hg));
        // His clothes there too. Without a career id the number is the row's key (hof_insert) and stays.
        if (const std::uint32_t boss = world.designated_boss_index1(static_cast<std::size_t>(hg));
            nr.career != 0 && boss != 0 && boss <= world.entities().all().size())
            if (const std::uint32_t suit =
                    ui::book::menu_suit_seed(app_assets, world, world.entities().all()[boss - 1]))
                nr.seed = suit;
        nr.goals_count = goals_count(world, mp_in_play);   // EGG-02
        const int slot = game::hof_insert(hof, nr);
        if (slot >= 0) {
            hof_highlight = slot;
            session_hof_rank = slot;   // (+0x16D4)
            if (hof_write(hof))
                std::printf("[hof] week %u: scored %d (blocks %lld+%lld men "
                            "%lld+%lld wealth %lld+%lld crime %lld kills %d "
                            "bonus %d) -> slot %d\n",
                            world.week(), nr.score,
                            static_cast<long long>(hm.blocks),
                            static_cast<long long>(hm.base_blocks),
                            static_cast<long long>(hm.members),
                            static_cast<long long>(hm.base_members),
                            static_cast<long long>(hm.wealth),
                            static_cast<long long>(hm.base_wealth),
                            static_cast<long long>(hm.crime), nr.kills,
                            bonus, slot);
        }
    };
    // The week's and the game's end, for the Easter Eggs.
    const auto look_at_eggs = [&]() {
        egg_watch.look(settings, world, app_assets.hoods_table ? &*app_assets.hoods_table : nullptr, mp_in_play);
    };
    const auto look_for_eggs = [&]() {
        look_at_eggs();
        EggWatch::look_at_week(settings, world, mp_in_play);
        EggWatch::look_at_hall(settings, hof);
    };
    // Round-8 soak obs-2: the exit stamp is a SCOPE GUARD, not a
    // loop-tail line — a WM_CLOSE consumed inside a reel's pump loop (the
    // game-over reel especially) leaves run() through whatever path the
    // quit translation takes, and harnesses count clean exits by this
    // line. The guard fires on EVERY return from here on.
    struct ExitStamp {
        const int* frames;
        const core::World* w;
        ~ExitStamp() {
            std::printf(
                "[app] exited after %d frame(s); sim week %u, %llu ticks\n",
                *frames, w->week(),
                static_cast<unsigned long long>(w->sim_ticks()));
        }
    } exit_stamp{&frames, &world};

    // Sound events are observed by the SoundEventService inside the Playing
    // branch (order acks/arrivals, kills, arrests, racket flips, loops); the
    // player-issue click sites need no extra hook - the service sees the new
    // order kind on the same frame it is assigned.
    // Rolling frame-time telemetry (printed every 5 s; lag triage).
    double perf_accum = 0.0, perf_worst = 0.0, perf_sim = 0.0, perf_draw = 0.0;
    int perf_frames = 0;

    // R8: the session receives the leader as "F. Last" — the original (and
    // every scenario/save file) composes the first initial + second name
    // ("L. Hothouse"); the full nick form stays a menu/HoF surface. Face
    // bits + gang colour still have no session-side consumer (parity O7) —
    // staged with the core identity model. (Hoisted from the menu branch:
    // the deferred transitions run these from the at-black window of a
    // later frame, so they cannot be frame-locals.)
    auto leader_name = [&]() -> std::string {
        return leader_initial_name(menu_state.first, menu_state.last);
    };
    // Restart wrappers: what "PLAY THIS CITY
    // AGAIN" on the outcome screen re-boots — the session's own city,
    // fresh (retail 0x7045F0 re-runs 0x654C50 on the same level). Seeded
    // "new:<seed>" picks replay the same generated map; gocsave sessions
    // restart their UNDERLYING scene (not the save — retail restarts the
    // level, not the snapshot).
    std::string session_restart_pick;
    int new_city_wait = 0;         // Frames until 0x7045F0's route runs (the plate shows first)
    bool session_ending = false;   // The retail teardown 0x72C570 is entered once
    // The frame driver's sim step + its post-step feeds (game/
    // session_tick): the advance, the weekly rollover chain (stop-all, the
    // HoF re-score, the paper digest, the ledger bank, the rotating
    // autosave, the Weekly report + the interstitial / paper), the
    // sound-event observer and the telegram feed.
    SessionTick session_tick{app_ctx, snd, clip, msg_reader,
                             ui_cues, week_end, scene_name, auto_present_news,
                             [&]() { hof_score_write(); look_for_eggs(); },
                             clip_rebuild_roster};
    write_exit_autosave = [&]() { return session_tick.write_weekly_autosave(cam, zoom); };
    // Out of the match; the UI's verbs act on this PC's own city again.
    std::string mp_farewell;         // why, for the page the player lands on
    const auto mp_leave = [&] {
        session_tick.set_match(nullptr);
        mp_front.leave();
        mp_in_play = false;
    };
    // ---- ONE session-UI reset ---------------------------------------
    // Every session build replaces the timeline — a menu start (scenario /
    // generated city / native GOCS save), the cold menu Continue, F9 and the
    // book's LOAD plate once the scene was rebuilt, the autoplay boot — so
    // the transient UI bound to the old one dies with it, on EVERY path (the
    // five hand-kept lists had drifted apart). Retail builds the session's
    // presentation from scratch (Level_InitSession 0x72BA90 creates exactly
    // the street view, the clock and the book slot — no watch window, no
    // reader, no pending dialog survives a session build). The camera stays
    // each path's own. These trackers were frame-loop `static`s that
    // survived every session change:
    // (The case trackers — the chime's last-frame count, the "Police open a
    // case" -1-unprimed count — and the autosave streak ride the
    // SessionTick below.)
    double play_seconds = 0.0;   // --shot-after: in-game seconds this session
    bool auto_shot_done = false;
    bool legal_book_was_open = false;   // The book's rising edge
    auto reset_session_ui = [&]() {
        // The book's entity indices and the face cache go with
        // the old store (the Clipboard among them).
        ui::book::reset_session(clip);
        rooftop.legends.forget_kinds();
        city_plan.legends.forget_kinds();
        book_screen.map.legends.forget_kinds();
        // 0x5FC8F0 -> 0x74E8D0 then the book build's fill 0x751230 (the world's info counts
        // were filled at the load, World::snitch_fill_all).
        ui::book::diplomacy_begin(clip, world);
        legal_book_was_open = false;   // 0x5FD8A0 -> 0x6C9640: the loaded game's own list
        // The sound observer's snapshots are the old store's.
        snd.reset_session();
        // The window list is rebuilt with the session (0x72BA90).
        overlays.reset_order();
        // A session build restarts the command log.
        if (!cmd_log_path.empty()) {
            cmd_log.clear();
            cmd_log.start_hash = replay_state_hash(sim_world);
        }
        sel.active = false;
        chip.active = false;
        // The street window is rebuilt with the session.
        street.reset();   // B104
        quit_dialog.close();
        world_strip.state.title.clear();
        title_fc = title_fr = -1;
        // Armed orders / a glide in flight (transient UI).
        pick = PickIdle{};
        // The §1 drag payload + any pending book confirm (captured entity
        // indices of the replaced store).
        drag.clear();
        drag_latch.reset();
        book_confirm = BookConfirm{};
        // R5 obs-1: the Week-Ended interstitial.
        week_end.active = false;
        clock.shown = true;
        week_end.ok = false;
        // The telegram inbox + reader window (a fresh boot of the
        // same save starts empty; the world-side feed is transient too).
        inbox = Inbox{};
        // Watch windows bind by store index: on a rebuilt store they would
        // re-bind to whoever now sits there (and the geometry memo with
        // them).
        watch_wins.clear();
        watch_windows.tags.open = false;
        outcome_reel_played = false;
        hof_scored = false;
        egg_watch.forget();
        session_hof_rank = -1;
        // A career without a stamp rolls one (cmd+2084 GetTickCount
        // semantics); a v26 load carried the save's own stamp — keep it so
        // the resumed career keeps updating ITS HoF row.
        if (world.career_stamp() == 0)
            cmd.set_career_stamp({career_roll()});
        // Rebase the newspaper's week digest (core/sim/
        // news_digest.h). F1: the deaths baseline is reconstructed
        // from world state — never the -1 sentinel, which swallowed the
        // first week's death toll; a fresh corpse-id set.
        clip.news_auto = false;
        world.rebase_news_digest();
        // The case trackers prime on the new timeline (existing cases are
        // not "fresh"); --shot-after counts this session's play time.
        // The planning-off flow writes the weekly autosave at the rollover's begin
        // instant (the screen-less stand-in for the management exit).
        sim_world.set_begin_instant_hook(
            [&]() { (void)session_tick.write_weekly_autosave(cam, zoom); });
        play_seconds = 0.0;
        auto_shot_done = false;
        // The store was rebuilt: re-derive the book's cached roster rows
        // (the roster selection exists from frame 0 — armed orders + the
        // §5.5 ring read it).
        clip_rebuild_roster();
        ui::book::team_line_drop(clip);   // A new store, no commit
        ui::book::pay_clip_drop(clip);    // likewise
        clip.map_dirty = true;
    };
    // ---- every session build opens the street view at the HQ -------
    // Retail Level_InitSession 0x72BA90 builds a FRESH type-2 street view at
    // every session build (0x72C1E0: edx = 2 -> 0x407A54 -> ctor 0x706E30),
    // and the ctor seeds the scroll origin from the human gang command's HQ
    // tile (city+528 -> gang+0x2D0/0x2D2 + the sub-pixel bytes)
    // — a load (mode 4) runs the same build, so no saved viewpoint is ever
    // restored. The recode's QoL zoom returns to the default with the new
    // view. Fallback (no human HQ): the map-extent centre. The GOCS SaveView
    // is still written (format unchanged) — and no longer applied.
    auto park_camera_at_hq = [&]() {
        zoom = 1.0f;
        cam.set_zoom(zoom);
        cam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
        for (const core::GangDef& g : world.gangs())
            if (&g == local_gang_def(world) && g.hq_col >= 0) {
                // 0x706E30: map position = 96 * HQ cell + signed
                // offsets +0x2D4 and +0x2D5.
                float vx = 0.0f, vy = 0.0f;
                present::IsoView::cell_to_view(g.hq_col, g.hq_row, g.hq_sub_x, g.hq_sub_y, vx, vy);
                cam.set_focus(vx, vy);
                break;
            }
    };
    // Each successful GOCS entry point resets the UI, including Continue
    // and the in-session vault. Restore the book after that reset.
    auto resume_planning_book = [&]() {
        if (!world.planning_enabled() || !world.planning()) return;
        // A save restored INTO the parked phase resumes
        // on the planning book. While city+0x16E8 is set retail
        // shows only the interstitial, the paper or the book
        // Never the street; the book's begin-week
        // verb is the way out (0x738C50 clears the latch).
        clip.open = true;
        week_end.active = false;
        week_end.ok = false;
        clip_set_pages(BookLeft::Restore, BookRight::Restore);
        clip_rebuild_roster();
        ui::book::team_line_drop(clip);   // A new store, no commit
        ui::book::pay_clip_drop(clip);    // likewise
        clip.map_dirty = true;
    };
    // `restart` = an in-session restart / new city (0x7047D0 / 0x7045F0): the session start block
    // is applied as it stands, never re-read from the menu. So is its custom game;
    // `custom` is the one a start from the menu brings.
    auto start_scene = [&](const std::string& pick, bool restart = false,
                           Session::CustomGamePtr custom = nullptr) {
        // The world half (Session::start_pick — generated city /
        // native GOCS save / scenario dispatch + the F2 refusal detail).
        // G2B: the Change Details identity reaches a generated city's human
        // command whole (0x6CBE10's named arm), not only as the "F. Last" gang name.
        if (!restart) {
            core::CityGenParams::LeaderIdentity blob;
            blob.first = menu_state.first;
            blob.nick = menu_state.nick;
            blob.last = menu_state.last;
            blob.female = menu_state.gender != 0;
            blob.ethnic = menu_state.ethnic & 0xF;
            // V3: the blob's face word (a2 + 12), the identity's packed head
            // and parts (0x63A550, as the Hall of Fame record copies it).
            if (heads_cat && !heads_cat->heads().empty()) blob.face = menu.face_bits();
            session.set_leader_blob(blob);
        }
        // 0x65D200 keeps the colour of a loaded gang (+0x20) with its names: a restart has it, and not the menu's.
        const core::GangDef* played = restart ? local_gang_def(world) : nullptr;
        const int colour = played ? played->colour_index : menu_state.colour;
        Session::StartResult sr = session.start_pick(
            pick, menu_state.economy % 3, menu_state.opponents,
            leader_name(), restart ? session.custom_game() : custom, restart);
        // A loaded GOCS snapshot rebuilt the store: re-derive the book's
        // cached roster rows before anything reads them.
        if (sr.gsv_loaded) {
            clip_rebuild_roster();
            ui::book::team_line_drop(clip);   // A new store, no commit
            ui::book::pay_clip_drop(clip);    // likewise
            clip.map_dirty = true;
        }
        const bool started = sr.started;
        const bool gsv_loaded = sr.gsv_loaded;
        const std::string& load_fail_detail = sr.load_fail_detail;
        const std::string& restart_pick = sr.restart_pick;
        if (started) {
            // The session's two knobs (economy strength, opponents
            // AI) are settled by Session::start_pick for every pick. They
            // were set here from the menu after it, which gave a loaded save
            // the menu's current values instead of its own.
            // (MODES-2; reverses which read only 0x450F80): the
            // Change Details identity reaches gang 0's command after every scenario and
            // tutorial load and every restart - 0x72BA90 case 4 / 6 and 0x7047D0 L35 / L41 run
            // 0x669190 -> 0x669210 (Session::start_pick applies it). The colour is never
            // touched by 0x669210, so only a generated city takes the menu colour below.
            if (pick.rfind("new:", 0) == 0) {
                // The gang's name is 0x46C010's "F. Surname" of the command's strings,
                // built by the generator (0x6CC190 f.255); retail has no second writer here.
                // (SetHumanGangName stays in the command log for old replays.)
                // R8: the Change Details gang colour reaches the
                // session too (GangDef::colour_index - the swatch
                // consumers land with R7's flag pairs; the FACE
                // bits stay staged with the core identity model).
                cmd.set_gang_colour({colour});
            }
            // (retail 0x72BA90 -> 0x706E30): the new session's street
            // view opens at the human HQ — fresh starts AND loads (the
            // gocsave branch's saved viewpoint is no longer restored).
            park_camera_at_hq();
            reset_session_ui();
            session_restart_pick = restart_pick;   // Play-again target
            state = AppState::Playing;
            session_ending = false;
            cmd.set_paused({false});
            // R1 (Level_InitSession 0x72BA90): every fresh retail
            // session starts PARKED — the session build sets the
            // week-complete latch (city[1466]=1, the sim thread parks on
            // it) and creates the management screen over the world view, so
            // play begins in the pre-week PLANNING stage with the book
            // open; the sim only runs after the explicit "Begin the Working
            // Week?" confirm. Loads restore their own serialized phase
            // instead (GOCS v12 — a mid-week save resumes mid-week, the
            // certified F5/F9 contract).
            if (world.planning_enabled() && !gsv_loaded &&
                pick.rfind("save:", 0) != 0) {
                cmd.enter_planning();
                clip.open = true;
                week_end.active = false;
                week_end.ok = false;
                clip_set_pages(BookLeft::Restore, BookRight::Restore);
                clip_rebuild_roster();
                ui::book::team_line_drop(clip);   // A new store, no commit
                ui::book::pay_clip_drop(clip);    // likewise
                clip.map_dirty = true;
                // (GOG ReadMe §IV): the Organizer's
                // first screen is the NEWSPAPER — "when you first see it,
                // it will be on the Newspaper". Presented auto-style: a
                // click folds it into the planning book (the
                // planning dismiss branch).
                clip.news = true;
                clip.news_auto = true;
                clip.news_week = world.week();
                clip.news_tab = 0;
            } else {
                resume_planning_book();
            }
            std::printf("[menu] PLAY -> %s\n", pick.c_str());
            echo_sim_config("menu");
        }
        if (!started) {
            // The save's scene was rebuilt and its snapshot then
            // refused (Session::start_save). The world behind the menu is a
            // fresh scene nobody asked for: the session that was live is
            // gone, and so are its UI state and its restart target. Continue
            // resumed that scene with the old session's book.
            if (sr.rebuilt) {
                reset_session_ui();
                session_restart_pick.clear();
            }
            // Retail has no failure message for a load / generate that fails. 0x72BA90 mode 3
            // (@0x72C014-@0x72C0B6) frees the session and returns 0; state 6 (0x72AC00 -> 0x634B20 case 4
            // -> 0x635480 with a1 = 0) rebuilds the MAIN page and plays UI sound 10 (the click). So: the
            // Main page, one Click, no plate; the reason (load_fail_detail) stays in the log (session.cpp
            // prints it). Kept: DL1's data-table banner (user wording; retail also raises a MessageBox
            // there, 0x5330C0 0x450F80 not ported, see the hand-back).
            if (load_fail_detail.empty() && !sr.data_fail_file.empty()) {
                menu_state.status = data_fail_banner(sr.data_fail_file, run_log_active());
                menu_state.status_t = 4.0;
            }
            menu.return_to_main();
            ui_cues.play(ui::UiCue::Click);
        }
    };

    // The game -> menu teardown (the ESC ladder's session layer:
    // also the Game Options Quit Game verb 0x704530 and the book's Ctrl+Q
    // chord 420). Game -> menu is the retail teardown-to-shell
    // fade-out at step 5 (0x72D4E0 / 0x72C570 family). The sim freezes NOW
    // — the retail blocking loop froze everything the instant the fade
    // began — and the city keeps rendering under the ramp; the menu swap
    // runs at black, then the page fades in at step 5 (0x63BD00).
    // The Game Options Test.wav loop (Sound\Test.wav, loaded on
    // first use; the loop-voice handle while live).
    platform::SoundBuffer test_wav;
    bool test_wav_tried = false;
    int test_handle = -1;
    std::optional<MenuPage> session_end_page;   // The page the teardown lands on
    // Every quit ENDS the session (0x5A8D40 / 0x5E4500 state 7 set the latch city+0x16D0,
    // the pump goes 10 -> 11 -> 0x72C570 which deletes the clock, the city and the sim thread,
    // then 6 -> 0x72AC00 -> the shell 0x634B20, whose entry rescans the saves). There is no warm
    // pause menu: Continue reloads the slot-12 file. At black: pick the landing page, drop the
    // session's UI and restart pick, rescan Continue.
    auto enter_menu_at_black = [&] {
        state = AppState::Menu;
        transitions.forget_input();
        menu_state.page = MenuPage::Main;   // keep name/options
        if (mp_in_play) mp_leave();         // the match was played to its end
        // A session ended by the retail teardown 0x72C570 (a tutorial's
        // week-1/2 rollover, outcome 1 / sub-code 6; "Start a new City" inside a described
        // session, 0x7045F0) re-enters the menu on the Tutorials (0x639D00) or the
        // Scenarios (0x638550) page, no cutscene, no Hall of Fame write.
        if (session_end_page) {
            book_confirm = BookConfirm{};   // the please-wait plate stayed up until the fade
            menu_state.page = *session_end_page;
            session_end_page.reset();
        }
        // (0x65FA00 @0x660794): a latched outcome sets
        // the shell page city+0x16D1 from the session's HoF slot -
        // 2 (Hall Of Fame1) for slots 0..2, 3 (Hall Of Fame2) for
        // 3+, untouched (0, the main menu) when the player never
        // ranked; 0x72C570 hands it to 0x634B20, whose pages 2/3
        // keep the red newest-row highlight.
        else if (world.outcome() != core::Outcome::None &&
                 world.outcome() != core::Outcome::Aborted) {
            const int sub = game::outcome_menu_subcode(session_hof_rank);
            if (sub == 2 || sub == 3) {
                menu_state.page = MenuPage::HallOfFame;
                menu_state.hof_page = sub == 2 ? 0 : 1;
            }
        }
        if (secret_in_the_news(settings)) {
            menu_state.after_extra = menu_state.page;
            menu_state.page = MenuPage::Extra;
        }
        menu_state.sel = -1;
        menu_state.scroll = 0;
        menu_state.focus_id = 0;
        // The session is gone (0x72C570): its UI state, its restart target, the HoF /
        // reel latches; the menu entry rescans Continue (0x634B20 @0x634D7C).
        session_restart_pick.clear();
        reset_session_ui();   // (also clears hof_scored / outcome_reel_played)
        catalog.rescan_load_slots();   // 0x634B20 @0x634D7C: the slot scan (Continue's slot 12 too)
        cmd.set_paused({true});
        if (!mp_farewell.empty()) {
            menu_state.status = std::exchange(mp_farewell, {});
            menu_state.status_t = 10.0;
        }
        std::printf("[menu] session ended -> menu\n");
    };
    // The Loading / Prison backdrop (0x62F890 chooser; 0x62C4D0 bind,
    // 0x62C960 blit). Evaluated once at the bind, painted over the page frame
    // at the present tail while up.

    const std::optional<assets::Bmp8>* backdrop_art = nullptr;
    bool backdrop_up = false;
    auto raise_backdrop = [&]() {
        backdrop_art = &app_assets.backdrop_bmp[ui::backdrop_slot(
            ui::backdrop_rung(fb.w, fb.h), ui::backdrop_command_held(world))];
        backdrop_up = true;
    };
    auto go_to_menu = [&](int fade_step = 5) {
        // The view's reset runs on the way out (0x703A20 stops the test
        // stream); the menu frame never services the vault.
        if (test_handle >= 0) {
            audio.loop_stop(test_handle);
            test_handle = -1;
        }
        clip.opt.test = false;
        if (mp_in_play) mp_leave();   // first: the pause is this PC's own
        cmd.set_paused({true});
        // (0x72C570): the exit fade-out (10 from the
        // quit dialog, 5 from the book's quit), then the backdrop fades up
        // from black (step 7), then the step-5 fade-out and the menu (the
        // session teardown at black, enter_menu_at_black).
        transitions.begin(fade_step, FadeSite{true, false, false}, [&] {
            raise_backdrop();
            transitions.begin_in(7, 0, FadeSite{true, false, false});
            transitions.after_in([&] {
                transitions.begin(5, FadeSite{true, false, false}, [&] {
                    backdrop_up = false;
                    enter_menu_at_black();
                });
            });
        });
    };
    // The retail session end (0x72C570 with outcome 1: the step-5 fade, no
    // reel, no Hall of Fame write) - the session is over (Continue offers nothing), and the menu
    // opens on `page`. Runs once per session.
    auto end_session_to_menu = [&](MenuPage page) {
        if (session_ending) return;
        session_ending = true;
        session_end_page = page;
        std::printf("[session] ended -> menu page %d (outcome %d, tutorial %d)\n",
                    static_cast<int>(page), static_cast<int>(world.outcome_for(world.local_gang())),
                    world.tutorial() ? 1 : 0);
        go_to_menu(5);
    };
    // Yes (0x5A8D40: +0x16D0 and a step-10 fade): the session ends.
    // In a match he is asked what leaving shall mean; true = asked.
    const auto mp_ask_leave = [&] {
        if (!mp_in_play || !mp_front.match()) return false;
        if (mp_leave_box.missing()) return true;   // it has an entry for leaving, too
        mp_leave_box.open(mp_front.match()->host(), world.seat_out(world.local_gang()));
        return true;
    };
    const auto mp_not_here = [&] {
        if (!mp_in_play) return false;
        manual_plate = "Not available in a multiplayer game.";
        manual_plate_t = 4.0;
        return true;
    };
    quit_dialog.on_yes = [&] {
        if (!mp_ask_leave()) go_to_menu(10);
    };
    // ---- the Game Options view's services ------------
    // (game/ui/book/saveload_page.h): the slot write carries the street
    // camera's view; LOAD runs the in-session reload and, once
    // the scene was rebuilt, the session-UI reset + the HQ
    // park. The mixer volumes / mutes apply live to the device (the OS
    // mixer stand-in; MIXER_* written at shutdown); the CD
    // panel drives the jukebox (its seven keys written on every click);
    // the Test SFX button loops Sound\Test.wav on the SFX line.
    book_screen.saveload.set_hooks(ui::book::SaveLoadHooks{
        [&](const std::string& path) {
            if (mp_not_here()) return false;
            // No exception out of the Save plate.
            if (!ui::book::ensure_slot_dir(path)) return false;
            core::SaveView sv{cam.x(), cam.y(), zoom, true};
            return core::save_world_state(world, scene_name, path, &sv);
        },
        [&](const std::string& path, bool* rebuilt) {
            if (mp_not_here()) return false;
            core::SaveView sv;
            std::string city;
            std::uint32_t week = 0;
            if (!core::peek_save_state(path, &city, &week) || city == scene_name)
                return reload_session_from_save(path, sv, rebuilt);
            // SAVE-02: 0x703BC0 -> 0x657D90 takes a game of any city, the file's in place of the one that is up.
            const Session::StartResult r =
                session.start_save(path, menu_state.economy % 3, menu_state.opponents, leader_name());
            if (rebuilt) *rebuilt = r.started || r.rebuilt;
            if (r.started || r.rebuilt) session_restart_pick = r.restart_pick;
            return r.started;
        },
        [&]() {
            reset_session_ui();
            park_camera_at_hq();
            resume_planning_book();
        },
        // The vault's bottom curl is the same widget 400 while
        // planning (retail: every view's dispatcher requests the week).
        [&]() { open_begin_week_confirm(); },
        // 0x7049D0 -> 0x4BB020 (WaveOut = SFX) / 0x4BAEB0 (CD = music).
        [&](int sfx, int cd) {
            audio.set_sfx_volume(static_cast<float>(sfx) / 255.0f);
            audio.set_music_volume(static_cast<float>(cd) / 255.0f);
        },
        // 0x4BB310 (WaveOut + Synth) / 0x4BB190 (the CD line).
        [&](bool sfx, bool cd) {
            audio.set_sfx_muted(sfx);
            audio.set_music_muted(cd);
        },
        [&](CdPanel& ui) { soundtrack.open_panel(ui); },
        [&](CdPanel& ui) { soundtrack.apply_panel(ui, settings); },
        [&](CdPanel& ui) { soundtrack.frame_panel(ui); },
        // SoundStream_open(Sound\Test.wav, flags
        // 0x17 = freq/pan/volume + 0x10 LOOP; 22050 Hz, pan 0, 0 dB) — a
        // looping voice at gains 1,1 under the live SFX volume + mute
        // (loop_start refuses while SP_SOUND is off, like the one-shots).
        [&]() {
            if (!test_wav_tried) {
                test_wav_tried = true;
                if (auto tp = vfs.resolve("Sound/Test.wav"))
                    test_wav = platform::load_wav_sound(*tp);
            }
            if (!test_wav.valid()) return false;
            test_handle = audio.loop_start(test_wav, 1.0f, 1.0f);
            return test_handle >= 0;
        },
        // SoundStream_close 0x730CB0.
        [&]() {
            audio.loop_stop(test_handle);
            test_handle = -1;
        },
        // 106 Quit Game (0x704530, SP): the exit state 4 -> the menu.
        [&]() {
            if (!mp_ask_leave()) go_to_menu();
        },
        // 107 Start a new City (0x704570 -> mode 9 -> 0x7045F0): a fresh
        // map on the current settings.
        [&]() {
            // 0x704570 raises the style-9003 plate ("Generating new city. Please
            // wait.....": text, no button) and sets mode 9; the route (0x7045F0, mode 10) runs on
            // the NEXT frame - see new_city_wait below.
            if (mp_not_here()) return;
            std::printf("[options] new city -> please-wait plate\n");
            book_confirm = BookConfirm{};
            book_confirm.active = true;
            book_confirm.text = "Generating new city. Please wait.....";
            book_confirm.buttons = 9003;
            new_city_wait = 2;
        },
        // 108 Restart this City (0x704750 -> mode 7 -> 0x7047D0): the
        // session's own city again (the stored start snapshot: the same
        // layout; seeded new:<seed> picks replay the same map).
        [&]() {
            if (mp_not_here() || session_restart_pick.empty()) return;
            std::printf("[options] restart city -> %s\n",
                        session_restart_pick.c_str());
            transitions.begin(10,
                              [&] { start_scene(session_restart_pick, true); });
        }});

    // ---- the menu's app-level actions (MenuHooks) ------------------
    // Each runs where the inline click chain ran it: inside the menu's
    // fade (at black) for resume / Continue / start / quit / the credits.
    // Continue: the slot-12 file ("Week n.012", the odd-week autosave) only - no
    // newest-by-mtime, no original-save fallback (0x63C147-0x63C175); a failed load says so
    // on the page.
    menu.hooks.continue_cold = [&]() {
        bool resumed = false;
        std::string cont_fail_detail;   // F2 diagnosis
        const std::string& apath = catalog.continue_target;
        std::string ascene;
        std::uint32_t aweek = 0;
        std::uint32_t agw = 0, agh = 0;
        if (!apath.empty() &&
            core::peek_save_state(apath, &ascene, &aweek, &agw,
                                  &agh)) {
            // F3 / F4: the file load is Session::start_save, the one
            // the menu's "gocsave:" pick takes: the gates that need no world
            // run before the scene is rebuilt, a generated city regenerates
            // from the save's own inputs, and the session's knobs are the
            // save's (an older file takes the menu's, as before).
            const Session::StartResult cr = session.start_save(
                apath, menu_state.economy % 3, menu_state.opponents,
                leader_name());
            if (cr.started) {
                park_camera_at_hq();
                reset_session_ui();
                // The outcome screen's "play this city again" and
                // the Game Options Restart need their target on this path
                // too (it was only ever set by start_scene).
                session_restart_pick = restart_pick_for_scene(ascene);
                state = AppState::Playing;
                session_ending = false;   // the last game may have ended in this program run
                cmd.set_paused({false});
                resume_planning_book();
                std::printf("[menu] CONTINUE -> %s week %u (%s)\n",
                            ascene.c_str(), aweek, apath.c_str());
                echo_sim_config("continue");
                resumed = true;
            } else if (cr.rebuilt && world.grid() && agw != 0 &&
                       (agw != world.grid()->width() ||
                        agh != world.grid()->height())) {
                // F2: the fixed 40x32 citygen can never rebuild a
                // --map-w/--map-h session's world — name the refusal.
                cont_fail_detail = "SAVE IS A " + std::to_string(agw) + "x" +
                                   std::to_string(agh) +
                                   " CITY (CLI MAP-SIZE SESSION)";
                std::printf("[menu] CONTINUE REFUSED <- %s | %s\n",
                            apath.c_str(), cont_fail_detail.c_str());
            }
        }
        if (!resumed && state == AppState::Menu) {
            // Every Continue source fell through - retail returns to the main page in silence
            // (0x72BA90 mode 3 Block == 0 -> state 6 -> 0x635480: the click, no message). The reason
            // goes to the log only. (the install-save fallback this once yielded to is
            // gone - Continue has no other source - so the return is unconditional.)
            menu.return_to_main();
            ui_cues.play(ui::UiCue::Click);
        }
    };
    menu.hooks.start = [&](const std::string& pick) { start_scene(pick); };
    menu.hooks.start_custom = [&](const std::string& pick, Session::CustomGamePtr custom) {
        start_scene(pick, false, std::move(custom));
    };
    if (manual_opener.live())
        menu.hooks.open_folder = [](const std::filesystem::path& folder) {
            std::string error;
            return platform::open_file_url(manual_file_url(folder), error);
        };
    if (update_check_allowed(cfg)) menu.hooks.open_page = &platform::open_url;   // a person is playing, not a script
    // The quit-confirm Yes: the loop exits at black (retail 0x5A8D40 Yes).
    menu.hooks.quit = [&]() { running = false; };
    // The ICS sprite-check MessageBoxA (0x635480 @0x6358D3).
    menu.hooks.message_box = [&](const std::string& title,
                                 const std::string& text) {
        window.show_message_box(title, text);
    };
    if (!cfg.autoplay) menu.ics_check();   // boot build of page 1
    menu.hooks.play_video = [&](const std::string& rel) {
        return play_video(rel);
    };
    // HoF Clear: rewrite the DefaultHST seeds + reload (0x63C090 pages 2/3
    // Yes path -> 0x646FA0).
    menu.hooks.hof_clear = [&]() {
        auto d = hof_defaults();
        if (d.empty() || !hof_write(d)) return false;
        hof = hof_load();
        hof_highlight = -1;
        return true;
    };

    // The autoplay boot is a session build too (it had kept only the
    // roster rebuild — no news baselines, so its first paper swallowed week
    // 1's death toll behind the -1 sentinel).
    if (cfg.autoplay) reset_session_ui();
    // Boot reels: the EIDOS sting then the intro (both skippable
    // ReelPlayer::play_boot_sequence). A window-close during one = quit.
    if (videos_enabled && !cfg.autoplay && !reels.play_boot_sequence())
        running = false;
    // The first presented page always fades in from black. Frontend:
    // retail MainMenu_Init blanks the palette (0x634B20 -> 0x5CFF80) and the
    // page build arms the step-5 fade-in (0x63BD00 +0x11CC). Autoplay boots
    // land in the CITY: the retail view entry fades in game.pal at step 7
    // two frames after the first in-game frame (0x46FAD0 +0x3AD8 counter ->
    // 0x62CB30). Re-stamp the frame clock: the boot reels above can hold
    // the loop for minutes, and that spike must not complete the ramp (or
    // feed the sim accumulator) on frame 1.
    if (state == AppState::Playing)
        transitions.begin_in(7, 2);
    else
        transitions.begin_in(5, 0);
    last = std::chrono::steady_clock::now();

    // --qa-script (QA-only): synthetic input on the real frame loop.
    // game/qa_script owns the op grammar (its header carries the per-op
    // notes), the parser and the one-step-per-frame executor; the app
    // supplies the hooks below — the view pick, the book's popup unit and
    // city-map projection, and SimCommands for the QA sim verbs.
    QaScript qa;
    if (!cfg.qa_script.empty()) qa.load(cfg.qa_script);
    QaHooks qa_hooks;
    qa_hooks.pick_cell = [&](float px, float py, int& fc, int& fr) {
        return pick_cell(px, py, fb, cam, fc, fr);
    };
    qa_hooks.popup_unit = [&]() {
        return wq.popup_unit(clip.roster, clip.roster_sel);
    };
    // clickmap FC FR: the exact inverse of the map-click handler's
    // screen_to_cell (the projected page position of the fine cell on the
    // book's right-page city map).
    qa_hooks.book_map_point = [&](int tc, int tr, float& x,
                                  float& y) -> bool {
        if (!(clip.open &&
              (clip.right_mode == BookRight::Map ||
               clip.left_mode == BookLeft::Map) &&
              clip.map_scale > 0.0f))
            return false;
        const PageSpace mps = page_space(fb.w, fb.h);
        const ui::WidgetRect qmr = ui::book::book_map_wrect(clip, mps);
        const ui::BookMapProj pj =
            ui::book::book_map_proj(clip, mps, world.grid());
        x = static_cast<float>(qmr.x) + pj.px_x(ui::book_cell_world(tc));
        y = static_cast<float>(qmr.y) + pj.px_y(ui::book_cell_world(tr));
        return true;
    };
    qa_hooks.cmd = &app_ctx.cmd;
    // (The book's right-tap latch rides the BookScreen.)

    // The pad's focus ring over the widget lists (game/ui/
    // focus_ring.h): d-pad presses walk the up screen's focusable widgets
    // and the virtual cursor jumps onto the focused one (South presses it
    // through the normal click path). Inert without a pad: the ring only
    // wakes on a d-pad press and the mouse moving drops it.
    ui::FocusRing focus_ring;
    float focus_mx = -1.0f, focus_my = -1.0f;   // where the ring put the cursor
    const auto pad_focus = [&](const ui::WidgetList& wl,
                               platform::InputFrame& fin) {
        if (focus_ring.active() && (std::fabs(fin.mouse_x - focus_mx) > 2.0f ||
                                    std::fabs(fin.mouse_y - focus_my) > 2.0f))
            focus_ring.drop();   // the mouse took over
        focus_ring.refresh(wl);
        for (const platform::PadButton b : fin.pad) {
            int dx = 0, dy = 0;
            if (b == platform::PadButton::DpadUp) dy = -1;
            else if (b == platform::PadButton::DpadDown) dy = 1;
            else if (b == platform::PadButton::DpadLeft) dx = -1;
            else if (b == platform::PadButton::DpadRight) dx = 1;
            else continue;
            focus_ring.step(wl, dx, dy, fin.mouse_x, fin.mouse_y);
        }
        if (!focus_ring.active()) return;
        if (focus_ring.cx() != focus_mx || focus_ring.cy() != focus_my)
            window.warp_cursor(focus_ring.cx(), focus_ring.cy());
        focus_mx = fin.mouse_x = focus_ring.cx();
        focus_my = fin.mouse_y = focus_ring.cy();
    };
    // (0x69F8E0 / 0x72DD90 / 0x72D4E0 / 0x72DE40): the shell's
    // minimize pause. A session that was live at the minimize resumes its
    // audio on the restore and re-fades; the front end just redraws.
    bool shell_minimized = false;
    bool minimized_with_session = false;
    bool alt_f4_fading = false;

    // ---- the multiplayer game's part of a frame ------------------------------------------
    const auto mp_now = [] {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    };
    mp_front.set_wait_step([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return mp_now();
    });
    std::optional<mp::MatchSetup> mp_setup;   // the city to open
    int mp_setup_frames = 0;
    bool mp_planning = false, mp_close_book = false, mp_out_told = false;
    bool mp_wait_asked = false, mp_was_away = false;
    // At black, on every PC once all have the same city: the first planning window, on the paper.
    const auto mp_enter_play = [&] {
        if (!mp_front.match()) return;        // it ended during the fade; the menu says why
        state = AppState::Playing;
        session_ending = false;
        mp_in_play = true;
        mp_planning = world.planning();
        mp_close_book = mp_out_told = mp_wait_box = false;
        mp_chat.reset();
        mp_leave_box.close();
        mp_strip = {};
        mp_warnings = {};
        mp_wait_asked = false;
        if (!world.planning()) {              // back in a running week: the street
            clip.open = false;
            std::printf("[mp] back in the match: gang %d\n", world.local_gang());
            return;
        }
        clip.open = true;
        clip_set_pages(BookLeft::Restore, BookRight::Restore);
        clip_rebuild_roster();
        ui::book::team_line_drop(clip);
        ui::book::pay_clip_drop(clip);
        clip.map_dirty = true;
        clip.news = true;
        clip.news_auto = true;
        clip.news_week = world.week();
        clip.news_tab = 0;
        std::printf("[mp] match started: gang %d\n", world.local_gang());
    };
    // The city of the setup, or the host's in its place; every PC's is compared before play.
    const auto mp_build = [&](mp::MpGame& g, const mp::MatchSetup& s) {
        std::string why;
        const bool ok = session.start_match(s, g.seat(), why, g.city_copy());
        reset_session_ui();                   // may touch the world: before it is compared
        session_restart_pick.clear();
        if (ok) {
            g.city_built(sim_world, cmd, scene_name);
        } else {
            cmd.set_paused({true});
            std::printf("[mp] city failed: %s\n", why.c_str());
            g.city_failed(why);
        }
        last = std::chrono::steady_clock::now();
        return ok;
    };
    int mp_fetch_frames = 0;
    const auto mp_frame = [&] {
        using Phase = mp::MpGame::Phase;
        mp_front.update(mp_now());
        mp::Match* m = mp_front.match();
        session_tick.set_match(m);
        std::string notice = ui::plate_lines(mp_front.take_notice());
        if (state == AppState::Menu) {
            if (!notice.empty()) {
                menu_state.status = notice;
                menu_state.status_t = 8.0;
            }
            mp::MpGame* g = mp_front.game();
            if (g)
                if (auto s = g->take_setup()) {
                    mp_setup = std::move(s);
                    mp_setup_frames = 0;
                }
            if (mp_setup && mp_front.phase() != Phase::building) mp_setup.reset();
            // Two frames later, so the page has shown that the city is being opened.
            if (mp_setup && ++mp_setup_frames > 2) {
                if (mp_build(*g, *mp_setup)) park_camera_at_hq();
                mp_setup.reset();
            }
            if (mp_front.phase() == Phase::playing && !transitions.active()) transitions.begin(10, mp_enter_play);
            return;
        }
        if (!mp_in_play || session_ending) return;
        // The host's city takes the place of this PC's, two frames after the strip
        // has said so. The match stands still from its announcement to the host's Go.
        if (mp::MpGame* g = mp_front.game(); g && g->setup_waiting() && ++mp_fetch_frames > 2) {
            mp_fetch_frames = 0;
            if (const auto s = g->take_setup()) (void)mp_build(*g, *s);
            m = mp_front.match();
            session_tick.set_match(m);
        }
        if (mp_front.phase() != Phase::playing) {
            mp_was_away = true;
        } else if (mp_was_away) {
            mp_was_away = false;
            mp_enter_play();
        }
        const auto plate = [&](const std::string& t, double seconds) {
            manual_plate = ui::plate_lines(t);
            manual_plate_t = seconds;
        };
        if (!m && mp_front.phase() == Phase::building) {
            // B43: the host's city did not open here. He has been told and sends it again, a few times.
            if (!notice.empty()) plate(notice, 6.0);
            mp_strip = ui::missing_strip(*mp_front.game(), mp_names);
            return;
        }
        if (!m || !m->stopped().empty()) {
            if (world.outcome() != core::Outcome::None) return;   // over anyway
            mp_farewell = m ? ui::plate_lines(m->stopped()) : notice.empty() ? "The multiplayer game has ended." : notice;
            std::printf("[mp] ended: %s\n", mp_farewell.c_str());
            mp_leave();
            end_session_to_menu(MenuPage::Multiplayer);
            return;
        }
        if (!notice.empty()) plate(notice, 6.0);
        for (const mp::Match::Result& r : m->take_results())
            if (!r.result.ok) ui_cues.play(ui::UiCue::Invalid);
        const auto& seats = mp_front.game()->lobby().seats;
        for (std::size_t s = 0; s < seats.size() && s < mp_names.size(); ++s) mp_names[s] = seats[s].name;
        const auto names = [&](std::uint8_t mask) { return ui::seat_names(mp_names, mask); };
        for (const mp::ChatLine& l : mp_front.game()->take_chat()) {
            mp_chat.add(l, mp_names, m->seat());
            if (l.from != m->seat()) ui_cues.play(ui::UiCue::Message);
        }
        mp_strip = ui::missing_strip(*mp_front.game(), mp_names);
        if (mp_strip.lines.empty()) mp_strip = ui::match_strip(*m, world, mp_names);
        if (!mp_front.game()->may_go_on()) {
            mp_wait_asked = false;
            if (mp_leave_box.missing()) mp_leave_box.close();   // he is back, or another has his own two minutes
        } else if (!mp_wait_asked) {
            mp_wait_asked = true;
            mp_leave_box.open_missing(names(mp_front.game()->missing().lost));
        }
        const auto left = m->planning_left();
        if (const std::string warn = mp_warnings.update(world.week(), left.has_value() && !m->planning_held(), left.value_or(0));
            !warn.empty()) {
            plate(warn, 4.0);
            ui_cues.play(ui::UiCue::Message);
        }
        if (m->waiting_for() != 0 && mp_front.phase() == Phase::playing && !mp_front.game()->missing().lost &&
            !mp_front.game()->missing().copying)
            plate(m->host() ? "Waiting for " + names(m->waiting_for()) + "." : "Waiting for the host.", 0.3);
        if (!mp_out_told && world.seat_out(world.local_gang())) {
            mp_out_told = true;
            plate("Your gang is beaten.\nYou can watch the others play, or quit.", 12.0);
        }
        // The week begins for everybody at once, whatever this player was looking at.
        if (mp_planning && !world.planning()) mp_close_book = true;
        mp_planning = world.planning();
        // Everybody gave up while planning: the ending is shown over the street.
        if (clip.open && world.outcome() != core::Outcome::None) mp_close_book = true;
        if (mp_close_book && !transitions.active()) {
            mp_close_book = mp_wait_box = false;
            week_end.active = false;
            week_end.ok = false;
            clock.shown = true;
            if (clip.open)
                transitions.begin(10, FadeSite{true, false, false}, [&] {
                    book_confirm = BookConfirm{};
                    ui::book::drop_job_card(clip);
                    close_clipboard_home();
                });
        }
        if (mp_wait_box && !book_confirm.active) mp_wait_box = false;
        if (mp_wait_box) {
            const auto slow = static_cast<std::uint8_t>(m->still_planning() & ~(1u << m->seat()));
            book_confirm.text = slow == 0 ? "The week is about to begin."
                                          : "Waiting for " + names(slow) + ".\nPress OK to go on planning.";
        }
    };

    const auto draw_mp_panels = [&] {
        if (!mp_in_play || session_ending || !ui_font) return;
        ui::draw_match_strip(fb, *ui_font, mp_strip);
        mp_chat.draw(fb, *ui_font, mp_names);
        mp_leave_box.draw(fb, *ui_font);
    };

    while (running) {
        platform::InputFrame in;
        running = window.pump(in);   // pump() stamps the stall watchdog
        if (!running) break;
        // P1: WM_SIZE SIZE_MINIMIZED -> 0x72DD90 L25 -> 0x4BB7A0 writes the four MIXER_*
        // keys from the live mixer (the only writer; a change never followed by a minimize is lost).
        if (in.minimized)
            persist_mixer_keys(settings, MixerKeys{clip.opt.sfx_vol, clip.opt.cd_vol,
                                                   clip.opt.sfx_mute, clip.opt.cd_mute});
        if (in.minimized_edge && !shell_minimized) {
            shell_minimized = true;
            minimized_with_session = state == AppState::Playing;
            if (minimized_with_session) {
                audio.set_suspended(true);        // 0x732F50
                audio.set_music_paused(true);     // 0x5151F0 (the CD pause)
                window.set_cursor_visible(true);  // 0x72DE90: the OS arrow
            }
        }
        if (in.restored_edge && shell_minimized) {
            shell_minimized = false;
            // 0x72D4E0: no ticks catch up for the absence (retail ticks at
            // most once per 30 ms, 0x729EB0).
            last = std::chrono::steady_clock::now();
            if (minimized_with_session) {
                audio.set_suspended(false);       // 0x7329B0
                audio.set_music_paused(false);    // 0x515240
                // 0x5D0030 step 5, then the view's own fade-in.
                // NOT PORTED: the Video\City<res>.smk x21 frame replay
                // (the City smk loader is a recorded compromise).
                transitions.begin(5, [] {});
            }
            minimized_with_session = false;
        }
        if (shell_minimized) {
            // The others play on, so a match does too, without a picture.
            if (mp_front.phase() != mp::MpGame::Phase::idle) {
                const auto t = std::chrono::steady_clock::now();
                const double d = std::chrono::duration<double>(t - last).count();
                last = t;
                mp_frame();
                if (state == AppState::Menu && mp_front.phase() == mp::MpGame::Phase::playing && transitions.active())
                    if (const auto swap = transitions.skip()) swap();   // into the match, which has begun
                if (state == AppState::Playing) {
                    session_tick.rollover(session_tick.step(d, perf_sim, true));
                    session_tick.sound_feed(cam, fb, d);
                    session_tick.telegram_feed();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            // No sim tick, no compose, no present while minimized.
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        // Alt+F4 (0x69F1E0 -> 0x72CAB0): fade step 5, then quit.
        // Input is eaten by the fade (0x5D0030 blocked the pump). No autosave.
        if (in.alt_f4 && !alt_f4_fading) {
            alt_f4_fading = true;
            transitions.begin(5, [&] { running = false; });
        }
        // Alt+Tab / Alt+Esc key-up guard (0x72DE40): fullscreen only.
        if (in.alt_tab_up && win_mode_fs && !transitions.active())
            transitions.begin(5, [] {});
        // Busy watch: the watchdog swapped the OS cursor during
        // a stall; re-assert the app's slot once frames resume (the platform
        // select is change-only and would never repaint on its own).
        if (stall_watchdog.take_override_note()) window.reassert_cursor();

        // QA script step (one per frame). Menu frames execute steps too so a
        // NON-autoplay session can be driven end-to-end (the interactive
        // spot-check needs the player-flow paper, which only exists outside
        // --autoplay); autoplay scripts never see the menu, so the old
        // Playing-only gating is unchanged for them.
        if (qa.pending()) {
            QaScript::Frame qf{in, cam, fb.w, fb.h, world, running};
            qa.step(qf, qa_hooks);
        }
        // The scripted cursor persists across frames so hover states hold
        // through waits/shots; a scripted "down" keeps the button held
        // (drag latch feed) until the "up" step releases it.
        qa.apply_latches(in);

        // Alt+Enter window-mode toggle (real key or scripted "key altenter",
        // so it sits after the QA step feed). Handled BEFORE the fade
        // input-eat: the toggle is window chrome (the window-chrome class of key
        // that stays live through modal presentation states), and applying
        // it mid-fade is safe — the ramp keeps compositing per-frame and
        // the framebuffer re-sizes to the new client right below, so no
        // black frame can stick. Menu and game share this one site.
        if (in.fullscreen_toggle) apply_window_mode(!win_mode_fs);

        // In a match the chat has F9..F12 and Tab, and all typing while a line is written.
        if (mp_in_play && state == AppState::Playing && mp_front.match()) {
            mp::Match& m = *mp_front.match();
            const ui::LeaveBox::Choice c = mp_leave_box.input(in, fb.w, fb.h);
            if (c == ui::LeaveBox::Choice::leave) go_to_menu(10);
            else if (c == ui::LeaveBox::Choice::give_up) m.surrender();
            else if (c == ui::LeaveBox::Choice::go_on) mp_front.game()->go_on();
            else if (c == ui::LeaveBox::Choice::wait) mp_front.game()->wait_longer();
            if (mp_in_play) {
                const std::string line =
                    mp_chat.input(in, static_cast<std::uint8_t>(m.week_status().playing & ~(1u << m.seat())));
                if (!line.empty())
                    mp_front.game()->say(mp_chat.to() < 0 ? mp::kChatAll : static_cast<std::uint8_t>(mp_chat.to()), line);
            }
        }
        // Lane MAN1: F9 opens the player's own Manual.pdf (game/manual.h).
        // Window chrome like Alt+Enter: every state (menu pages,
        // briefings, street, book, through fades and dialogs), but never while
        // an edit field has the keyboard (the menu name fields, the book's
        // Clipboard search box, team-name line and save-name edit). The key is
        // taken off the frame here, so no game consumer ever sees it: no sim,
        // book or pause effect.
        if (std::find(in.keys.begin(), in.keys.end(), platform::Key::F9) != in.keys.end()) {
            const bool typing =
                manual_edit_has_keyboard(state == AppState::Menu, menu_state.focus_id, clip);
            if (manual_key_pressed(ActionFrame::route(in), typing)) {
                const double t_now = std::chrono::duration<double>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count();
                const ManualOpener::Result mr =
                    manual_opener.press(vfs, t_now, run_log_active());
                if (!mr.log.empty()) std::fprintf(stderr, "%s\n", mr.log.c_str());
                if (!mr.banner.empty()) {
                    if (state == AppState::Menu) {
                        menu_state.status = mr.banner;
                        menu_state.status_t = 4.0;
                    } else {
                        manual_plate = mr.banner;
                        manual_plate_t = 4.0;
                    }
                }
            }
            std::erase(in.keys, platform::Key::F9);
        }

        // Size the CPU framebuffer to the window (1:1 pixels; zoom lives in the
        // camera). Except the book and the menu in a window bigger than
        // their composition: they render at retail's own design size and the
        // present scales that, so a 1080p screen shows the same framebuffer as
        // 1024x768 instead of redrawing every sprite at a fractional scale.
        const int real_w = window.width(), real_h = window.height();
        const std::pair<int, int> logical = ui::book_logical_size(
            real_w, real_h, state == AppState::Menu,
            state == AppState::Playing && clip.open);
        window.set_logical_size(logical.first, logical.second);
        const int vw = logical.first > 0 ? logical.first : real_w;
        const int vh = logical.first > 0 ? logical.second : real_h;
        if (vw > 0 && vh > 0 && (fb.w != vw || fb.h != vh)) {
            fb.w = vw; fb.h = vh;
            fb.px.assign(static_cast<std::size_t>(vw) * vh, kBg);
        }
        if (fb.w <= 0 || fb.h <= 0) continue;
        // Pick the chrome tier for this frame (before any hit-test
        // or draw touches it, so boxes and pixels always agree).
        kWndScale = wnd_tier(fb.w, fb.h);
        // The frame's context (remainder: the target, the
        // street camera, the tier, the selection) + the windows' widget
        // lists laid out on that tier — the cursor pick, the click routing
        // and the draw below all consume them.
        FrameContext frame{fb, cam, kWndScale, sel};
        // The street's camera centres on its client (0x737F20), which
        // starts under the title bar and the strip: 20 px below the screen's
        // middle (0x72BA90: client h = screen - 25 - 24).
        {
            const int band = ui::WorldStripWindow::kBandH * kWndScale;
            const int client_h =
                fb.h - (ui::WorldStripWindow::kFrameH + ui::WorldStripWindow::kH) *
                           kWndScale;
            cam.set_centre_dy(static_cast<float>(band + client_h / 2 - fb.h / 2));
            // The compose's window (the cut-away wedge): the street
            // hands 0x5C5400 its outer size (the screen, 0x738490) and
            // centres on the client less the strip (0x737F20, vt+0x6C).
            present::Camera::ComposeWindow cw;
            cw.view_w = fb.w;
            cw.view_h = fb.h;
            cw.client_w = fb.w - 8 * kWndScale;
            cw.client_h = client_h;
            cw.band = true;
            cam.set_compose_window(cw);
        }
        // The strip rides the street view only (the book covers the
        // view; the menu has none).
        world_strip.state.visible = state == AppState::Playing && !clip.open;
        // A new session (menu, load, restart) rebuilds the Street
        // view (0x72BA90); the Rooftop does not outlive its session.
        if (rooftop.active() &&
            (state != AppState::Playing || rooftop_owner != view_ptr.get())) {
            rooftop.close();
            rooftop_owner = nullptr;
            world_strip.set_style(ui::StripStyle::Street);
        }
        if (city_plan.active() && (state != AppState::Playing ||
                                   city_plan_owner != view_ptr.get())) {
            city_plan.close();
            city_plan_owner = nullptr;
            world_strip.set_style(ui::StripStyle::Street);
        }
        overlays.layout(frame);

        // MgmtBook_CursorForHit (0x5FF080) hover hit-test: TRUE
        // iff the point sits on a LIVE widget of the current book spread —
        // exactly the rects the click chain consumes ("Clipboard input"
        // below; keep the two in step). Everything else on the book is dead
        // paper. The retail whitelist is the widget-id set (418..437 |
        // 100..298 | {400,438,10} | 700..818); the recode's equivalent of
        // "a live id exists here" is its own click map.
        // ---- per-context cursor pick (wnd_cursor_for_hit 0x735F80 + the
        // mgmt override 0x5FF080, both byte-verified this lane). Front-end =
        // OS arrow (0x62E520 IDC_ARROW); book = arrow fr 8 over LIVE widgets
        // and deny fr 9 over dead paper (the 0x5FF080 model);
        // floating windows walk the click z-order: movable title -> move
        // arrows fr 11 (402 -> 11), non-movable title -> deny fr 9 (402 -> 9),
        // close box / buttons -> arrow fr 8 (ids > 402 -> 8), disabled popup
        // slots -> deny fr 9 (0x6B0CF0 reports them dead, 0x735F80 maps 0/11
        // -> 9), window client and the open city -> crosshair fr 10 (hit 9 ->
        // 10). Slot selection is change-only in the platform, so this cannot
        // flicker at 60 fps.
        {
            int want = -1;                    // menu: system arrow
            bool rooftop_fp_hide = false;     // 0x756FA0 (below)
            if (state == AppState::Playing) {
                const float mx3 = in.mouse_x, my3 = in.mouse_y;
                want = 10;                    // world / client default
                if (clip.open) {
                    // (0x5FF080): pending confirm verb -> whole
                    // book denies; live widget -> arrow; dead paper -> deny.
                    // The §1 drag confirms now occupy the retail "+272 net
                    // verb pending" window (clip_live_widget serves it:
                    // only the dialog's YES/NO stay live); every other book
                    // verb still posts synchronously. Mid-drag the pick is
                    // unchanged — retail's 0x5FF080 has no payload
                    // awareness, so dead paper keeps the deny cursor while
                    // a person rides under the pointer.
                    want = book_screen.hit(frame, mx3, my3);
                } else {
                    // The window stack's cursor walk (game/ui/
                    // window_stack.h: the ONE z-order): the type-18 interstitial
                    // (not movable, 402 -> deny 9), the reader (402 -> 11,
                    // its control list -> 8), the arrival toast (8), the
                    // business popup (402 -> 11, live widgets 8, dead slots
                    // 9), the plaque's begin-week hotspot (8); a window's
                    // client (10) leaves the ladder open for the next.
                    // The dialog's grab: no window but it answers.
                    // The clock keeps its cursor under the grab (0x62D850 L368); a
                    // non-modal dialog (after the book) answers only where it is.
                    const bool qd_on_clock =
                        clock_window.mask_hit(9, mx3, my3) || clock_window.mask_hit(0, mx3, my3) ||
                        clock_window.mask_hit(3, mx3, my3);
                    const bool qd_cursor =
                        quit_dialog.active() && !qd_on_clock &&
                        (quit_dialog.modal() ||
                         quit_dialog.code_at(std::max(1, frame.wnd_scale), mx3, my3) != 0);
                    want = qd_cursor ? quit_dialog.hit(frame, mx3, my3)
                                     : overlays.cursor(frame, mx3, my3);
                }
                // (StreetView_CursorForHit 0x707860):
                // armed modes override the CLIENT crosshair only — fr
                // 21+mode while a target mode 0-3 is armed, fr 19 while
                // the rotate pivot-pick is armed; windows/popups/book keep
                // their own cursors (the retail hit-9 gate). Mode 4 never
                // overrides (it never persists here). The armed frame
                // shows over valid AND invalid ground alike — retail's
                // invalid handling is the deny BEEP at click time
                // (0x408C01), not a deny cursor.
                // 0x756FA0, the Rooftop's vt+24 over the base 0x735F80: the
                // book's pending verb (+0x214, 0x754E30: dword_80C9E0 and the type-13
                // window's +272) -> deny 9 (the book's own hit gives 9 then, BookScreen::hit);
                // the street-footprint tool armed (+0x128 = this[74]) over the client (hit 9)
                // -> -1, no pointer drawn (0x62D850): the footprint box follows the mouse.
                if (want == 10 && !clip.open && !quit_dialog.active() && rooftop.active() &&
                    ui::rooftop_cursor_0x756FA0(false, rooftop.footprint_armed(), 9, want) < 0)
                    rooftop_fp_hide = true;
                if (want == 10 && !clip.open && !quit_dialog.active()) {
                    const int am = armed_mode_of(pick);
                    if (rotate_armed(pick))
                        want = kRotatePivotCursorFrame;
                    else if (am >= 0 && am <= 3)
                        want = kArmedOrderModes[static_cast<std::size_t>(am)]
                                   .cursor_frame;
                }
            }
            if (want != cursor_slot) {
                window.select_cursor(want);
                if (cursor_debug)   // stderr: unbuffered, survives kills
                    std::fprintf(stderr, "[cursor] slot %d -> %d\n",
                                 cursor_slot, want);
                cursor_slot = want;
            }
            // 0x62D850 @0x62E0F3 - at 8X / 10X unpaused the frame's
            // cursor frame is -1 (no pointer drawn) unless the book is up
            // (dword_80C9E0, 0x738AA0 / 0x738C50). Only in a session.
            const bool pointer_on =
                state != AppState::Playing ||
                (ui::street_pointer_drawn(!gliding(pick), world.scheduler(), clip.open) &&
                 !frozen_cur_on && !rooftop_fp_hide);
            if (pointer_on != pointer_shown) {
                window.set_cursor_visible(pointer_on);
                if (cursor_debug)
                    std::fprintf(stderr, "[cursor] pointer %s\n",
                                 pointer_on ? "shown" : "hidden");
                pointer_shown = pointer_on;
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const double wall_dt = std::chrono::duration<double>(now - last).count();
        last = now;
        // --fixed-dt (QA only) replaces the frame's wall-clock delta
        // with a constant step for every consumer below (sim advance, fades,
        // toast/banner/caret timers, glide, --shot-after), so a --qa-script
        // `wait N` always means the same sim tick. [perf] keeps wall_dt.
        const double dt = cfg.fixed_dt > 0.0 ? cfg.fixed_dt : wall_dt;
        manual_plate_t = std::max(0.0, manual_plate_t - dt);   // lane MAN1
        mp_chat.tick(dt);
        mp_frame();   // Before the menu and the simulation

        // The ONE present + capture tail — fade apply, present,
        // --shot-after, the QA-script shot (+ the script-done exit) — shared
        // by the book render path and the shared frame tail. `book` keeps
        // the book path's historical differences exactly: it skips the
        // play_seconds / --shot-after accounting and logs the short
        // shot line (unifying them is a behaviour change for its own flagged
        // commit). The caller owns ++frames and the --frames exit.
        const auto present_and_capture = [&](bool book) {
            // [pprof] pack term (env-gated; off = one bool check).
            // Since the repack removal this times only the fade transfer
            // (idle = ~0).
            const bool pp_on = platform::present_prof_enabled();
            const auto pp_t0 = pp_on
                                   ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point{};
            // Frame-tail ramp: the retail palette fade as a per-pixel
            // transfer on the composed output (idle = no-op). Applied
            // BEFORE the QA shot writes so captures show the exact
            // presented frame. In place on the fb bytes — every surface
            // (menu page, city+HUD, book) recomposes fb from a clear each
            // frame, so mutating the presented pixels never leaks into the
            // next frame.
            // A blocking ramp (0x5D0030 / 0x5CFD20) re-presents the
            // image held at its start; every other frame is remembered.
            if (backdrop_up) ui::draw_backdrop(fb, backdrop_art);
            transitions.present_prepare(fb_bytes(), fb.px.size());
            if (frozen_cur_on && ui_chrome &&
                ui_chrome->size() > static_cast<std::size_t>(cursor_slot) &&
                cursor_slot >= 0) {
                const goc::assets::Sprite& cs_spr =
                    (*ui_chrome)[static_cast<std::size_t>(cursor_slot)];
                constexpr int kCs = 2;   // the OS twin is registered at 2x
                const int hx = std::clamp(-cs_spr.hotspot_x * kCs, 0, cs_spr.w * kCs - 1);
                const int hy = std::clamp(-cs_spr.hotspot_y * kCs, 0, cs_spr.h * kCs - 1);
                const int ox = static_cast<int>(frozen_cur_x) - hx;
                const int oy = static_cast<int>(frozen_cur_y) - hy;
                for (int y = 0; y < cs_spr.h * kCs; ++y)
                    for (int x = 0; x < cs_spr.w * kCs; ++x) {
                        const int dx = ox + x, dy = oy + y;
                        if (dx < 0 || dy < 0 || dx >= fb.w || dy >= fb.h) continue;
                        const Rgba c = cs_spr.pixels[static_cast<std::size_t>(y / kCs) * cs_spr.w + x / kCs];
                        if (c.a == 0) continue;
                        fb.px[static_cast<std::size_t>(dy) * fb.w + dx] = c;
                    }
            }
            transitions.apply(fb_bytes(), fb.px.size());
            if (pp_on)
                platform::present_prof_add_compose(
                    std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - pp_t0)
                        .count());
            window.present_frame(fb.w, fb.h, fb_bytes());
            // Retail single player binds nothing to F12 (0x467370
            // L31/L162 is the MP chat key; the WndProc 0x69F1E0 never sees
            // VK_F12), so the key is gone. QA-only frame dumps remain:
            // --shot-after N (autoplay: one auto shot once N seconds in-game
            // pass) and the --qa-script `shot` op below.
            bool want_auto_shot = false;
            if (!book) {
                if (state == AppState::Playing) play_seconds += dt;
                want_auto_shot = frame_shot_wanted(
                    cfg.shot_after, state == AppState::Playing,
                    play_seconds, auto_shot_done);
            }
            if (want_auto_shot) {
                const std::filesystem::path shot_file =
                    std::filesystem::temp_directory_path() / "gangsters_shot.png";
                const std::string shot = util::path_text(shot_file);
                if (util::write_png_rgba(shot_file, fb.w, fb.h, fb_bytes())) {
                    if (book)
                        std::printf("[app] screenshot -> %s\n",
                                    shot.c_str());
                    else
                        std::printf(
                            "[app] screenshot -> %s (t=%.0fs week %u)\n",
                            shot.c_str(), play_seconds, world.week());
                }
                auto_shot_done = true;
            }
            // QA-script shot of the frame just presented; auto-exit at the
            // end. (family: the modal book once starved this tail,
            // deadlocking any script that photographed the presented paper
            // — the shot could never be consumed, so the dismissing click
            // never ran; the book path calls it too.)
            if (!qa.shot_path().empty()) {
                if (util::write_png_rgba(qa.shot_path(), fb.w, fb.h,
                                         fb_bytes()))
                    std::printf("[qa] shot -> %s\n",
                                qa.shot_path().c_str());
                qa.take_shot();
                if (qa.finished()) {
                    std::printf("[qa] script done\n");
                    running = false;
                }
            }
            // Commit only after presenting the saving plate. The book
            // returns to the next frame here without running the street tail.
            if (pending_exit != BookExit::None) {
                const BookExit next = pending_exit;
                pending_exit = BookExit::None;
                book_confirm = BookConfirm{};
                // Failure raises the error dialog and leaves planning open for a retry.
                if (exit_autosave_ok()) {
                    if (next == BookExit::BeginWeek) begin_week_commit();
                    else go_to_menu();
                }
            }
        };

        // Manual window resizes persist like a cycler apply
        // (DisplayModes::persist_tick — one ini write once the size
        // holds
        // ~1 s; never for CLI sizes or while borderless fullscreen).
        display.persist_tick(window, settings, cfg.size_from_cli, real_w, real_h,
                             dt);

        // ---- transition-fade choreography (presentation frames; the
        // sim scheduler is never gated on fade state). At black the deferred
        // page swap runs — possibly a blocking load or a skippable reel —
        // then the new page fades in: step 7 + 2-frame arm into the game
        // view (retail 0x46FAD0/0x729CB0 -> 0x62CB30), step 5 into frontend
        // pages (retail 0x63BD00). Retail fades BLOCKED the pump, so input
        // is eaten while a fade owns the screen; the debug/chrome surfaces
        // (Alt+Enter, F9) stay live like every other recode modal
        // state (the glide precedent).
        transitions.tick(dt);
        if (transitions.at_black()) {
            if (std::function<void()> swap = transitions.take_pending()) {
                swap();
                // Reel half: a window-close consumed inside a reel's
                // pump loop (credits/outcome swaps) is quit intent.
                if (reels.quit_requested()) running = false;
                if (!running) break;   // quit-at-black (retail 0x5A8D40 Yes)
                // The swap may block for seconds (scene load, video reel).
                // Re-stamp the frame clock so the next frame's dt does not
                // feed the whole block into the fade-in ramp (it would
                // complete instantly) or the sim accumulator.
                last = std::chrono::steady_clock::now();
            }
            // A swap that already began its own fade-in (the backdrop
            // leg,)
            // keeps it.
            if (transitions.at_black())
                transitions.begin_in(state == AppState::Playing ? 7 : 5,
                                     state == AppState::Playing ? 2 : 0);
        }
        // The continuation of a converged fade-in (0x738AA0 / 0x72C570
        // run their next step after the blocking 0x5CFD20 returns).
        if (std::function<void()> then = transitions.take_then()) then();
        // Input is eaten while a fade owns the screen (the first
        // click buffered, re-delivered on the first post-fade frame).
        // The fade site (state at this frame) picks the input rule
        // and whether the sim thread is locked out (R3 / spec 3a).
        const FadeSite fade_site{state == AppState::Playing,
                                 state == AppState::Playing,
                                 state == AppState::Menu};
        transitions.filter_input(in, fade_site);

        // ---- soundtrack tick (menu + game; CD audio ran continuously).
        // SP_CD (Advanced Options "Enable CD") silences the jukebox: the
        // pump is skipped and any playing track was stopped by the toggle.
        // No music-pause key (the recode M toggle is gone —
        // retail binds none; the CD panel lives in Game Options).
        if (soundtrack.enabled() && menu_state.opt_cd)
            soundtrack.tick(audio, dt, false,
                            state == AppState::Playing && clip.open);
        // (spec 3b): inside a blocking ramp (0x5D0030 / 0x5CFD20) the UI
        // thread runs no page tick / update / draw: the held image is
        // re-presented. The sim thread keeps ticking unless the site holds
        // CriticalSection (0x729CB0 @0x729D36).
        // The full-screen map's sound listener (0x754E30 0x4EC770
        // -> 0x6A6D60): the Rooftop's pointer (its view centre at speed byte >= 5 or
        // while dragged), the City Plan's city centre; the street's camera otherwise.
        if (state == AppState::Playing) egg_wait += static_cast<float>(dt);
        if (state == AppState::Playing && egg_wait >= 1.0f) {
            egg_wait = 0.0f;
            look_at_eggs();
        }
        if (state == AppState::Playing && world.grid() &&
            (city_plan.active() || rooftop.active())) {
            int lwx = 0, lwy = 0;
            if (city_plan.active())
                ui::CityPlanWindow::listener_world(*world.grid(), lwx, lwy);
            else
                rooftop.listener_world(in.mouse_x, in.mouse_y, fb.w, fb.h, kWndScale,
                                       world.scheduler().tick_scale() >= 5, lwx, lwy);
            float lfx = 0.0f, lfy = 0.0f;
            ui::RooftopWindow::world_to_focus(lwx, lwy, lfx, lfy);
            session_tick.set_map_listener(true, lfx, lfy);
        } else {
            session_tick.set_map_listener(false);
        }
        if (transitions.frozen(fb.px.size())) {
            if (state == AppState::Playing) {
                const std::uint32_t wk =
                    transitions.sim_locked(fade_site)
                        ? world.week()
                        : session_tick.step(dt, perf_sim, cfg.fixed_dt <= 0.0);
                session_tick.rollover(wk);
                session_tick.sound_feed(cam, fb, dt);
                session_tick.telegram_feed();
                const bool lock_cursor = !transitions.site_or(fade_site).cursor_live;
                if (lock_cursor && !frozen_cur_on) {
                    frozen_cur_x = in.mouse_x;
                    frozen_cur_y = in.mouse_y;
                }
                frozen_cur_on = lock_cursor;
            }
            present_and_capture(false);
            ++frames;
            if (cfg.max_frames > 0 && frames >= cfg.max_frames) break;
            continue;
        }
        frozen_cur_on = false;
        if (state == AppState::Menu) {
            // Kill any lingering engine/footstep loop voices from a session.
            snd.stop_loops();
            // ---------- MENU: original page flow (game/ui/
            // menu_screen) — the timers + the p18 narration watch, ONE
            // layout on this frame's target, the input against it (ESC, the
            // name edits, the slider drag, the click), then the hover pass
            // and the paint over the post-input state. (leader_name +
            // start_scene are hoisted above the frame loop: the
            // deferred transitions run them from the at-black window of a
            // LATER frame, so they cannot be frame-locals.)
            menu.tick(dt);
            menu.layout(frame);
            pad_focus(menu.widgets(), in);
            update_notice.update(frame, in,
                                 menu_state.page == MenuPage::Main && !transitions.active(),
                                 menu_state.page != MenuPage::Briefing &&
                                     !transitions.active());   // UC1 / UC2
            menu.update(frame, in);
            if (!running) break;

            if (state == AppState::Menu) {
                // The pressed face reads the held-LMB state.
                menu_state.lmb_down = in.lmb_down;
                menu.hit(frame, in.mouse_x, in.mouse_y);
                menu.draw(frame);
                update_notice.draw(frame, menu_state.page == MenuPage::Main);   // UC1
                ui::draw_focus_ring(fb, focus_ring, kAccent);
            }
        } else {
            // ---------- PLAYING ----------
            // The street answers clicks before it is drawn: a click that was kept over a fade comes in
            // the first frame of a new city, whose view is not the last one's.
            street.view = view_ptr.get();
            // The glide flight is input-MODAL (dword_7B3B7C) —
            // game input is eaten while the camera flies; numpad-5 aborts
            // glide AND pending flip (retail DIK 0x4C, 0x707EB0 — the only
            // abort key: dropped the recode's Esc twin). Debug/
            // chrome surfaces (Alt+Enter, F9) stay live like every other
            // recode modal state; the sim keeps running (retail renders + ticks
            // through the glide — it is just a fast scroll).
            // The street + book keymap comes through the
            // InputRouter (game/input_router.h — ONE binding table); the
            // consumers below query ACTIONS at the point the old inline key
            // gates sat.
            // The pad's focus ring over the open book's widget
            // list; on the street the held d-pad pans like the arrows.
            if (clip.open) {
                ui::WidgetList focus_list;
                book_screen.focus_widgets(frame, focus_list);
                pad_focus(focus_list, in);
            } else {
                focus_ring.drop();
                add_street_held_pan(in);   // the d-pad and WASD (street only)
            }
            ActionFrame act = ActionFrame::route(in);
            // A focused legend edit box (dword_7B3B80) keeps every hotkey from firing
            // (0x62D850 L80, 0x709380, 0x754E30 all test it).
            if (!clip.open && ((rooftop.active() && rooftop.legends.has_keyboard()) ||
                               (city_plan.active() && city_plan.legends.has_keyboard())))
                act.clear();
            // The street's title follows the pointer (0x7074E0:
            // every frame, wherever the pointer is, windows and modal dialogs
            // included; a cell with no line leaves the last one up).
            if (!clip.open && !rooftop.active() && !city_plan.active() && view_ptr) {
                int tfc = 0, tfr = 0;
                view_ptr->screen_to_fine(in.mouse_x, in.mouse_y, fb, cam, tfc, tfr);
                if (tfc != title_fc || tfr != title_fr) {
                    title_fc = tfc;
                    title_fr = tfr;
                    if (std::string t = world.street_title_text(tfc, tfr); !t.empty())
                        world_strip.state.title = std::move(t);
                }
            }
            // Ctrl+Q on any of the three views raises the dialog too
            // (0x709380 L405, 0x754E30, 0x4EC770 -> 0x738EB0). The platform's
            // twin Esc isn't a key retail sees here.
            if (!clip.open && act.fired(Action::StreetQuitChord, kCtxStreet)) {
                act.consume(Action::StreetQuitChord);
                act.consume(Action::Cancel);
                quit_dialog.raise();   // Also over the week-ended box (no grab there)
            }
            // / 0x62ECA0: the book layer suspends the dialog (it survives, latches kept, and is
            // no longer modal when the book closes, 0x738C50).
            quit_dialog.set_suspended(clip.open);
            // The dialog's grab gates the pointer only (0x4A5800 +0x3C -> dword_7B3B84, read by the hover
            // scan 0x62D850 L126): keys, the speed keys, the LMB+RMB slam and the cheat matcher reach
            // every window, the clock keeps the pointer, the arrow scroll is behind the
            // street's hover gate (0x709380).
            const bool quit_had_keys = quit_dialog.active();
            if (quit_dialog.active()) {
                const int qS = std::max(1, frame.wnd_scale);
                const bool qd_chord = in.lmb_down && in.rmb_down;
                const bool qd_clock = clock_window.mask_hit(9, in.mouse_x, in.mouse_y) ||
                                      clock_window.mask_hit(0, in.mouse_x, in.mouse_y) ||
                                      clock_window.mask_hit(3, in.mouse_x, in.mouse_y);
                const bool qd_pointer =
                    quit_dialog.modal() ||
                    (!qd_clock && quit_dialog.code_at(qS, in.mouse_x, in.mouse_y) != 0);
                // The pad twins of Return / Esc (East = Esc, Start = Return).
                for (platform::PadButton b : in.pad) {
                    if (b == platform::PadButton::East) in.escape_held = true;
                    if (b == platform::PadButton::Start) in.enter_held = true;
                }
                quit_dialog.update(frame, in, false, qd_clock);
                if (qd_pointer) {
                    eat_dialog_pointer(in, qd_clock);
                    act = ActionFrame::route(in);
                    if (qd_chord) act.inject(Action::SpeedSlam, kCtxAny);
                }
            }
            if (PickGlide* gl = std::get_if<PickGlide>(&pick)) {
                if (act.fired(Action::GlideAbort)) {
                    std::printf("[rotate] glide aborted at %d,%d\n", gl->cx,
                                gl->cy);
                    pick = PickIdle{};
                }
                eat_glide_input(in);   // The pad too
                act = ActionFrame::route(in);   // the eaten frame's actions
            }
            // The Organizer's Ctrl+Q (widget 420, 0x593080 ->
            // 0x5E4500: exit state 4 + the quit latch) leaves for
            // the main menu with no confirm. The platform's Ctrl+Q also
            // raises Esc (the street's overlay); the book eats that one
            // (BookScreen::quit_chord: nothing while the Clipboard's search
            // box has the keyboard).
            // State 4 on the quit chord saves first (0x5E4500 f.106-f.124: the quit latch
            // takes the 0x704420 / 0x7041E0 arm), then leaves; a failed save keeps the screen.
            if (book_screen.quit_chord(act)) {
                if (mp_ask_leave()) {
                } else if (world.planning()) request_book_exit(BookExit::Quit);
                else go_to_menu();
            }
            // Cancel (Esc) closes the TOP of the explicit modal
            // stack (game/modal_stack.h; its layer order is the old ladder's
            // front-to-back order).
            if (act.fired(Action::Cancel)) {
                ModalFlags mf;
                mf.pick_armed = pick_armed(pick);
                mf.reader_open = inbox.open;
                mf.book_open = clip.open;
                mf.book_confirm = book_confirm.active;
                mf.book_news = clip.news;
                mf.book_news_auto = clip.news_auto;
                mf.book_saveload = clip.saveload;
                mf.book_targeting = clip.order_pending >= 0;
                // The layer's own verb (each module owns its layer —
                // ModalStack::dispatch_cancel, game/modal_stack.h).
                ModalCancel mc;
                mc.pick_mode = [&] {
                    ui::StreetScreen::cancel_pick(pick);
                    street.order_box_close();   // 0x70DA90(0)
                };
                mc.reader = [&] { msg_reader.cancel(); };
                mc.book = [](ModalLayer) { return false; };   // Esc does nothing on the book's layers
                // The street's Esc block also closes the Order
                // Box and empties the selection (0x709380 L449).
                mc.street = [&] {
                    biz_popup.close_window(sel);   // B106
                    street.esc_block();
                };
                // No finished session survives (the outcome ends it at the
                // latch), so Esc on the street only deselects.
                mc.session = [&] {
                    if (rooftop.active() || city_plan.active()) {
                        // Only the street window 0x709380 reads Esc; the Rooftop
                        // 0x754E30 and City Plan 0x4EC770 read none.
                    } else {
                        biz_popup.close_window(sel);   // B106
                        street.esc_block();
                    }

                };
                ModalStack::dispatch_cancel(ModalStack::build(mf).top(), mc);
            }
            // RETURN = YES on the book confirm (BookScreen).
            book_screen.confirm_key(act);
            // Management clipboard toggle — QA-ONLY (retail
            // opens the book only from the week-ended interstitial,
            // 0x738AA0; no key reaches this). Close scrolls to the HQ
            // (§1.3).
            if (act.fired(Action::BookToggle) && mgmt_ok) {
                ui_cues.play(ui::UiCue::Click);
                if (clip.open) {
                    close_clipboard_home();
                } else {
                    clip.open = true;
                    week_end.active = false;   // the book serves the beat
                    week_end.ok = false;
                    // QA-only reopen of the hidden (9,9) spread.
                    if (clip.left_mode == BookLeft::Objectives && clip.right_mode == BookRight::Blank)
                        clip_set_pages(BookLeft::Restore, BookRight::Restore);
                    clip_rebuild_roster();
                    clip.map_dirty = true;
                }
            }
            // The Organizer keys while the book
            // is up (BookScreen::key_input).
            book_screen.key_input(frame, act, in, menu_state.opt_mouse_rev);
            // ---- the street's arm keys, camera input and
            // the rotate glide (game/ui/street_screen) -----------
            // The armed verbs go to the street selection list only (no roster fallback).
            // A right press on a watch window is the window's
            // (its skills panel, its raise); the street's right paths - the
            // disarm, the views' drags, the drag pan - do not see it, nor the
            // hold while the pointer stays on the windows (0x62D850's this[3]).
            // D: any floating window answering the right press is raised first (0x7357E0 L18:
            // the right OR left button); the watch window's own right action follows.
            // Retail has no right-press disarm (the right button's
            // only street readers are the drag 0x736740 and the MEN spinner
            // 0x5B1600), so the press is only routed to the watch windows.
            if (!clip.open)
                watch_windows.route_pointer(frame, in, overlays);
            if (!clip.open)
                street.arm_keys(act, pick, cmd, ui_cues);
            city_plan.mouse_rev = rooftop.mouse_rev = menu_state.opt_mouse_rev;
            // These views consume their own pan input later in view_input.
            // Do not change the street's zoom while it is hidden.
            if (!clip.open && !city_plan.active() && !rooftop.active())
                ui::StreetScreen::camera_input(frame, in, zoom,
                                               menu_state.opt_mouse_rev);
            ui::StreetScreen::glide_step(pick, dt, cam);
            // The street's session keys — clock speed, the LMB+RMB slam, P
            // pause, the cheat matcher, the
            // B cut-away (StreetScreen::session_keys).
            street.session_keys(act, in, clip.open, cfg.autoplay,
                                view_ptr.get(), cmd);
            // No F5/F9 quick save/load (a recode deviation) —
            // save & load ride the book's Game Options vault (F8, Ctrl+S /
            // Ctrl+L, the 707 tab), as in retail.

            // ---- the drag machine (latch -> registrar -> drop),
            // then the book's click chain, the Game Options track, the
            // gang page's right-click verbs and the right-tap
            // back-out (BookScreen::input, same order and gates).
            // A business popup opened from the book map
            // sits over the book (0x752BD0 makes it on top of the z-list,
            // 0x62CC00 afterSlot -1; the book never raises itself over it,
            // MgmtPanel this[14] = 0), so it takes its presses first.
            if (!clip.open) biz_over_book = false;
            if (clip.open && biz_over_book && in.clicked &&
                biz_popup.hit(frame, in.click_x, in.click_y) >= 0) {
                biz_popup.click(frame, in.click_x, in.click_y);
                in.clicked = false;
            }
            book_screen.input(frame, in, drag_latch, drag);
            // The book map's Rooftop second press asks for the
            // business popup on a cell (0x754420 -> 0x752BD0), as the
            // street's own press opens it.
            if (clip.biz_open_fc >= 0 && world.grid() && wq.economics()) {
                const int bfc = clip.biz_open_fc, bfr = clip.biz_open_fr;
                clip.biz_open_fc = clip.biz_open_fr = -1;
                if (open_business_window(bfc, bfr)) biz_over_book = true;
            }

            // Window drags follow the held mouse (original latches the offset;
            // drag x is quantised to 4 px — wnd_drag 0x735F80 semantics).
            if (clip.open) {
                clock.dragging = false;
                if (!biz_over_book) biz.dragging = false;   // Over the book it drags
                inbox.dragging = false;
            }
            // The clock's drag follow + the lug latch release
            // (ClockWindow::follow_drag).
            clock_window.follow_drag(in, fb);
            biz_popup.follow_drag(in);   // The popup's title drag
            if (clip.close_building_windows) {   // GAPBOOK: setMode case 13 -> 0x753110
                clip.close_building_windows = false;
                biz_popup.close_window(sel);
            }
            // Watch windows: drag/resize follow (front window).
            watch_windows.track(in, frame);
            watch_windows.tick(dt);   // U14: the 0x7368C0 colour cycle
            // Wage-spinner hold repeat (§8.5 widgets 199/200: first step on
            // press, then after 300 ms one step every frame while held over
            // the arrow — the +0x130/+0x134 gate pair; biz_popup).
            biz_popup.spin_repeat(in, dt, frame, clip.open);
            // The reader's title drag follows the held mouse.
            msg_reader.follow_drag(in.lmb_down, in.mouse_x, in.mouse_y);
            // The retail F5-F8 street keys (MsgReader::
            // street_keys).
            if (!clip.open) msg_reader.street_keys(act, in, cam);
            // GH-BATCH3 #6: the RMB hover on a message icon centres the view
            // on that category's newest message (0x709380; the plan
            // 0x4EC770 and the rooftop 0x754E30 do the same).
            if (!clip.open)
                msg_reader.strip_rmb_centre(
                    ui::WorldStripWindow::hit_code(
                        world_strip.style(), kWndScale, fb.w, fb.h,
                        in.mouse_x, in.mouse_y),
                    in.rmb_down, gliding(pick), cam);

            // Retail's fast-forward input lock (8X / 10X unpaused;
            // game/ui/fast_forward_lock.h): the three views' mouse blocks are
            // off (0x709380 L591, 0x4EC770 L151, 0x754E30 L406) - the strip's
            // presses, the Order Box, the client presses, the drag box. The
            // other windows, the keys and the LMB+RMB slam stay live.
            {
                const bool ff_lock = ui::fast_forward_input_lock(world.scheduler());
                street.set_input_lock(ff_lock);
                world_strip.locked = ff_lock;
            }
            // Click routing, front-to-back (the window stack's
            // one z-order, game/ui/window_stack.h): the week-end interstitial
            // (OK 408 advances, the body swallows), the planning plaque's
            // begin-week hotspot (routed before the world click so it never
            // falls through to cell selection), the watch windows (their own
            // front-to-back walk with click-raise), the telegram reader, the
            // arrival toast, the business popup, the clock. The first window
            // that consumes the press stops the walk; nothing consumed = the
            // press reaches the armed machines / the city below.
            // GAPBOOK: 0x7368C0 in help mode a press on any
            // window opens the help window with that window's vt+0x78 topic and clears the mode;
            // the press does nothing else. The strip / city client keep their own arm
            // (WorldStripWindow::click); the other windows answer help_id_at here.
            std::optional<ui::WindowId> help_hit;
            if (!clip.open && in.clicked && world_strip.help_armed()) {
                const auto top = overlays.topmost(frame, in.click_x, in.click_y);
                if (top && *top != ui::WindowId::Strip && !ui::is_tooltip(*top)) {
                    if (const ui::Window* wnd = overlays.get(*top))
                        world_strip.open_help(wnd->help_id_at(frame, in.click_x, in.click_y));
                    help_hit = top;
                }
            }
            const std::optional<ui::WindowId> window_hit =
                help_hit ? help_hit
                : (!clip.open && in.clicked)
                    ? overlays.click(frame, in.click_x, in.click_y)
                    : std::nullopt;
            const bool popup_hit = window_hit.has_value() &&
                                   *window_hit != ui::WindowId::Clock;
            const bool clock_hit = window_hit == ui::WindowId::Clock;

            // ---- the view-swap keys + the Rooftop / City
            // Plan client input (StreetScreen::view_input) --------
            const bool on_a_window = [&] {
                if (clip.open || (!rooftop.active() && !city_plan.active())) return false;
                const auto top = overlays.topmost(frame, in.mouse_x, in.mouse_y);
                return top && *top != ui::WindowId::Strip && !ui::is_tooltip(*top);
            }();
            street.view_input(frame, act, in, clip.open,
                              state == AppState::Playing,
                              window_hit.has_value(), dt, in.clicked && watch_windows.double_click(), on_a_window);
            // The street window's teardown / re-layout around a
            // Rooftop / City Plan swap (0x707460 / 0x7073D0).
            street.view_swap(frame, in, pick);

            // ---- armed clicks consume the world click ------
            // Retail routes client clicks through the armed machines first
            // (rotate pivot block @0x70A0CB; armed orders 0x708470 ->
            // ArmedOrder_IssueOnTarget 0x70C6D0). Windows/popups/clock keep
            // their own click paths (checked above) - the armed consumption
            // owns only the open-city client, like the retail hit-9 gate.
            bool armed_click = false;
            // / (0x708470 C2/C3): a fresh press on a painted
            // person label opens his watch window (an armed mode 0-2 issues on a non-rank
            // man's label), before the armed machines and the cell.
            const bool dbl_press = in.clicked && watch_windows.double_click();
            if (!clip.open && in.clicked && !popup_hit && !clock_hit &&
                street.order_box().hit(in.click_x, in.click_y, frame.wnd_scale) == 0 &&
                street.label_press(frame, in, pick, cmd, ui_cues))
                armed_click = true;
            // The Order Box's buttons answer before the client
            // (0x70BC00 returns 413..418, not hit 9).
            if (!clip.open && in.clicked && !popup_hit && !clock_hit &&
                street.box_press(frame, in, pick, cmd, ui_cues))
                armed_click = true;
            if (!armed_click && !clip.open && in.clicked && !popup_hit &&
                !clock_hit && pick_armed(pick)) {
                armed_click = true;
                street.armed_click(frame, in, pick, zoom,
                                   cmd, ui_cues, dbl_press);
            }
            if (!clip.open && in.clicked && !popup_hit && !clock_hit &&
                !armed_click) {
                street.world_click(frame, in, chip, biz_popup,
                                   !cfg.qa_script.empty(), dbl_press);
            }
            // The person labels' deadline, Esc and their other
            // triggers (0x709380; StreetScreen::label_input).
            if (!clip.open)
                street.label_input(frame, act, in,
                                   pick_armed(pick) || gliding(pick), dt);
            // The Order Box's lit mode and hover caption.
            if (!clip.open) street.box_frame(in, pick, dt);

            // Frame driver: the one owner-side sim step, the rollover
            // chain, the sound-event feed and the telegram feed
            // (game/session_tick — same order, same gates).
            // The speed-10 fast path (0x729DD0) reads the wall
            // clock, so --fixed-dt QA keeps the paced step.
            // The game-view fade-in holds CriticalSection (0x729CB0
            // @0x729D36): the sim does not tick during that ramp.
            const std::uint32_t week_before =
                transitions.sim_locked(fade_site)
                    ? world.week()
                    : session_tick.step(
                        dt, perf_sim, cfg.fixed_dt <= 0.0, &cam, &fb,
                        [&] {
                            // 0x663EF0 at speed byte >= 5 the sim
                            // thread reads the keyboard each tick and 0x74E2C0 steps the
                            // clock (single player, clamped 0..4), before that tick's
                            // clock credit. The book being open does not stop it.
                            if (cfg.autoplay || world.scheduler().paused() ||
                                world.scheduler().speed_level() < 3)
                                return;
                            // B123: these letters are for the line that is being written.
                            if (mp_chat.open() || (rooftop.active() && rooftop.legends.has_keyboard()) ||
                                (city_plan.active() && city_plan.legends.has_keyboard()))
                                return;
                            const auto k = window.poll_speed_keys(!clip.open);
                            const int step = k.up - k.down;
                            if (step)
                                cmd.set_speed({std::clamp(
                                    world.scheduler().speed_level() + step, 0, 4)});
                        });
            session_tick.rollover(week_before);
            session_tick.sound_feed(cam, fb, dt);
            session_tick.telegram_feed();
            // Toast + chip timers.
            msg_reader.tick(dt);   // The strip's blink clock
            if (chip.active) {
                chip.expire -= dt;
                if (chip.expire <= 0.0) chip.active = false;
            }
            // The book map's 4-s press label.
            if (clip.map_label.active) {
                clip.map_label.left -= dt;
                if (clip.map_label.left <= 0.0) clip.map_label.active = false;
            }
            // Popup hover-tooltip arm/decay: the reader and the book
            // take hover priority like their click priority.
            // (SP1: no held-press face under the lock - the faces are set
            // past 0x709380's L591 gate.)
            world_strip.track(in.mouse_x, in.mouse_y,
                              in.lmb_down && !world_strip.locked, kWndScale,
                              fb.w, dt);
            {
                biz_popup.arm_hover((!clip.open && !inbox.open)
                                        ? biz_popup.widget_at(sel, in.mouse_x,
                                                              in.mouse_y,
                                                              kWndScale)
                                        : 0,
                                    dt);
                // Spine-tab hover (BookScreen).
                book_screen.spine_hover_step(frame, in, dt, spine_hover);
            }
            // Week-end interstitial auto-advance (0x43DE20: the 300-tick
            // counter at 30 ms/tick = 9 s) — opens the book on the paper.
            // Parity/07 row 2.17: interactive play waits for OK/RETURN;
            // only autoplay soaks keep the timed auto-advance.
            if (week_end.active && world.outcome() != core::Outcome::None &&
                world.outcome() != core::Outcome::Aborted) {
                week_end.active = false;   // the outcome overlay owns the screen
                week_end.ok = false;
            }
            bool week_end_advance = false;
            // dword_7C0034 = 0 at the window's init (0x43DDB0 -> 0x738F70); the clock stays
            // hidden until the book closes (0x738C50 L55).
            if (week_end.active) clock.shown = false;
            // B105: Return is the quit dialog's / the match's question first, and once the way out has begun
            // (city+0x16D0, which nothing takes back in the original) this window stays as it is.
            if (week_end.active && !quit_had_keys && !mp_leave_box.active() && !transitions.active()) {
                // 0x43DE20: RETURN / the OK button act on their RELEASE; the UI click plays on the press.
                if (week_end_window.update(frame, in, false)) ui_cues.play(ui::UiCue::Click);
                week_end.t += dt;
                // qa_hold_plaque (lane-T hook): the scripted cursor tour
                // needs the plaque alive to hover its title — see the
                // holdplaque op. OK/RETURN keep working under the hold.
                ui::WeekEndInput wi;
                wi.ok = week_end.ok;
                wi.return_key = week_end.ret_fired;
                wi.attract_due =
                    cfg.autoplay && !qa.hold_plaque() && week_end.t >= 9.0;
                week_end_advance = ui::week_end_advances(wi);
            }
            if (week_end_advance) {
                week_end.active = false;
                week_end.ok = false;
                week_end.ret_fired = false;
                ui_cues.play(ui::UiCue::Click);
                // / (0x738AA0): the city fades out (step 10,
                // cursor thread off), the Loading / Prison backdrop fades up
                // (step 7, no arm), then 0x5FD740 fades the backdrop out
                // again (step 10, only after week 0) and the paper opens at
                // black; the book window's own fade-in (step 7 + 2-frame
                // arm, sim locked) is the driver's default at that swap.
                const std::uint32_t paper_week = week_end.week;
                const auto open_paper = [&, paper_week] {
                    backdrop_up = false;
                    clip.open = true;
                    clip.saveload = false;
                    clip.news = true;
                    clip.news_tab = 0;
                    clip.news_auto = true;
                    clip.news_auto_t = 0.0;
                    clip.news_week = paper_week;
                    clip_rebuild_roster();
                    clip.map_dirty = true;
                    std::printf("[news] week %u paper presented\n", paper_week);
                };
                transitions.begin(10, FadeSite{false, false, false}, [&, open_paper] {
                    raise_backdrop();
                    transitions.begin_in(7, 0, FadeSite{false, false, false});
                    transitions.after_in([&, open_paper] {
                        if (world.week() != 0)
                            transitions.begin(10, FadeSite{true, false, false}, open_paper);
                        else
                            open_paper();
                    });
                });
            }
            // Autoplay soaks auto-dismiss the presented paper after a
            // short read beat. The open book otherwise parks every later
            // frame on the clip branch's `continue` — the [perf]/[driving]
            // telemetry tail never runs again from the week-1 rollover and
            // the outcome/HoF block below stays unreachable (the old
            // --shot-after suppression workaround). Interactive play is
            // untouched: the paper still waits for the player's click/fold.
            if (cfg.autoplay && clip.open && clip.news && clip.news_auto) {
                clip.news_auto_t += dt;
                if (clip.news_auto_t >= 3.0 && secret_in_the_news(settings)) {
                    extra_read();
                    clip.news_auto_t = 0.0;
                } else if (clip.news_auto_t >= 3.0) {
                    close_clipboard_home();
                    std::printf("[news] week %u paper auto-dismissed "
                                "(autoplay)\n", clip.news_week);
                }
            }
            // Refresh the open panel so profit/security track the sim.
            if (sel.active && wq.economics()) {
                if (auto info = make_cell_info(*world.grid(), *wq.economics(), sel.fc, sel.fr,
                                               world.economy())) {
                    sel.info = *info;
                }
            }

            // The management screen's entry (0x5FD8A0 -> 0x6C9640) builds the
            // Legal Proceedings list; the book is up with a fresh snapshot, rewound.
            if (clip.open != legal_book_was_open) {
                legal_book_was_open = clip.open;
                if (clip.open) book_screen.lawyer.snapshot_legal();
            }
            // 0x7045F0, the frame after the plate was raised. The plate comes from the
            // open book (Game Options), so this runs before the book's frame ends below.
            const bool starting_new_city = new_city_wait == 1;
            if (new_city_wait > 0) --new_city_wait;
            if (starting_new_city) {
                switch (new_city_route(world.description().has_value(), world.tutorial())) {
                    case NewCityRoute::EndToScenarios: end_session_to_menu(MenuPage::Scenarios); break;
                    case NewCityRoute::EndToTutorials: end_session_to_menu(MenuPage::Tutorials); break;
                    case NewCityRoute::Regenerate:
                        book_confirm = BookConfirm{};
                        transitions.begin(10, [&] { start_scene("new:", true); });
                        break;
                }
            }
            if (clip.open) {
                // Fullscreen management book replaces the world view.
                // In live play the book only opens
                // at the week boundary, so the sim is parked on the
                // week-complete latch (World::phase() == Planning,
                // city+0x16E8) for as long as it is up; only the planning-
                // off QA/autoplay flows tick under it.
                // The pressed faces, the viewport mirror and the
                // pointer (BookScreen::begin_draw).
                book_screen.begin_draw(frame, in);
                book_screen.draw(frame);
                if (biz_over_book) biz_popup.draw(frame);   // Over the book (0x62D850)
                ui::draw_focus_ring(fb, focus_ring, kAccent);
                // Lane MAN1: the F9 manual's failure plate over the book.
                if (manual_plate_t > 0.0 && ui_font)
                    ui::draw_status_plate(fb, *ui_font, manual_plate);
                draw_mp_panels();
                // The book presents early + continues: the shared tail's
                // present/capture runs here (the book flavour — no [perf]
                // frame accounting, no play_seconds / --shot-after).
                present_and_capture(true);
                ++frames;
                if (cfg.max_frames > 0 && frames >= cfg.max_frames) break;
                continue;
            }

            // The street's world pass (game/ui/street_screen) —
            // the ring + guard feed, the camera clamp, the render and the
            // live person labels.
            street.view = view_ptr.get();
            street.feed_markers(clip.roster, clip.roster_sel);
            street.clamp_camera(frame);
            const auto draw_t0 = std::chrono::steady_clock::now();
            street.draw(frame);
            perf_draw += std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - draw_t0)
                             .count();
            // [pprof] ui term: everything the city frame composes
            // AFTER the world render (clock, popups, toasts,
            // reader, plaques) up to the
            // shared present tail. Env-gated; off = one bool check.
            const bool pp_ui_on = platform::present_prof_enabled();
            const auto pp_ui_t0 = pp_ui_on
                                      ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};

            // --- HUD: retail session init (0x72BA90)
            // creates exactly the full-screen view, the draggable clock and
            // the book slot - nothing else persistent. The recode-only top
            // WEEK/SPEED bar + centre notice banner, the top-right gang
            // scoreboard (it leaked rival treasuries) and the always-on
            // minimap are gone; the clock carries time + speed (0x74DF90
            // face / speed marker) and the planning plaque the halt.
            // The floating windows paint back-to-front through the
            // stack's one z-order: the clock, the floating band (initially
            // the business popup, the watch windows, the telegram toast, the
            // scout-reveal toast, the planning plaque, the reader; a press
            // raises its window), the week-ended interstitial, the tooltips
            // (the chip + the popup captions, front-most).
            overlays.draw(frame);
            // The reader's hover caption (0x69BC30 -> 0x42B4C0,
            // 0x42B600 clock, 0x42B0B0 surface), front-most after every
            // window like the Tooltip object's draw.
            {
                const auto tip_now = static_cast<std::uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
                const auto top = overlays.topmost(frame, in.mouse_x, in.mouse_y);
                msg_reader.hover_frame(
                    frame.wnd_scale, in.mouse_x, in.mouse_y,
                    top.has_value() && *top == ui::WindowId::Reader,
                    {gliding(pick), in.lmb_down, help_mode}, tip_now);
                msg_reader.draw_tip(frame);
            }
            // Game over: freeze the sim, roll the outcome cutscene once
            // (sub_72C570 end reels), then show the banner (spec §2/§4).
            // Outcome 1 (a tutorial's week-1/2 rollover, 0x65FA00) is not a
            // verdict: the main loop goes straight to the teardown, no banner / HoF / reel.
            if (world.outcome() == core::Outcome::Aborted) {
                if (!mp_in_play) cmd.set_paused({true});
                end_session_to_menu(world.tutorial() ? MenuPage::Tutorials
                                                     : MenuPage::Scenarios);
            } else if (world.outcome() != core::Outcome::None) {
                if (!mp_in_play) cmd.set_paused({true});   // a match stands still by itself
                if (!session_ending) {
                    // Retail ends the session at the outcome: 0x72D4E0 stops all
                    // sound, 0x72C570 fades at step 5 (L97), tears the session down and plays the
                    // reel; no verdict banner, no R / G keys, the city is never shown again.
                    session_ending = true;
                    snd.stop_all();
                    // observability: prove the game-over block ran.
                    std::printf("[outcome] outcome %d at week %u - running HoF pass\n",
                                static_cast<int>(world.outcome_for(world.local_gang())), world.week());
                    // The final scorer pass - same weekly writer, now with the outcome
                    // latched it folds the humBonus / type-0-loss modifier in; the career-stamp
                    // dedupe replaces the running row with the final one.
                    if (!hof_scored) {
                        hof_scored = true;
                        hof_score_write();
                        look_for_eggs();
                    }
                    const core::Outcome oc = world.outcome_for(world.local_gang());   // His own result
                    if (mp_in_play && oc == core::Outcome::LoseStraight)   // no reel tells him who won, and how
                        for (std::size_t s = 0; s < mp_names.size(); ++s)
                            if (world.outcome_for(static_cast<int>(s)) == core::Outcome::WinStraight)
                                mp_farewell = ui::plate_lines(mp_names[s] + " has gone straight and wins the match.");
                    // (0x72C570 then): no exit fade before the teardown -
                    // the backdrop fades up from black (step 7, 0x5CFD20 L29), then the step-5
                    // fade-out, then the reel.
                    raise_backdrop();
                    transitions.begin_in(7, 0, FadeSite{true, false, false});
                    transitions.after_in([&, oc] {
                        transitions.begin(5, FadeSite{true, false, false}, [&, oc] {
                            backdrop_up = false;
                            // 0x72C570 0x72C910: the reel, then the queued "<name>0.smk"
                            // follow-up (absent from the install: a silent no-op).
                            const char* reel = outcome_reel(oc);
                            if (reel[0]) {
                                outcome_reel_played = true;
                                play_video(reel);
                                const std::string follow = outcome_followup_reel(oc);
                                if (!follow.empty() && vfs.resolve(follow)) play_video(follow);
                            }
                            enter_menu_at_black();
                        });
                    });
                }
            }
            if (pp_ui_on)
                platform::present_prof_add_ui(
                    std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - pp_ui_t0)
                        .count());
        }

        // Lane MAN1: the F9 manual's failure plate over the street (the menu
        // draws its own status plate).
        if (state == AppState::Playing && manual_plate_t > 0.0 && ui_font)
            ui::draw_status_plate(fb, *ui_font, manual_plate);
        if (state == AppState::Playing) draw_mp_panels();
        present_and_capture(false);
        ++frames;
        // Frame telemetry: fps + where the time goes (sim vs city draw).
        // Wall clock even under --fixed-dt: fps stays a real rate.
        perf_accum += wall_dt;
        perf_worst = std::max(perf_worst, wall_dt);
        ++perf_frames;
        if (perf_log && perf_accum >= 5.0 && perf_frames > 0 &&
            state == AppState::Playing) {
            const core::World::TickProfile& tp = world.tick_profile();
            const double n = tp.ticks ? static_cast<double>(tp.ticks) : 1.0;
            std::printf(
                "[perf] %.0f fps (worst %.0f ms) | sim %.1f ms/f, draw %.1f "
                "ms/f @ %dx%d | tick avg ms: civ %.2f ord %.2f mov %.2f trf "
                "%.2f alr %.2f (%llu ticks)\n",
                perf_frames / perf_accum, perf_worst * 1000.0,
                perf_sim * 1000.0 / perf_frames,
                perf_draw * 1000.0 / perf_frames, fb.w, fb.h,
                tp.civilians * 1000.0 / n, tp.orders * 1000.0 / n,
                tp.movement * 1000.0 / n, tp.traffic * 1000.0 / n,
                tp.alerts * 1000.0 / n,
                static_cast<unsigned long long>(tp.ticks));
            // Driver-model assert count: a non-zero driverless figure means
            // a gang car moved with nobody at the wheel (must stay 0; the
            // ambient traffic drives itself).
            const core::DrivingSystem& drv = world.driving();
            std::printf(
                "[driving] driverless-moves=%lld (assert 0) | journeys "
                "active %zu, started %d, done %d, aborted %d\n",
                drv.driverless_moves, drv.active_journeys(),
                drv.journeys_started, drv.journeys_completed,
                drv.journeys_aborted);
        }
        if (perf_accum >= 5.0) {
            perf_accum = perf_sim = perf_draw = perf_worst = 0.0;
            perf_frames = 0;
            sim_world.reset_tick_profile();   // frame-driver telemetry
        }
        if (cfg.max_frames > 0 && frames >= cfg.max_frames) break;
    }
    mp_front.quit();   // B46
    audio.stop_music();
    soundtrack.stop();
    // Exit writes no MIXER_* key (WM_DESTROY 0x72CBD0 L336 only restores the user's OS
    // levels); the keys are written at minimize (0x4BB7A0, the in.minimized branch).
    if (!cmd_log_path.empty()) {
        const std::vector<std::uint8_t> bytes = serialize(cmd_log);
        std::ofstream lf(cmd_log_path, std::ios::binary);
        lf.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
        std::printf("[cmdlog] %zu command(s) -> %s\n",
                    cmd_log.records().size(), cmd_log_path.c_str());
    }
    // ([app] exited stamp: the ExitStamp scope guard above prints it on
    // every return path — incl. reel-quit closes, round-8 soak obs-2.)
    return 0;
}

}  // namespace goc::game
