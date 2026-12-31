#pragma once

#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

namespace goc::util {

// An optional minus, digits with at most one point, and an optional exponent.
inline bool is_decimal(std::string_view s) {
    std::size_t at = 0;
    const auto digits = [&] {
        const std::size_t first = at;
        while (at < s.size() && s[at] >= '0' && s[at] <= '9') ++at;
        return at - first;
    };
    if (at < s.size() && s[at] == '-') ++at;
    std::size_t count = digits();
    if (at < s.size() && s[at] == '.') {
        ++at;
        count += digits();
    }
    if (count == 0) return false;
    if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
        ++at;
        if (at < s.size() && (s[at] == '+' || s[at] == '-')) ++at;
        if (digits() == 0) return false;
    }
    return at == s.size();
}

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
    if constexpr (std::is_floating_point_v<T>) {
        // Apple's library has no std::from_chars for decimals, so every system
        // reads them through a stream in the C locale.
        if (!is_decimal(token)) return false;
        std::istringstream in{std::string(token)};
        in.imbue(std::locale::classic());
        if (!(in >> parsed) || !std::isfinite(parsed)) return false;
        // Too small to hold is out of range too, not zero.
        const auto mantissa = token.substr(0, token.find_first_of("eE"));
        if (parsed == T{} && mantissa.find_first_of("123456789") != mantissa.npos) return false;
    } else {
        const auto* begin = token.data();
        const auto* last = begin + token.size();
        const auto [end, error] = std::from_chars(begin, last, parsed);
        if (error != std::errc{} || end != last) return false;
    }
    out = parsed;
    return true;
}

inline int int_or(std::string_view token, int fallback) {
    int value = fallback;
    return parse_number(token, value) ? value : fallback;
}

}  // namespace goc::util
