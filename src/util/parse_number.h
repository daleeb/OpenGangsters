#pragma once

#include <charconv>
#include <cmath>
#include <string_view>
#include <type_traits>

namespace goc::util {

// Config and command-line tokens. A malformed or out-of-range token never
// supplies a partial value. The caller chooses the context's fallback.
template<class T>
bool parse_number(std::string_view token, T& out) {
    constexpr std::string_view space = " \r\n\t";
    const auto first = token.find_first_not_of(space);
    if (first == token.npos) return false;
    token = token.substr(first, token.find_last_not_of(space) - first + 1);
    if (token.front() == '+') {
        token.remove_prefix(1);
        if (token.empty() || token.front() == '-') return false;
    }
    T parsed{};
    const auto* begin = token.data();
    const auto* last = begin + token.size();
    const auto [end, error] = std::from_chars(begin, last, parsed);
    if (error != std::errc{} || end != last) return false;
    if constexpr (std::is_floating_point_v<T>)
        if (!std::isfinite(parsed)) return false;
    out = parsed;
    return true;
}

inline int int_or(std::string_view token, int fallback) {
    int value = fallback;
    return parse_number(token, value) ? value : fallback;
}

}  // namespace goc::util
