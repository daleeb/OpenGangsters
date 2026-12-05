#pragma once
// Lane MAN1 (user request 2026-12-01; no retail counterpart): hand a local
// file:// URL to the system's viewer (SDL_OpenURL: ShellExecuteW "open" on
// Windows, xdg-open on Linux). The game side (game/manual.h) builds the URL
// from the player's own Manual.pdf; nothing is copied, downloaded or run by
// the game itself.
#include <string>

namespace goc::platform {

// true when the URL was handed over. `error` gets the reason on failure (the
// SDL error text, a refused URL, or the headless build's "no SDL"). Only
// "file://" URLs with no control characters or quotes are accepted.
bool open_file_url(const std::string& url, std::string& error);

}  // namespace goc::platform
