#include "game/update_check.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

#include "game/app.h"
#include "game/settings.h"
#include "platform/update_check.h"

#ifndef GOC_VERSION_STRING
#define GOC_VERSION_STRING "0.0"
#endif

namespace goc::game {

namespace update_check {

namespace {

std::size_t skip_ws(std::string_view s, std::size_t i) {
    while (i < s.size() &&
           (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        ++i;
    return i;
}

void put_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

bool hex4(std::string_view s, std::size_t i, unsigned& v) {
    if (i + 4 > s.size()) return false;
    v = 0;
    for (std::size_t k = i; k < i + 4; ++k) {
        const char c = s[k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
        else return false;
    }
    return true;
}

// s[i] == '"': decodes the string into `out` and leaves i past the closing
// quote. false on a malformed or unterminated string.
bool read_string(std::string_view s, std::size_t& i, std::string& out) {
    out.clear();
    ++i;
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (i >= s.size()) return false;
        const char e = s[i++];
        switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(s, i, cp)) return false;
                i += 4;
                if (cp >= 0xD800 && cp < 0xDC00) {   // a surrogate pair
                    unsigned lo = 0;
                    if (i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u' &&
                        hex4(s, i + 2, lo) && lo >= 0xDC00 && lo < 0xE000) {
                        i += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        cp = '?';
                    }
                } else if (cp >= 0xDC00 && cp < 0xE000) {
                    cp = '?';
                }
                put_utf8(out, cp);
                break;
            }
            default: return false;
        }
    }
    return false;
}

bool url_chars_ok(std::string_view u) {
    for (const char c : u) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                        c == '_' || c == '~' || c == '/' || c == ':' ||
                        c == '%' || c == '+';
        if (!ok) return false;
    }
    return true;
}

// The page a note opens: this repository's release page, else its
// releases/latest page.
std::string safe_release_url(std::string_view u) {
    const std::string_view prefix = kReleasePrefix;
    if (u.size() > prefix.size() && u.substr(0, prefix.size()) == prefix &&
        u.size() < 512 && url_chars_ok(u))
        return std::string(u);
    return kLatestPage;
}

}  // namespace

const char* built_in_version() { return GOC_VERSION_STRING; }

std::optional<std::vector<int>> parse_version(std::string_view tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.remove_prefix(1);
    if (tag.empty()) return std::nullopt;
    std::vector<int> parts;
    int value = 0, digits = 0;
    for (std::size_t i = 0; i <= tag.size(); ++i) {
        if (i == tag.size() || tag[i] == '.') {
            if (digits == 0 || parts.size() >= 4) return std::nullopt;
            parts.push_back(value);
            value = 0;
            digits = 0;
            continue;
        }
        const char c = tag[i];
        if (c < '0' || c > '9' || digits >= 6) return std::nullopt;
        value = value * 10 + (c - '0');
        ++digits;
    }
    return parts;
}

