// Reading and quoting JSON, for the online lobby's messages. They come from the internet:
// nesting is limited, and anything malformed is refused as a whole.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace goc::net {

struct Json {
    enum class Kind : std::uint8_t { null, boolean, number, string, array, object };
    Kind kind = Kind::null;
    bool flag = false;
    double number = 0.0;
    std::string text;                                // string: UTF-8
    std::vector<Json> items;                         // array
    std::vector<std::pair<std::string, Json>> members;

    // Every lookup answers with a null value when there is nothing of that name.
    const Json& operator[](std::string_view name) const;
    bool is(Kind k) const { return kind == k; }
    // The whole number, or `other` when it is not one.
    std::int64_t integer(std::int64_t other = 0) const;
    bool truth(bool other = false) const { return is(Kind::boolean) ? flag : other; }
};

// False on any error, with `out` null.
bool parse_json(std::string_view text, Json& out);
// "text" with quotes and escapes.
std::string json_quote(std::string_view text);

}  // namespace goc::net
