#pragma once
// Lane MAN1 (user request 2026-12-01: "pressing a key brings up the original
// game's manual"; user ruling: F9). No retail counterpart: retail binds
// nothing to F9 and shipped a paper manual (the GOG.com release adds
// Manual.pdf to the game folder). The recode never ships or copies the
// manual - F9 opens the PLAYER'S OWN file with the system's viewer.
//
//  - Key: platform::Key::F9 -> Action::OpenManual (input_router, kCtxAny).
//    The app evaluates it at one site before the fade input-eat, in every
//    state (menu pages, briefings, street, book), except while an edit field
//    has the keyboard (the menu name fields, the book's Clipboard search box,
//    team-name line and save-name edit). It is window chrome like Alt+Enter: it
//    never reaches the sim, the book state or the pause.
//  - Lookup: Manual.pdf in the game root through Vfs::resolve (case-
//    insensitive, so manual.pdf / Manual.PDF / MANUAL.PDF on Linux too).
//  - Open: SDL_OpenURL on a file:// URL built from the absolute path
//    (platform/shell_open.h). The game window is left as it is: the
//    recode's fullscreen is SDL borderless-desktop (display_modes ->
//    SDL_SetWindowFullscreenMode(nullptr)), which SDL does not make topmost
//    and does not minimise on focus loss, so the viewer comes up over it.
//  - Debounce: one open per press (platform drops key repeats) and at most
//    one handled press per kDebounceS.
//  - Failure: a status plate ("NO MANUAL.PDF IN THE GAME FOLDER" /
//    "MANUAL.PDF COULD NOT BE OPENED") and one stderr line (it reaches
//    log.txt) naming the paths tried or the URL and the SDL error.
//  - Guards: never opens under goc_tests (the suite builds no app), QA
//    scripts, dumps, autoplay, --new-game, --fixed-dt, --frames or
//    --shot-after (manual_open_allowed = UC1's update_check_allowed list);
//    there the opener records "would open <url>" instead. GOC_MANUAL_STAGE=1
//    (live checks only, like GOC_RUN_LOG_STAGE) lets a --qa-script run open
//    it for real. The golden harness clears GOC_* variables.
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace goc::platform {
class Vfs;
}

namespace goc::game::ui::book {
struct BookState;
}

namespace goc::game {

struct AppConfig;
class ActionFrame;

// The names tried in the game root, in order (Vfs::resolve already matches
// without case; the variants are kept for the log line and the pins).
inline constexpr const char* kManualNames[] = {"Manual.pdf", "manual.pdf", "Manual.PDF"};

inline constexpr const char* kManualMissingBanner = "NO MANUAL.PDF IN THE GAME FOLDER";
inline constexpr const char* kManualFailedBanner = "MANUAL.PDF COULD NOT BE OPENED";

// The plate text for a failed open: one line, plus DL1's pointer to log.txt
// while log.txt is written.
std::string manual_failed_banner(bool log_active);

// A path's UTF-8 spelling (std::filesystem::path::u8string).
std::string path_utf8(const std::filesystem::path& p);

// file:// URL for an absolute path spelled in UTF-8. `windows`: backslashes
// become '/', "C:\x" -> "file:///C:/x", a UNC "\\host\share\x" ->
// "file://host/share/x" (an extended "\\?\" prefix is dropped), and bytes
// >= 0x80 stay raw (ShellExecuteW gets the real characters through SDL's
// UTF-8 -> UTF-16; Windows reads %-escaped non-ASCII in a file URL in the
// ANSI code page). Otherwise (Linux) "/x" -> "file:///x" and non-ASCII bytes
// are %-escaped (the freedesktop rule: the escapes are the file name's
// bytes). Both: unreserved characters (A-Z a-z 0-9 - . _ ~) and '/' stay,
// every other ASCII byte - space, ( ) # % & + , ; = ' etc. - is %XX.
std::string manual_file_url(std::string_view utf8_path, bool windows);
// The running platform's flavour of the above.
std::string manual_file_url(const std::filesystem::path& abs_path);

struct ManualLookup {
    std::optional<std::filesystem::path> path;   // absolute, when found
    std::vector<std::string> tried;              // root / each name, UTF-8
};
ManualLookup find_manual(const platform::Vfs& vfs);

// Interactive play only (the UC1 / DL1 guard list).
bool manual_open_allowed(const AppConfig& cfg);
// GOC_MANUAL_STAGE=1: a live check's --qa-script run opens it for real.
bool manual_open_staged();

// An edit field has the keyboard: on the menu a focused name field
// (MenuState::focus_id != 0); in a session the open book's Clipboard search
// box, team-name line or save-name edit. The street has none.
bool manual_edit_has_keyboard(bool in_menu, int menu_focus_id, const ui::book::BookState& book);
// F9 this frame, unless an edit field has the keyboard.
bool manual_key_pressed(const ActionFrame& act, bool edit_has_keyboard);

class ManualOpener {
public:
    using OpenFn = std::function<bool(const std::string& url, std::string& error)>;
    static constexpr double kDebounceS = 1.0;

    enum class Outcome { Opened, WouldOpen, Debounced, Missing, OpenFailed };
    struct Result {
        Outcome outcome = Outcome::Debounced;
        std::string url;      // the file URL (found cases)
        std::string banner;   // the status plate text ("" = none)
        std::string log;      // the stderr / log.txt line ("" = none)
    };

    // `live` = may open (manual_open_allowed || manual_open_staged); false =
    // record "would open". `open` defaults to platform::open_file_url.
    explicit ManualOpener(bool live, OpenFn open = {});

    // One F9 press at `now_s` (any monotonic seconds).
    Result press(const platform::Vfs& vfs, double now_s, bool log_active);

    bool live() const { return live_; }
    // The QA hook: every URL a guarded opener would have opened.
    const std::vector<std::string>& would_open() const { return would_open_; }
    int open_calls() const { return open_calls_; }

private:
    bool live_;
    OpenFn open_;
    bool pressed_ = false;
    double last_press_ = 0.0;
    std::vector<std::string> would_open_;
    int open_calls_ = 0;
};

}  // namespace goc::game
