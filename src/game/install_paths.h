// Where the game's files are when OpenGangsters runs from a setup install.
//
// The setup program writes `installed.ini` next to OpenGangsters.exe with the
// folder of the player's copy of Gangsters: Organised Crime:
//
//     GameRoot=C:\Program Files (x86)\GOG.com\Gangsters
//
// When that file is present the game runs in installed mode: the asset
// root comes from it, and the working directory moves to the per-user
// data folder (%APPDATA%\OpenGangsters), so saves\, settings.ini and the Hall of
// Fame override are written there instead of under Program Files. Without
// the file nothing changes: a build run from its tree keeps the working
// directory it was started in.
//
// The original game's install can also be found from the registry: GOG's
// own key, the GOG setup's uninstall entry and the key the 1998 game
// writes itself (HKLM\SOFTWARE\Hothouse\Gangsters, value PATH). All three
// live in the 32-bit registry view.
#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace goc::game {

inline constexpr const char* kInstalledIniName = "installed.ini";

// GameRoot from the text of installed.ini (UTF-8, optional BOM, '#' or ';'
// comment lines, key match ignores case and surrounding spaces). nullopt
// when the key is missing or empty. Trailing path separators are dropped.
std::optional<std::filesystem::path> parse_installed_ini(std::string_view text);

// True when `dir` holds the files the game cannot start without:
// Graphics\game.pal and the locations.tyl / locations.dat tile set
// (matched without regard to case, as the asset loader does).
bool looks_like_gangsters(const std::filesystem::path& dir);

// The first candidate that looks_like_gangsters, else nullopt.
std::optional<std::filesystem::path> first_gangsters_dir(
    const std::vector<std::filesystem::path>& candidates);

// The game's folder for a folder the player picked: the pick itself, its
// Gangsters subfolder, or its app subfolder (where innoextract unpacks the
// GOG setup). nullopt when none of them holds the game.
std::optional<std::filesystem::path> gangsters_dir_in(const std::filesystem::path& picked);

// True for the program folder of a macOS bundle (<name>.app/Contents/MacOS).
bool in_app_bundle(const std::filesystem::path& exe_dir);

// The folder holding the running executable (empty if it cannot be read).
std::filesystem::path exe_dir();

// installed.ini beside the executable, if there is one: its GameRoot, or an
// empty path when the file exists but names no folder.
std::optional<std::filesystem::path> read_installed_marker(
    const std::filesystem::path& dir);

// Writes installed.ini in `dir` with this GameRoot. The macOS app keeps the
// folder its player picked in the per-user data folder: a bundle is not
// writable once macOS has quarantined it. False when it cannot be written.
bool write_installed_marker(const std::filesystem::path& dir,
                            const std::filesystem::path& game_root);

// Gangsters folders named by the registry, in the order to try them. Off
// Windows: $OPENGANGSTERS_GAME_ROOT, a Gangsters folder beside or above the
// executable or in the per-user data folder, the usual home folders and the
// Wine prefix ($WINEPREFIX, ~/.wine).
std::vector<std::filesystem::path> registry_game_dirs();

// %APPDATA%\OpenGangsters; on macOS ~/Library/Application Support/
// OpenGangsters; on Linux $XDG_DATA_HOME/OpenGangsters or
// ~/.local/share/OpenGangsters (empty if the folder cannot be found).
std::filesystem::path user_data_dir();

// The product was called OpenGOC before 2026-11-28, and its data folder was
// %APPDATA%\OpenGOC. When `data` does not exist yet and that older sibling
// folder does, the older folder is renamed to `data`, so saves, settings and
// the Hall of Fame carry over. Does nothing if the rename fails.
void adopt_legacy_data_dir(const std::filesystem::path& data);

}  // namespace goc::game
