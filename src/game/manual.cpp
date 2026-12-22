#include "game/manual.h"

#include <cstdlib>
#include <system_error>
#include <utility>

#include "game/input_router.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/update_check.h"
#include "platform/shell_open.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

std::string manual_failed_banner(bool log_active) {
    std::string s = kManualFailedBanner;
    if (log_active) s += "\nSEE LOG.TXT IN THE SAVES FOLDER";
    return s;
}

std::string path_utf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

namespace {

bool unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

bool drive_letter(std::string_view p) {
    return p.size() >= 2 && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
           p[1] == ':';
}

}  // namespace

std::string manual_file_url(std::string_view utf8_path, bool windows) {
    std::string p(utf8_path);
    std::string out = "file://";
    if (windows) {
        for (char& c : p)
            if (c == '\\') c = '/';
        // Extended-length spellings: "//?/UNC/host/share" and "//?/C:/".
        if (p.rfind("//?/UNC/", 0) == 0) p = "//" + p.substr(8);
        else if (p.rfind("//?/", 0) == 0) p = p.substr(4);
        if (p.rfind("//", 0) == 0) {
            p = p.substr(2);   // UNC: the host follows "file://" directly
        } else {
            out += '/';
            if (drive_letter(p)) {
                out += p[0];
                out += ':';
                p = p.substr(2);
            }
        }
    } else if (p.empty() || p[0] != '/') {
        out += '/';
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (const char ch : p) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (unreserved(c) || c == '/' || (windows && c >= 0x80)) {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0xF];
        }
    }
    return out;
}

std::string manual_file_url(const std::filesystem::path& abs_path) {
#if defined(_WIN32)
    return manual_file_url(path_utf8(abs_path), true);
#else
    return manual_file_url(path_utf8(abs_path), false);
#endif
}

ManualLookup find_manual(const platform::Vfs& vfs) {
    ManualLookup r;
    for (const char* name : kManualNames) {
        r.tried.push_back(path_utf8(vfs.root() / name));
        if (std::optional<std::filesystem::path> hit = vfs.resolve(name)) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(*hit, ec)) continue;
            std::filesystem::path abs = std::filesystem::absolute(*hit, ec);
            r.path = (ec ? *hit : abs).lexically_normal();
            return r;
        }
    }
    return r;
}

bool manual_open_allowed(const AppConfig& cfg) { return update_check_allowed(cfg); }

bool manual_open_staged() {
#if defined(_MSC_VER)
    char v[8] = {};
    std::size_t len = 0;
    if (getenv_s(&len, v, sizeof(v), "GOC_MANUAL_STAGE") != 0 || len == 0) return false;
    return std::string(v) == "1";
#else
    const char* v = std::getenv("GOC_MANUAL_STAGE");
    return v && std::string(v) == "1";
#endif
}

bool manual_edit_has_keyboard(bool in_menu, int menu_focus_id, const ui::book::BookState& book) {
    if (in_menu) return menu_focus_id != 0;
    return book.open && (ui::book::clipboard_has_keyboard(book) ||
                         ui::book::team_line_has_keyboard(book) ||
                         ui::book::save_name_has_keyboard(book) ||
                         ui::book::setup_has_keyboard(book.setup));
}

bool manual_key_pressed(const ActionFrame& act, bool edit_has_keyboard) {
    return !edit_has_keyboard && act.fired(Action::OpenManual);
}

ManualOpener::ManualOpener(bool live, OpenFn open) : live_(live), open_(std::move(open)) {
    if (!open_) open_ = [](const std::string& url, std::string& error) {
        return platform::open_file_url(url, error);
    };
}

ManualOpener::Result ManualOpener::press(const platform::Vfs& vfs, double now_s,
                                         bool log_active) {
    Result r;
    if (pressed_ && now_s - last_press_ < kDebounceS && now_s >= last_press_) return r;
    pressed_ = true;
    last_press_ = now_s;

    const ManualLookup look = find_manual(vfs);
    if (!look.path) {
        r.outcome = Outcome::Missing;
        r.banner = kManualMissingBanner;
        r.log = "[manual] F9: no Manual.pdf in the game folder - tried ";
        for (std::size_t i = 0; i < look.tried.size(); ++i)
            r.log += (i ? ", " : "") + look.tried[i];
        r.log += " (names matched without case)";
        return r;
    }
    r.url = manual_file_url(*look.path);
    if (!live_) {
        r.outcome = Outcome::WouldOpen;
        would_open_.push_back(r.url);
        r.log = "[manual] F9: would open " + r.url +
                " (guarded: tests, QA scripts, dumps and autoplay never open it)";
        return r;
    }
    ++open_calls_;
    std::string err;
    if (open_(r.url, err)) {
        r.outcome = Outcome::Opened;
        r.log = "[manual] F9: opened " + r.url;
        return r;
    }
    r.outcome = Outcome::OpenFailed;
    r.banner = manual_failed_banner(log_active);
    r.log = "[manual] F9: could not open " + path_utf8(*look.path) + " as " + r.url + ": " +
            (err.empty() ? std::string("no reason given") : err);
    return r;
}

}  // namespace goc::game
