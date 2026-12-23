#include "game/install_paths.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "platform/vfs/vfs.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdint>
#endif

namespace goc::game {
namespace fs = std::filesystem;

namespace {
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

fs::path utf8_path(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// "C:\Games\Gangsters\" -> "C:\Games\Gangsters"; a drive root keeps its slash.
std::string_view drop_trailing_separators(std::string_view s) {
    while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.remove_suffix(1);
    return s;
}
}  // namespace

std::optional<fs::path> parse_installed_ini(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    while (!text.empty()) {
        const std::size_t eol = text.find('\n');
        std::string_view line = trim(text.substr(0, eol));
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        if (line.empty() || line.front() == '#' || line.front() == ';' ||
            line.front() == '[')
            continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        if (!iequals(trim(line.substr(0, eq)), "GameRoot")) continue;
        std::string_view value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        value = drop_trailing_separators(value);
        if (value.empty()) return std::nullopt;
        return utf8_path(value);
    }
    return std::nullopt;
}

bool looks_like_gangsters(const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return false;
    const platform::Vfs vfs(dir);
    return vfs.resolve("Graphics/game.pal") &&
           vfs.resolve("Graphics/Map Graphics/locations.tyl") &&
           vfs.resolve("Graphics/Map Graphics/locations.dat");
}

std::optional<fs::path> first_gangsters_dir(const std::vector<fs::path>& candidates) {
    for (const auto& c : candidates)
        if (looks_like_gangsters(c)) return c;
    return std::nullopt;
}

std::optional<fs::path> gangsters_dir_in(const fs::path& picked) {
    if (picked.empty()) return std::nullopt;
    return first_gangsters_dir({picked, picked / "Gangsters", picked / "app"});
}

bool in_app_bundle(const fs::path& exe_dir) {
    const fs::path contents = exe_dir.parent_path();
    return exe_dir.filename() == "MacOS" && contents.filename() == "Contents" &&
           contents.parent_path().extension() == ".app";
}

bool write_installed_marker(const fs::path& dir, const fs::path& game_root) {
    if (dir.empty() || game_root.empty()) return false;
    const std::u8string u = game_root.u8string();
    std::ofstream f(dir / kInstalledIniName, std::ios::binary | std::ios::trunc);
    f << "GameRoot=";
    f.write(reinterpret_cast<const char*>(u.data()), static_cast<std::streamsize>(u.size()));
    f << "\n";
    f.close();
    return !f.fail();
}

std::optional<fs::path> read_installed_marker(const fs::path& dir) {
    if (dir.empty()) return std::nullopt;
    std::ifstream f(dir / kInstalledIniName, std::ios::binary);
    if (!f) return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return parse_installed_ini(text).value_or(fs::path{});
}

#ifdef _WIN32
fs::path exe_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf).parent_path();
}

namespace {
std::optional<std::wstring> reg_string(HKEY root, const wchar_t* subkey, const wchar_t* value) {
    const DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_SUBKEY_WOW6432KEY;
    DWORD bytes = 0;
    if (RegGetValueW(root, subkey, value, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return std::nullopt;
    std::wstring s(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, value, flags, nullptr, s.data(), &bytes) != ERROR_SUCCESS)
        return std::nullopt;
    s.resize(bytes / sizeof(wchar_t));
    while (!s.empty() && s.back() == L'\0') s.pop_back();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return std::nullopt;
    return s;
}
}  // namespace

std::vector<fs::path> registry_game_dirs() {
    struct Source {
        const wchar_t* subkey;
        const wchar_t* value;
    };
    static constexpr Source kSources[] = {
        {L"SOFTWARE\\GOG.com\\GOGGANGSTERS", L"PATH"},
        {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Gangsters_is1",
         L"InstallLocation"},
        {L"SOFTWARE\\Hothouse\\Gangsters", L"PATH"},
    };
    std::vector<fs::path> out;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (const auto& src : kSources)
            if (auto s = reg_string(root, src.subkey, src.value)) out.emplace_back(*s);
    return out;
}

fs::path user_data_dir() {
    PWSTR raw = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw)
        out = fs::path(raw) / L"OpenGangsters";
    CoTaskMemFree(raw);
    return out;
}
#else
fs::path exe_dir() {
    std::error_code ec;
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);   // asks for the length, NUL included
    std::string buf(size, '\0');
    if (size == 0 || _NSGetExecutablePath(buf.data(), &size) != 0) return {};
    const fs::path p = fs::canonical(fs::path(buf.c_str()), ec);
#else
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
#endif
    return ec ? fs::path{} : p.parent_path();
}

// No registry off Windows: the usual places a Linux player keeps a copy of
// the game instead. GOG's Gangsters is a Windows game, so it arrives either
// unpacked from the GOG installer (innoextract), inside a Wine prefix, or
// copied over from a Windows install.
std::vector<fs::path> registry_game_dirs() {
    std::vector<fs::path> out;
    if (const char* env = std::getenv("OPENGANGSTERS_GAME_ROOT"); env && *env)
        out.emplace_back(env);
    const fs::path exe = exe_dir();
    if (!exe.empty()) {
        out.push_back(exe / "Gangsters");
        out.push_back(exe.parent_path() / "Gangsters");
        // <folder>/OpenGangsters.app/Contents/MacOS: the folder holding the app.
        if (in_app_bundle(exe))
            out.push_back(exe.parent_path().parent_path().parent_path() / "Gangsters");
    }
    const fs::path data = user_data_dir();
    if (!data.empty()) out.push_back(data / "Gangsters");
    const char* home = std::getenv("HOME");
    if (home && *home) {
        const fs::path h(home);
        out.push_back(h / "GOG Games" / "Gangsters");
        out.push_back(h / "Games" / "Gangsters");
        out.push_back(h / "Games" / "gog" / "gangsters-organized-crime");
        out.push_back(h / "Gangsters");
    }
    std::vector<fs::path> prefixes;
    if (const char* wp = std::getenv("WINEPREFIX"); wp && *wp) prefixes.emplace_back(wp);
    if (home && *home) prefixes.push_back(fs::path(home) / ".wine");
#if defined(__APPLE__)
    // CrossOver keeps one Wine prefix per bottle.
    if (home && *home) {
        std::error_code ec;
        const fs::path bottles =
            fs::path(home) / "Library" / "Application Support" / "CrossOver" / "Bottles";
        for (fs::directory_iterator it(bottles, ec), end; !ec && it != end; it.increment(ec))
            prefixes.push_back(it->path());
    }
#endif
    for (const fs::path& p : prefixes) {
        out.push_back(p / "drive_c" / "Program Files (x86)" / "GOG.com" / "Gangsters");
        out.push_back(p / "drive_c" / "Program Files" / "GOG.com" / "Gangsters");
        out.push_back(p / "drive_c" / "GOG Games" / "Gangsters");
    }
    return out;
}

fs::path user_data_dir() {
#if defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / "Library" / "Application Support" / "OpenGangsters";
    return {};
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return fs::path(xdg) / "OpenGangsters";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".local" / "share" / "OpenGangsters";
    return {};
#endif
}
#endif

void adopt_legacy_data_dir(const fs::path& data) {
    if (data.empty()) return;
    std::error_code ec;
    if (fs::exists(data, ec) || ec) return;
    const fs::path legacy = data.parent_path() / "OpenGOC";
    if (!fs::is_directory(legacy, ec) || ec) return;
    fs::rename(legacy, data, ec);
}

}  // namespace goc::game
