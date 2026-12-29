#include "game/run_log.h"

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#include "game/app.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace goc::game {
namespace fs = std::filesystem;

namespace {
#ifdef _WIN32
int os_pipe(int fds[2]) { return _pipe(fds, 64 * 1024, _O_BINARY | _O_NOINHERIT); }
int os_dup(int fd) { return _dup(fd); }
bool os_dup2(int a, int b) { return _dup2(a, b) == 0; }
int os_fileno(std::FILE* f) { return _fileno(f); }
int os_close(int fd) { return _close(fd); }
long os_read(int fd, char* buf, unsigned n) { return _read(fd, buf, n); }
void os_write_all(int fd, const char* p, std::size_t n) {
    while (n > 0) {
        const int w = _write(fd, p, static_cast<unsigned>(n));
        if (w <= 0) return;
        p += w;
        n -= static_cast<std::size_t>(w);
    }
}
const char* kNullDevice = "NUL";
bool os_reopen_null(std::FILE* stream) {
    std::FILE* f = nullptr;
    return freopen_s(&f, kNullDevice, "w", stream) == 0;
}
int os_open_null() {
    int fd = -1;
    return _sopen_s(&fd, kNullDevice, _O_WRONLY, _SH_DENYNO, _S_IWRITE) == 0 ? fd : -1;
}
// Shared, so the player can open log.txt while the game runs.
std::FILE* os_fopen_w(const fs::path& p) { return _wfsopen(p.c_str(), L"w", _SH_DENYNO); }
#else
int os_pipe(int fds[2]) {
    if (pipe(fds) != 0) return -1;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
}
int os_dup(int fd) { return dup(fd); }
bool os_dup2(int a, int b) { return dup2(a, b) == b; }
int os_fileno(std::FILE* f) { return fileno(f); }
int os_close(int fd) { return close(fd); }
long os_read(int fd, char* buf, unsigned n) { return static_cast<long>(read(fd, buf, n)); }
void os_write_all(int fd, const char* p, std::size_t n) {
    while (n > 0) {
        const ssize_t w = write(fd, p, n);
        if (w <= 0) return;
        p += w;
        n -= static_cast<std::size_t>(w);
    }
}
const char* kNullDevice = "/dev/null";
bool os_reopen_null(std::FILE* stream) { return std::freopen(kNullDevice, "w", stream) != nullptr; }
int os_open_null() { return open(kNullDevice, O_WRONLY); }
std::FILE* os_fopen_w(const fs::path& p) { return std::fopen(p.c_str(), "w"); }
#endif

// One copied stream: its fd now writes into a pipe; a thread reads the pipe
// and writes each chunk on to where the stream went before (if anywhere) and
// into the log.
struct Leg {
    std::FILE* stream = nullptr;
    int fd = -1;        // the stream's fd (now the pipe's write end)
    int orig = -1;      // where it went before (-1: nowhere, e.g. no console)
    int read_end = -1;
    std::thread reader;
};

struct Tee {
    RunLogFile file;
    std::mutex m;
    Leg legs[2];
};

Tee* g_tee = nullptr;
std::atomic<bool> g_active{false};

void pump(Tee* t, Leg* leg) {
    char buf[4096];
    for (;;) {
        const long n = os_read(leg->read_end, buf, sizeof(buf));
        if (n <= 0) break;
        if (leg->orig >= 0) os_write_all(leg->orig, buf, static_cast<std::size_t>(n));
        std::lock_guard<std::mutex> lk(t->m);
        t->file.write(buf, static_cast<std::size_t>(n));
    }
}

bool attach(Tee* t, Leg& leg, std::FILE* stream) {
    leg.stream = stream;
    std::fflush(stream);
    int fd = os_fileno(stream);
    if (fd < 0) {
        // A windowed build with no console: the stream has no fd at all. Give
        // it one (the null device) so the pipe can take its place.
        if (!os_reopen_null(stream)) return false;
        fd = os_fileno(stream);
        if (fd < 0) return false;
    } else {
        leg.orig = os_dup(fd);
    }
    int fds[2];
    if (os_pipe(fds) != 0) {
        if (leg.orig >= 0) os_close(leg.orig);
        leg.orig = -1;
        return false;
    }
    if (!os_dup2(fds[1], fd)) {
        os_close(fds[0]);
        os_close(fds[1]);
        if (leg.orig >= 0) os_close(leg.orig);
        leg.orig = -1;
        return false;
    }
    os_close(fds[1]);
    std::setvbuf(stream, nullptr, _IONBF, 0);
    leg.fd = fd;
    leg.read_end = fds[0];
    leg.reader = std::thread(pump, t, &leg);
    return true;
}

void detach(Leg& leg) {
    if (leg.fd < 0) return;
    std::fflush(leg.stream);
    // Put the stream back where it went (or on the null device); that closes
    // this fd's copy of the pipe's write end, so the reader sees the end.
    int back = leg.orig;
    if (back < 0) back = os_open_null();
    if (back >= 0) {
        os_dup2(back, leg.fd);
        os_close(back);
    } else {
        os_close(leg.fd);
    }
    leg.orig = -1;
    if (leg.reader.joinable()) leg.reader.join();
    os_close(leg.read_end);
    leg.read_end = -1;
    leg.fd = -1;
}
}  // namespace

