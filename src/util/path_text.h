// A path as text and back. On Windows std::filesystem's own string() and path(std::string) go through the PC's
// character set and throw for a letter it lacks. Here the text is UTF-8 on every system.
#pragma once

#include <exception>
#include <filesystem>
#include <string>
#include <string_view>

namespace goc::util {

// Text that is not UTF-8 (an argument on Windows' command line) is taken as the system's own.
inline std::filesystem::path text_path(std::string_view text) {
    try {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    } catch (const std::exception&) {
        try {
            return std::filesystem::path(std::string(text));
        } catch (const std::exception&) {
            return {};
        }
    }
}

// Empty when the name is no text at all: Windows allows half a character in one.
inline std::string path_text(const std::filesystem::path& p) {
    try {
        const std::u8string u = p.u8string();
        return std::string(u.begin(), u.end());
    } catch (const std::exception&) {
        return {};
    }
}

}  // namespace goc::util
