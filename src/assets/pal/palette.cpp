#include "assets/pal/palette.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "data/xtx/token_file.h"

namespace goc::assets {

std::optional<Palette> Palette::parse_jasc(const std::vector<std::uint8_t>& bytes) {
    // 0x62CB30: three skip-line reads (0x701A40), then 256 x (byte r, byte g,
    // byte b) through the int reader (0x701E00). No "JASC-PAL" check and the count line is
    // ignored; a read that fails stores 0 (index 0 stays the transparent key).
    data::TokenFile tf(bytes);
    for (int i = 0; i < 3; ++i) (void)tf.skip_line();
    Palette pal;
    for (std::size_t i = 0; i < 256; ++i) {
        std::uint8_t r = 0, g = 0, b = 0;
        (void)tf.read_byte(r);
        (void)tf.read_byte(g);
        (void)tf.read_byte(b);
        Rgba c;
        c.r = r;
        c.g = g;
        c.b = b;
        c.a = (i == 0) ? 0 : 255;  // index 0 = transparent
        pal.entries_[i] = c;
    }
    return pal;
}

std::optional<Palette> Palette::load_jasc(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return parse_jasc(bytes);
}

}  // namespace goc::assets
