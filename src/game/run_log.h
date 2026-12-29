// (OpenGangsters, user ruling 2026-12-01; NO retail counterpart):
// log.txt, so a player whose game will not start can send the reason.
//
// The user's rules, all held here:
//  - The file is log.txt in the folder settings.ini uses (the working
//    directory main() settles before anything reads settings:
//    %APPDATA%\OpenGangsters for an installed game, the XDG data folder's
//    OpenGangsters on Linux, the start folder for a build tree), never the
//    install folder.
//  - It holds what the game already prints on stdout / stderr in that run
//    (the [app] / [menu] diagnostics and, on a failed load or new city, the
//    table that stopped it and why). Nothing else is added beyond one first
//    line naming the version.
//  - A new run starts a new log.txt; the previous run's is kept once as
//    log.old.txt. The file stops growing at kRunLogCap bytes (one closing
//    line says so).
//  - Only the real game writes it: never goc_tests (which builds no main()),
//    and never under the QA / dump / boot switches the golden harness, the QA
//    scripts and the tools use (run_log_allowed, the same list as UC1's
//    update_check_allowed), nor in a second instance sharing the folder.
//    (GOC_RUN_LOG_STAGE=1, read in main(), stages it under a --qa-script for
//    the screenshot check only.)
//  - Started from a terminal, the game still prints there: the output is
//    copied, not moved.
#pragma once

#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "data/xtx/table_copies.h"

namespace goc::game {

struct AppConfig;

inline constexpr const char* kRunLogName = "log.txt";
inline constexpr const char* kRunLogOldName = "log.old.txt";
inline constexpr std::size_t kRunLogCap = 4u * 1024u * 1024u;

// Interactive play only: false under --dump-*, --qa-script, --autoplay,
// --new-game, --fixed-dt, --frames, --shot-after, and for a second instance.
bool run_log_allowed(const AppConfig& cfg);
// GOC_RUN_LOG_STAGE=1: screenshot staging only (main() then starts the log
// even under a --qa-script).
bool run_log_staged();

// log.txt in `settings_dir` (the folder settings.ini is read from).
std::filesystem::path run_log_path(const std::filesystem::path& settings_dir);

// Keep one previous run: log.txt -> log.old.txt (replacing it). Returns false
// only when a log.txt was there and could not be moved.
bool rotate_run_log(const std::filesystem::path& settings_dir);

// The capped file writer behind the tee (public for the tests).
class RunLogFile {
public:
    RunLogFile() = default;
    ~RunLogFile();
    RunLogFile(const RunLogFile&) = delete;
    RunLogFile& operator=(const RunLogFile&) = delete;

    bool open(const std::filesystem::path& path, std::size_t cap, std::string_view first_line);
    // Appends up to the cap; past it, writes the one closing line and drops the rest.
    void write(const char* data, std::size_t n);
    void close();
    bool is_open() const { return f_ != nullptr; }
    std::size_t written() const { return written_; }
    bool capped() const { return capped_; }

private:
    std::FILE* f_ = nullptr;
    std::size_t cap_ = 0;
    std::size_t written_ = 0;
    bool capped_ = false;
};

// The menu banner for a start a data table stopped: "LOAD FAILED - <TABLE>"
// then, on a second line, "COULD NOT BE READ - SEE LOG.TXT IN THE SAVES FOLDER"
// (the pointer only when log.txt is being written). Upper case like every
// banner; each line fits the status plate (52 chars).
std::string data_fail_banner(std::string_view shown_file, bool log_on);

// B143: the menu's word on tables in the Data folder that were left for the copy beside them (data::left_tables);
// empty when there is none.
std::string left_tables_banner(const std::vector<data::LeftTable>& left, bool log_on);

// Start copying stdout and stderr into `path` (rotating the old one). Call
// once, from main(), after the working directory is settled. The copy stops
// at exit (run_log_stop is registered with atexit).
bool run_log_start(const std::filesystem::path& path, std::string_view first_line,
                   std::size_t cap = kRunLogCap);
void run_log_stop();
bool run_log_active();

}  // namespace goc::game
