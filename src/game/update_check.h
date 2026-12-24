// UC1 (OpenGangsters, user-requested 2026-11-30; NO retail counterpart): the
// opt-in "is there a newer OpenGangsters?" check against the GitHub releases.
//
// The user's rules, all held here:
//  - Nothing is contacted until the player presses Check for Updates (one
//    request a press) or turns the daily check on (a click on the version tag,
//    game/ui/update_notice.h). Settings key `UpdateCheck`: 1 = daily check,
//    absent or 0 = none. The game never asks by itself (user, 2026-12-24).
//  - Daily = at most ONE request per 24 h (`UpdateCheckLast`, unix seconds, is
//    stamped when a request starts; no retries, offline = silence): HTTPS GET
//    https://api.github.com/repos/daleeb/OpenGangsters/releases/latest with
//    only `User-Agent: OpenGangsters/<version>` and
//    `Accept: application/vnd.github+json`. No ids, stats, cookies.
//  - Only `tag_name` (and `html_url`, when it is this repository's release
//    page) is read. The newest tag seen is kept (`UpdateCheckTag`,
//    `UpdateCheckUrl`) so the note shows on the days between checks.
//  - Never downloads or runs anything: a newer tag only puts a note on the
//    main menu, which opens the release page in the browser.
//  - Never in tests or tools (update_check_allowed below).
//
// The parsing and comparison are pure functions; UpdateChecker takes its
// clock, its request and its thread launcher as injectable Deps, so the
// tests run it with canned replies and no network.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace goc::game {

class Settings;
struct AppConfig;

namespace update_check {

inline constexpr const char* kHost = "api.github.com";
inline constexpr const char* kPath = "/repos/daleeb/OpenGangsters/releases/latest";
inline constexpr const char* kAccept = "application/vnd.github+json";
// The release pages a note may open (html_url must start with this).
inline constexpr const char* kReleasePrefix =
    "https://github.com/daleeb/OpenGangsters/releases/";
inline constexpr const char* kLatestPage =
    "https://github.com/daleeb/OpenGangsters/releases/latest";
inline constexpr std::int64_t kInterval = 24 * 60 * 60;   // seconds
inline constexpr int kTimeoutMs = 5000;
inline constexpr std::size_t kMaxBody = 256 * 1024;

// Settings keys (game/settings.h store).
inline constexpr const char* kKeyConsent = "UpdateCheck";
inline constexpr const char* kKeyLast = "UpdateCheckLast";
inline constexpr const char* kKeyTag = "UpdateCheckTag";
inline constexpr const char* kKeyUrl = "UpdateCheckUrl";

// The built-in version (GOC_VERSION_STRING, the project version).
const char* built_in_version();

// "v1.2" / "V1.2" / "1.2" / "1.2.3" -> {1,2[,3]}; at most 4 numeric parts of
// at most 6 digits each. Anything else ("", "v", "1.", "1..2", "v1.2-rc1",
// "latest", spaces) is junk: nullopt.
std::optional<std::vector<int>> parse_version(std::string_view tag);

// -1 / 0 / +1, missing parts read as 0 (1.1 == 1.1.0; 1.10 > 1.9).
int compare_versions(const std::vector<int>& a, const std::vector<int>& b);

// The tag is a well-formed version strictly newer than `current`; false when
// either side is junk.
bool is_newer(std::string_view tag, std::string_view current);

// The tag without a leading v ("v1.2" -> "1.2"), for the note's text.
std::string display_version(std::string_view tag);

// A top-level string member of a JSON object (nested objects - the release's
// "author", "assets" - are skipped, so their own "html_url" never answers).
// Handles the standard escapes; nullopt when absent, not a string, or the
// text is not a JSON object.
std::optional<std::string> json_top_level_string(std::string_view json,
                                                 std::string_view key);

// One check's outcome from the HTTP status + body: the tag (only when it
// parses as a version) and the page to open (html_url when it is this
// repository's release page, else the releases/latest page).
struct Release {
    std::string tag;
    std::string url;
};
std::optional<Release> parse_release(long status, std::string_view body);

// A request is due: never checked (last <= 0), a day or more since the last
// one, or the clock went back past it.
bool check_due(std::int64_t now, std::int64_t last);

// The User-Agent: "OpenGangsters/<version>".
std::string user_agent(std::string_view version);

}  // namespace update_check

// The check runs only in interactive play: false under every QA / dump / boot
// switch the golden harness and the tools use (--dump-*, --qa-script,
// --autoplay, --fixed-dt, --new-game, --frames, --shot-after). The test suite
// never builds an app, so it never gets here.
bool update_check_allowed(const AppConfig& cfg);

enum class UpdateConsent { Unasked, No, Yes };

class UpdateChecker {
public:
    struct Reply {
        bool ok = false;
        long status = 0;
        std::string body;
    };
    struct Deps {
        std::function<std::int64_t()> now;              // unix seconds
        std::function<Reply()> fetch;                   // the one request
        std::function<void(std::function<void()>)> run_async;   // the thread
    };
    // The real thing: system clock, platform::https_get, a detached thread.
    static Deps system_deps(std::string version);

    UpdateChecker(Settings& settings, std::string version, Deps deps);

    UpdateConsent consent() const;
    // The daily check on or off: writes UpdateCheck = 1 / 0. On starts a check
    // when one is due.
    void set_consent(bool yes);

    // Starts the background request when consent is Yes, none is running and
    // one is due; stamps UpdateCheckLast first. true = a request started.
    bool maybe_start();
    // UC2: the title page's "Check for Updates" button. The same request
    // without the once-a-day gate or the daily check's consent (a click is the
    // player asking); needs nothing in flight, and still stamps UpdateCheckLast
    // so the automatic check will not repeat it the same day. true = a request
    // started.
    bool start_now();
    // Main thread, every frame: takes a finished reply (stores the tag and
    // the page). Never blocks.
    void poll();
    bool in_flight() const { return pending_ != nullptr; }
    // UC2: how the last finished request ended (None until one finishes).
    // Newer = the tag it saw beats this version; Current = it does not;
    // Failed = no answer, or an answer without a usable release tag.
    enum class Outcome { None, Newer, Current, Failed };
    Outcome last_outcome() const { return outcome_; }
    int requests_finished() const { return finished_; }
    int requests_started() const { return started_; }

    // The note: the newest tag seen beats the built-in version. Without the
    // daily check only what this session's own request found counts.
    struct Notice {
        std::string version;   // "1.2"
        std::string url;
    };
    std::optional<Notice> notice() const;

private:
    struct Pending;
    Settings& settings_;
    std::string version_;
    Deps deps_;
    std::shared_ptr<Pending> pending_;
    int started_ = 0;
    int finished_ = 0;
    Outcome outcome_ = Outcome::None;
    bool start(bool gated);
};

}  // namespace goc::game
