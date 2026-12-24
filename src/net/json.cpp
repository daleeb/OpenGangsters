#include "net/json.h"

#include <charconv>
#include <cmath>

namespace goc::net {

namespace {

constexpr int kDeepest = 16;

void put_utf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

struct Parser {
    std::string_view s;
    std::size_t at = 0;

    void space() {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r')) ++at;
    }
    bool take(char c) {
        space();
        if (at >= s.size() || s[at] != c) return false;
        ++at;
        return true;
    }
    bool word(std::string_view w) {
        if (s.substr(at, w.size()) != w) return false;
        at += w.size();
        return true;
    }
    bool hex4(std::uint32_t& v) {
        if (at + 4 > s.size()) return false;
        const auto r = std::from_chars(s.data() + at, s.data() + at + 4, v, 16);
        if (r.ec != std::errc{} || r.ptr != s.data() + at + 4) return false;
        at += 4;
        return true;
    }
    bool string(std::string& out) {
        if (!take('"')) return false;
        while (at < s.size()) {
            const char c = s[at++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at >= s.size()) return false;
            switch (s[at++]) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    std::uint32_t c1 = 0, c2 = 0;
                    if (!hex4(c1)) return false;
                    if (c1 >= 0xD800 && c1 < 0xDC00) {
                        if (!word("\\u") || !hex4(c2) || c2 < 0xDC00 || c2 > 0xDFFF) return false;
                        c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                    } else if (c1 >= 0xDC00 && c1 < 0xE000) {
                        return false;
                    }
                    put_utf8(out, c1);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool number(double& v) {
        const std::size_t from = at;
        const auto digit = [&] { return at < s.size() && s[at] >= '0' && s[at] <= '9'; };
        const auto digits = [&] {
            const std::size_t first = at;
            while (digit()) ++at;
            return at > first;
        };
        if (at < s.size() && s[at] == '-') ++at;
        const bool zero = at < s.size() && s[at] == '0';
        if (!digits() || (zero && s[from] == '0' && at - from > 1)) return false;
        if (at < s.size() && s[at] == '.') {
            ++at;
            if (!digits()) return false;
        }
        if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
            ++at;
            if (at < s.size() && (s[at] == '+' || s[at] == '-')) ++at;
            if (!digits()) return false;
        }
        const auto r = std::from_chars(s.data() + from, s.data() + at, v);
        return r.ec == std::errc{} && std::isfinite(v);
    }
    bool value(Json& v, int depth) {
        space();
        if (at >= s.size() || depth > kDeepest) return false;
        switch (s[at]) {
            case '"': v.kind = Json::Kind::string; return string(v.text);
            case 't': v.kind = Json::Kind::boolean; v.flag = true; return word("true");
            case 'f': v.kind = Json::Kind::boolean; return word("false");
            case 'n': return word("null");
            case '[':
                v.kind = Json::Kind::array;
                ++at;
                if (take(']')) return true;
                do {
                    if (!value(v.items.emplace_back(), depth + 1)) return false;
                } while (take(','));
                return take(']');
            case '{':
                v.kind = Json::Kind::object;
                ++at;
                if (take('}')) return true;
                do {
                    auto& m = v.members.emplace_back();
                    if (!string(m.first) || !take(':') || !value(m.second, depth + 1)) return false;
                } while (take(','));
                return take('}');
            default: v.kind = Json::Kind::number; return number(v.number);
        }
    }
};

}  // namespace

const Json& Json::operator[](std::string_view name) const {
    static const Json kNothing;
    for (const auto& [key, v] : members)
        if (key == name) return v;
    return kNothing;
}

std::int64_t Json::integer(std::int64_t other) const {
    constexpr double kExact = 9007199254740992.0;   // 2^53
    if (!is(Kind::number) || number != std::floor(number) || std::abs(number) > kExact) return other;
    return static_cast<std::int64_t>(number);
}

bool parse_json(std::string_view text, Json& out) {
    out = Json{};
    Parser p{text};
    if (p.value(out, 0)) {
        p.space();
        if (p.at == text.size()) return true;
    }
    out = Json{};
    return false;
}

std::string json_quote(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            out += "\\u00";
            out += kHex[u >> 4];
            out += kHex[u & 15];
        } else {
            out += c;
        }
    }
    return out + "\"";
}

}  // namespace goc::net
