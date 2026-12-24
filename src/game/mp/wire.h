// Reading and writing messages between PCs. Little-endian, no padding. A Reader never reads
// past its end: the first field that does not fit fails it, and everything after reads as zero.
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace goc::game::mp {

class Writer {
public:
    std::vector<std::uint8_t> out;

    template <class T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
    Writer& put(T v) {
        std::uint8_t raw[sizeof(T)];
        std::memcpy(raw, &v, sizeof(T));
        out.insert(out.end(), raw, raw + sizeof(T));
        return *this;
    }
    Writer& bytes(std::span<const std::uint8_t> v) {
        put(static_cast<std::uint32_t>(v.size()));
        out.insert(out.end(), v.begin(), v.end());
        return *this;
    }
    Writer& str(const std::string& s) {
        return bytes({reinterpret_cast<const std::uint8_t*>(s.data()), s.size()});
    }
};

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> b) : b_(b) {}

    template <class T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
    T get() {
        T v{};
        if (!take(sizeof(T))) return v;
        if constexpr (std::is_same_v<T, bool>) v = b_[at_ - 1] != 0;
        else std::memcpy(&v, b_.data() + at_ - sizeof(T), sizeof(T));
        return v;
    }
    // A run of bytes no longer than `most`; longer fails the message.
    std::span<const std::uint8_t> bytes(std::size_t most) {
        const auto n = get<std::uint32_t>();
        if (n > most || !take(n)) {
            ok_ = false;
            return {};
        }
        return b_.subspan(at_ - n, n);
    }
    // Text to show: control characters are dropped.
    std::string str(std::size_t most) {
        std::string s;
        for (const std::uint8_t c : bytes(most))
            if (c >= 32 && c != 127) s.push_back(static_cast<char>(c));
        return s;
    }
    // How many items follow, at most `most`.
    std::size_t count(std::size_t most) {
        const auto n = get<std::uint16_t>();
        if (n > most) ok_ = false;
        return ok_ ? n : 0;
    }
    bool ok() const { return ok_; }
    bool done() const { return ok_ && at_ == b_.size(); }   // the whole message and nothing after it

private:
    bool take(std::size_t n) {
        if (!ok_ || b_.size() - at_ < n) {
            ok_ = false;
            return false;
        }
        at_ += n;
        return true;
    }
    std::span<const std::uint8_t> b_;
    std::size_t at_ = 0;
    bool ok_ = true;
};

}  // namespace goc::game::mp