int compare_versions(const std::vector<int>& a, const std::vector<int>& b) {
    const std::size_t n = a.size() > b.size() ? a.size() : b.size();
    for (std::size_t i = 0; i < n; ++i) {
        const int x = i < a.size() ? a[i] : 0;
        const int y = i < b.size() ? b[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool is_newer(std::string_view tag, std::string_view current) {
    const auto t = parse_version(tag);
    const auto c = parse_version(current);
    return t && c && compare_versions(*t, *c) > 0;
}

std::string display_version(std::string_view tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.remove_prefix(1);
    return std::string(tag);
}

std::optional<std::string> json_top_level_string(std::string_view json,
                                                 std::string_view key) {
    std::size_t i = skip_ws(json, 0);
    if (i >= json.size() || json[i] != '{') return std::nullopt;
    ++i;
    int depth = 1;
    bool want_key = true;
    std::string str;
    while (i < json.size()) {
        const char c = json[i];
        if (c == '"') {
            if (!read_string(json, i, str)) return std::nullopt;
            if (depth == 1 && want_key) {
                const std::size_t j = skip_ws(json, i);
                if (j >= json.size() || json[j] != ':') return std::nullopt;
                i = j + 1;
                want_key = false;
                if (str == key) {
                    std::size_t v = skip_ws(json, i);
                    if (v >= json.size() || json[v] != '"') return std::nullopt;
                    std::string value;
                    if (!read_string(json, v, value)) return std::nullopt;
                    return value;
                }
            }
            continue;
        }
        if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            if (--depth == 0) return std::nullopt;
        } else if (c == ',' && depth == 1) {
            want_key = true;
        }
        ++i;
    }
    return std::nullopt;
}

std::optional<Release> parse_release(long status, std::string_view body) {
    if (status != 200) return std::nullopt;
    const auto tag = json_top_level_string(body, "tag_name");
    if (!tag || !parse_version(*tag)) return std::nullopt;
    const auto url = json_top_level_string(body, "html_url");
    return Release{*tag, safe_release_url(url ? std::string_view(*url) : "")};
}

bool check_due(std::int64_t now, std::int64_t last) {
    return last <= 0 || now < last || now - last >= kInterval;
}

std::string user_agent(std::string_view version) {
    return "OpenGangsters/" + std::string(version);
}

}  // namespace update_check

bool update_check_allowed(const AppConfig& cfg) {
    return cfg.dump_png.empty() && cfg.dump_menu_png.empty() &&
           cfg.dump_portraits_png.empty() && cfg.dump_clipboard_png.empty() &&
           cfg.dump_help_topic < 0 && cfg.dump_citygen.empty() &&
           cfg.qa_script.empty() && !cfg.autoplay && !cfg.new_game &&
           cfg.fixed_dt <= 0.0 && cfg.max_frames <= 0 && cfg.shot_after <= 0;
}

struct UpdateChecker::Pending {
    std::mutex m;
    bool done = false;
    Reply reply;
};

UpdateChecker::Deps UpdateChecker::system_deps(std::string version) {
    Deps d;
    d.now = [] {
        return static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
    };
    d.fetch = [ua = update_check::user_agent(version)] {
        const platform::HttpsReply r = platform::https_get(
            update_check::kHost, update_check::kPath, ua, update_check::kAccept,
            update_check::kTimeoutMs, update_check::kMaxBody);
        return Reply{r.ok, r.status, r.body};
    };
    d.run_async = [](std::function<void()> fn) {
        // Detached: the game never waits for it (a slow or dead network
        // cannot hold up a frame or the exit); it owns its shared slot.
        std::thread(std::move(fn)).detach();
    };
    return d;
}

UpdateChecker::UpdateChecker(Settings& settings, std::string version, Deps deps)
    : settings_(settings), version_(std::move(version)), deps_(std::move(deps)) {}

UpdateConsent UpdateChecker::consent() const {
    if (!settings_.has(update_check::kKeyConsent)) return UpdateConsent::Unasked;
    return settings_.get_int(update_check::kKeyConsent, 0) == 1 ? UpdateConsent::Yes
                                                               : UpdateConsent::No;
}

void UpdateChecker::set_consent(bool yes) {
    settings_.set_int(update_check::kKeyConsent, yes ? 1 : 0);
    std::printf("[update] update check %s\n", yes ? "on" : "off");
    if (yes) maybe_start();
}

bool UpdateChecker::maybe_start() { return start(true); }
bool UpdateChecker::start_now() { return start(false); }

bool UpdateChecker::start(bool gated) {
    if ((gated && consent() != UpdateConsent::Yes) || pending_ || !deps_.now ||
        !deps_.run_async)
        return false;
    const std::int64_t now = deps_.now();
    const std::string last_s = settings_.get_str(update_check::kKeyLast, "");
    const std::int64_t last = std::strtoll(last_s.c_str(), nullptr, 10);
    if (gated && !update_check::check_due(now, last)) return false;
    settings_.set_str(update_check::kKeyLast, std::to_string(now));
    auto p = std::make_shared<Pending>();
    pending_ = p;
    ++started_;
    deps_.run_async([p, fetch = deps_.fetch] {
        Reply r = fetch ? fetch() : Reply{};
        const std::lock_guard<std::mutex> lock(p->m);
        p->reply = std::move(r);
        p->done = true;
    });
    return true;
}

void UpdateChecker::poll() {
    if (!pending_) return;
    Reply r;
    {
        const std::lock_guard<std::mutex> lock(pending_->m);
        if (!pending_->done) return;
        r = std::move(pending_->reply);
    }
    pending_.reset();
    ++finished_;
    if (!r.ok) {
        outcome_ = Outcome::Failed;
        std::printf("[update] no answer from GitHub (offline?)\n");
        return;
    }
    const auto rel = update_check::parse_release(r.status, r.body);
    if (!rel) {
        outcome_ = Outcome::Failed;
        std::printf("[update] GitHub answered %ld without a release tag\n", r.status);
        return;
    }
    outcome_ = update_check::is_newer(rel->tag, version_) ? Outcome::Newer : Outcome::Current;
    settings_.set_str(update_check::kKeyTag, rel->tag);
    settings_.set_str(update_check::kKeyUrl, rel->url);
    std::printf("[update] latest release %s (running %s)%s\n", rel->tag.c_str(),
                version_.c_str(),
                update_check::is_newer(rel->tag, version_) ? " - newer" : "");
}

std::optional<UpdateChecker::Notice> UpdateChecker::notice() const {
    if (consent() != UpdateConsent::Yes && outcome_ != Outcome::Newer) return std::nullopt;
    const std::string tag = settings_.get_str(update_check::kKeyTag, "");
    if (!update_check::is_newer(tag, version_)) return std::nullopt;
    Notice n;
    n.version = update_check::display_version(tag);
    n.url = update_check::safe_release_url(settings_.get_str(update_check::kKeyUrl, ""));
    return n;
}

}  // namespace goc::game
