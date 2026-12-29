// The retail file-buffer object's token readers (0x701200 object; data at +4,
// position +8, size +0x10), ported function by function so every table loader can run
// retail's read sequence instead of its own line parser. Header-only (the palette loader
// in goc_assets uses it too).
//
//   0x701280  read n bytes: `if (size < pos + n) return 0;` copy, pos += n (a failed read
//             moves nothing and leaves the caller's byte untouched).
//   0x701870  seek: pos = a2.
//   0x701910  skip whitespace (CR LF SP TAB) and '#' comments (thunk 0x403639).
//   0x701C60  read int (thunk 0x4063DE); 0x701DA0 / 0x701E00 keep the low 16 / 8 bits.
//   0x701B70  read string (thunk 0x406483): ends at CR, LF or TAB, spaces kept.
//   0x701A40  skip line (thunk 0x40317F).
// Every reader returns retail's ok bit. There is no line structure: whitespace is CR / LF /
// SP / TAB, '#' is a comment only at a token start, and a failed read stores 0 / "".
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace goc::data {

class TokenFile {
public:
    TokenFile(const std::uint8_t* data, std::size_t size) : d_(data), n_(size) {}
    explicit TokenFile(const std::vector<std::uint8_t>& v) : d_(v.data()), n_(v.size()) {}
    explicit TokenFile(const std::string& s)
        : d_(reinterpret_cast<const std::uint8_t*>(s.data())), n_(s.size()) {}

    std::size_t pos() const { return pos_; }
    std::size_t size() const { return n_; }
    void seek(std::size_t p) { pos_ = p; }   // 0x701870
    void back1() { pos_ = pos_ ? pos_ - 1 : 0; }   // `seek(pos - 1)` (retail wraps at 0)

    // 0x701280 (n = 1): false at the end, `out` and the position unchanged.
    bool read1(std::uint8_t& out) {
        if (n_ < pos_ + 1) return false;
        out = d_[pos_];
        ++pos_;
        return true;
    }

    // 0x701910: returns the ok bit.
    bool skip_comments() {
        std::uint8_t v7 = 0, v6 = 0;
        bool i = read1(v7);
        while (is_ws(v7) && i) i &= read1(v7);
        if (v7 == '#') {
            bool v3 = read1(v6);
            // B77: the file ends on the '#'. The original steps back onto it and recurses for ever.
            if (!v3) return false;
            bool again = v6 == 13;   // LABEL_14: a CR right after '#'
            if (!again) {
                do {
                    if (v6 == 10) break;
                    if (!v3) break;
                    v3 &= read1(v6);
                } while (v6 != 13);
                again = v6 == 13;
            }
            if (again) v3 &= read1(v6);   // eats the LF (or a CR-only file's next character)
            bool j = read1(v7) && v3 && i;
            while (is_ws(v7) && j) j &= read1(v7);
            back1();
            return skip_comments() && j;   // 0x403639 recursion, `& j`
        }
        back1();
        return i;
    }

    // 0x701C60. `out` is 0 first (L12).
    bool read_int(std::int32_t& out) {
        bool v3 = false, neg = false;
        out = 0;
        std::uint8_t v8 = 0;
        const bool v4 = skip_comments();
        bool v5 = read1(v8) && v4;
        if (v5)
            while (is_ws(v8) && v5) v5 &= read1(v8);
        if (v8 == '-') {
            neg = true;
            v5 &= read1(v8);
        }
        if (v5 && v8 != 13) {
            do {
                if (v8 == 10 || v8 == 32 || v8 == 9 || !v5) break;
                if (v8 < '0' || v8 > '9') {
                    v5 = false;   // the character is consumed
                } else {
                    v3 = true;
                    out = static_cast<std::int32_t>(static_cast<std::uint32_t>(out) * 10u + v8 - '0');
                    v5 &= read1(v8);
                }
            } while (v8 != 13);
        }
        if (v3) {
            if (neg) out = -out;
            v5 = true;
        }
        if (v5) {
            while (is_ws(v8) && v5) v5 &= read1(v8);
            v5 = true;
            back1();
        }
        return v5;
    }

    bool read_short(std::int16_t& out) {   // 0x701DA0: the low 16 bits
        std::int32_t v = 0;
        const bool ok = read_int(v);
        out = static_cast<std::int16_t>(v);
        return ok;
    }
    bool read_byte(std::uint8_t& out) {   // 0x701E00: the low 8 bits
        std::int32_t v = 0;
        const bool ok = read_int(v);
        out = static_cast<std::uint8_t>(v);
        return ok;
    }

    // 0x701B70. No length limit (the callers use fixed buffers).
    bool read_string(std::string& out) {
        out.clear();
        int count = 0;
        std::uint8_t v8 = 0;
        const bool v4 = skip_comments();
        bool v5 = read1(v8) && v4;
        if (v5)
            while (is_ws(v8)) {
                if (!v5) break;
                v5 &= read1(v8);
            }
        if (v5) {
            for (; v8 != 13; v5 &= read1(v8)) {
                if (v8 == 10 || v8 == 9 || !v5) break;
                out.push_back(static_cast<char>(v8));
                ++count;
            }
        }
        if (count > 0) v5 = true;
        if (v5) {
            while (is_ws(v8) && v5) v5 &= read1(v8);
            v5 = true;
            back1();
        }
        return v5;
    }

    // 0x701A40: to CR or LF, plus one more character after a CR.
    bool skip_line() {
        std::uint8_t v4 = 0;
        bool v2 = read1(v4);
        if (v4 == 13) return read1(v4) && v2;
        do {
            if (v4 == 10) break;
            if (!v2) break;
            v2 &= read1(v4);
        } while (v4 != 13);
        if (v4 == 13) return read1(v4) && v2;
        return v2;
    }

private:
    static bool is_ws(std::uint8_t c) { return c == 13 || c == 10 || c == 32 || c == 9; }
    const std::uint8_t* d_;
    std::size_t n_;
    std::size_t pos_ = 0;
};

}  // namespace goc::data