bool run_log_allowed(const AppConfig& cfg) {
    return cfg.dump_png.empty() && cfg.dump_menu_png.empty() &&
           cfg.dump_portraits_png.empty() && cfg.dump_clipboard_png.empty() &&
           cfg.dump_help_topic < 0 && cfg.dump_citygen.empty() &&
           cfg.qa_script.empty() && !cfg.autoplay && !cfg.new_game &&
           cfg.fixed_dt <= 0.0 && cfg.max_frames <= 0 && cfg.shot_after <= 0 &&
           !cfg.second_instance;
}

bool run_log_staged() {
#if defined(_MSC_VER)
    char v[8] = {};
    std::size_t len = 0;
    if (getenv_s(&len, v, sizeof(v), "GOC_RUN_LOG_STAGE") != 0 || len == 0) return false;
    return std::string(v) == "1";
#else
    const char* v = std::getenv("GOC_RUN_LOG_STAGE");
    return v && std::string(v) == "1";
#endif
}

fs::path run_log_path(const fs::path& settings_dir) { return settings_dir / kRunLogName; }

bool rotate_run_log(const fs::path& settings_dir) {
    std::error_code ec;
    const fs::path cur = settings_dir / kRunLogName;
    if (!fs::exists(cur, ec)) return true;
    const fs::path old = settings_dir / kRunLogOldName;
    fs::remove(old, ec);
    ec.clear();
    fs::rename(cur, old, ec);
    return !ec;
}

RunLogFile::~RunLogFile() { close(); }

bool RunLogFile::open(const fs::path& path, std::size_t cap, std::string_view first_line) {
    close();
    f_ = os_fopen_w(path);
    if (!f_) return false;
    cap_ = cap;
    written_ = 0;
    capped_ = false;
    if (!first_line.empty()) {
        write(first_line.data(), first_line.size());
        write("\n", 1);
    }
    return true;
}

void RunLogFile::write(const char* data, std::size_t n) {
    if (!f_ || capped_ || n == 0) return;
    const std::size_t room = cap_ > written_ ? cap_ - written_ : 0;
    const std::size_t take = n < room ? n : room;
    if (take > 0) {
        std::fwrite(data, 1, take, f_);
        written_ += take;
    }
    if (take < n) {
        capped_ = true;
        const std::string note = "\n[log] log.txt stopped at its size cap (" +
                                 std::to_string(cap_) + " bytes); later output is not kept\n";
        std::fwrite(note.data(), 1, note.size(), f_);
    }
    std::fflush(f_);
}

void RunLogFile::close() {
    if (f_) std::fclose(f_);
    f_ = nullptr;
}

std::string data_fail_banner(std::string_view shown_file, bool log_on) {
    std::string name(shown_file);
    for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (name.find('.') == std::string::npos) name += " FOLDER";
    std::string s = "LOAD FAILED - " + name;
    s += log_on ? "\nCOULD NOT BE READ - SEE LOG.TXT IN THE SAVES FOLDER" : " COULD NOT BE READ";
    return s;
}

std::string left_tables_banner(const std::vector<data::LeftTable>& left, bool log_on) {
    if (left.empty()) return {};
    std::string s = left.size() == 1 ? left.front().file : std::to_string(left.size()) + " tables in the Data folder";
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    s += left.size() == 1 ? " CANNOT BE USED\nTHE COPY BESIDE IT IS READ INSTEAD"
                          : " CANNOT BE USED\nTHE COPIES BESIDE THEM ARE READ";
    return s + (log_on ? " - SEE LOG.TXT" : "");
}

bool run_log_start(const fs::path& path, std::string_view first_line, std::size_t cap) {
    if (g_tee) return false;
    rotate_run_log(path.parent_path().empty() ? fs::path(".") : path.parent_path());
    auto* t = new Tee;
    if (!t->file.open(path, cap, first_line)) {
        delete t;
        return false;
    }
    const bool out_ok = attach(t, t->legs[0], stdout);
    const bool err_ok = attach(t, t->legs[1], stderr);
    if (!out_ok && !err_ok) {
        delete t;
        return false;
    }
    g_tee = t;
    g_active = true;
    std::atexit(run_log_stop);
    return true;
}

void run_log_stop() {
    Tee* t = g_tee;
    if (!t) return;
    g_active = false;
    detach(t->legs[0]);
    detach(t->legs[1]);
    g_tee = nullptr;
    t->file.close();
    delete t;
}

bool run_log_active() { return g_active; }

}  // namespace goc::game
