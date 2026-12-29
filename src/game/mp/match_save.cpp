#include "game/mp/match_save.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

#include "util/path_text.h"

namespace goc::game::mp {

namespace fs = std::filesystem;

namespace {

constexpr char kMagic[4] = {'O', 'G', 'M', 'S'};
// 1 and 2: without MatchSave::out. The even one, a custom game's file, which has its settings and mod
// files behind the city.
constexpr std::uint16_t kVersion = 3, kCustomVersion = 4;
constexpr const char* kSuffix = ".ogm";

std::uint64_t fnv(std::span<const std::uint8_t> b) {
    std::uint64_t h = 1469598103934665603ull;
    for (const std::uint8_t c : b) h = (h ^ c) * 1099511628211ull;
    return h;
}

template <std::size_t N> void put(Writer& w, const std::array<std::uint8_t, N>& a) {
    for (const std::uint8_t c : a) w.put(c);
}
template <std::size_t N> void get(Reader& r, std::array<std::uint8_t, N>& a) {
    for (std::uint8_t& c : a) c = r.get<std::uint8_t>();
}

std::string file_name(std::uint64_t match_id, std::uint32_t week) {
    char s[40];
    std::snprintf(s, sizeof s, "%016llx-%c", static_cast<unsigned long long>(match_id), week % 2 ? 'b' : 'a');
    return s + std::string(kSuffix);
}

bool newer(const MatchSave& a, const MatchSave& b) {
    // By the clock first: a match that was opened again from an earlier week has the smaller tick.
    return a.saved_at != b.saved_at ? a.saved_at > b.saved_at : a.at.tick > b.at.tick;
}

}  // namespace

net::Key32 seat_proof(const net::Key16& key) {
    static constexpr char kFor[] = "OpenGangsters seat 1";
    std::vector<std::uint8_t> m(kFor, kFor + sizeof kFor);
    m.insert(m.end(), key.begin(), key.end());
    net::Key32 out{};
    if (!net::sha256(m, out)) out = {};
    return out;
}

bool read_file(const fs::path& file, std::vector<std::uint8_t>& out) {
    std::ifstream f(file, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto n = static_cast<std::streamoff>(f.tellg());
    if (n < 0 || static_cast<std::uint64_t>(n) > kMaxCityBytes + kMaxModBlock + 65536) return false;
    out.resize(static_cast<std::size_t>(n));
    f.seekg(0);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), n));
}

bool write_file(const fs::path& file, std::span<const std::uint8_t> bytes) {
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    f.close();
    return static_cast<bool>(f);
}

bool write_match_save(const fs::path& dir, const MatchSave& s, std::string& error) {
    Writer w;
    w.out.assign(kMagic, kMagic + 4);
    const bool custom = s.setup.rules.custom();
    w.put(custom ? kCustomVersion : kVersion).put(std::uint64_t{0});   // the check sum, below
    const std::size_t body = w.out.size();
    w.str(s.build).put(s.rules).put(s.saved_at);
    put(w, s.setup);
    for (const std::string& n : s.names) w.str(n);
    for (const auto& p : s.proofs) put(w, p);
    w.put(s.seat);
    put(w, s.key);
    w.put(s.playing).put(s.out);
    put(w, s.at);
    w.bytes(s.city);
    if (custom) {
        put_custom(w, s.setup.rules);
        w.bytes(pack_mod(s.setup.rules.files));
    }
    const std::uint64_t sum = fnv(std::span(w.out).subspan(body));
    std::memcpy(w.out.data() + body - sizeof sum, &sum, sizeof sum);

    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path place = dir / file_name(s.setup.match_id, s.at.week);
    fs::path beside = place;
    beside += ".tmp";
    if (write_file(beside, w.out)) {
        fs::rename(beside, place, ec);
        if (!ec) return true;
    }
    fs::remove(beside, ec);
    error = "The match could not be saved: is the disk full?";
    return false;
}

std::optional<MatchSave> read_match_save(const fs::path& file, bool head_only) {
    std::vector<std::uint8_t> b;
    if (!read_file(file, b) || b.size() < 4 || std::memcmp(b.data(), kMagic, 4) != 0) return std::nullopt;
    Reader r{std::span<const std::uint8_t>(b).subspan(4)};
    const auto version = r.get<std::uint16_t>();
    const auto sum = r.get<std::uint64_t>();
    constexpr std::size_t body = 4 + sizeof version + sizeof sum;
    if (!r.ok() || version < 1 || version > kCustomVersion || fnv(std::span<const std::uint8_t>(b).subspan(body)) != sum)
        return std::nullopt;
    MatchSave s;
    s.build = r.str(80);
    s.rules = r.get<std::uint32_t>();
    s.saved_at = r.get<std::int64_t>();
    get(r, s.setup);
    for (std::string& n : s.names) n = r.str(kNameMax);
    for (auto& p : s.proofs) get(r, p);
    s.seat = r.get<std::uint8_t>();
    get(r, s.key);
    s.playing = r.get<std::uint8_t>();
    if (version >= kVersion) s.out = r.get<std::uint8_t>();
    get(r, s.at);
    const auto city = r.bytes(kMaxCityBytes);
    if (version % 2 == 0) {
        get_custom(r, s.setup.rules);
        if (!unpack_mod(r.bytes(kMaxModBlock), s.setup.rules.files)) return std::nullopt;
        s.setup.rules.files_wanted = 0;
    }
    if (!r.done() || city.empty() || s.setup.match_id == 0 || s.setup.seats.size() != kMaxSeats ||
        !s.setup.rules.valid() || s.seat >= kMaxSeats || !s.setup.seats[s.seat].human)
        return std::nullopt;
    if (!head_only) s.city.assign(city.begin(), city.end());
    return s;
}

std::vector<SavedMatch> list_match_saves(const fs::path& dir) {
    std::map<std::uint64_t, SavedMatch> best;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().extension() != kSuffix) continue;
        auto s = read_match_save(e.path(), true);
        if (!s) {
            std::printf("[mp] damaged saved match: %s\n", util::path_text(e.path().filename()).c_str());
            continue;
        }
        const auto it = best.find(s->setup.match_id);
        if (it == best.end() || newer(*s, it->second.head)) best[s->setup.match_id] = {e.path(), std::move(*s)};
    }
    std::vector<SavedMatch> out;
    for (auto& [id, m] : best) out.push_back(std::move(m));
    std::sort(out.begin(), out.end(), [](const SavedMatch& a, const SavedMatch& b) {
        return a.head.saved_at > b.head.saved_at;
    });
    return out;
}

std::optional<MatchSave> newest_match_save(const fs::path& dir, std::uint64_t match_id, bool head_only) {
    std::optional<MatchSave> best;
    for (const std::uint32_t week : {0u, 1u}) {
        auto s = read_match_save(dir / file_name(match_id, week), head_only);
        if (s && s->setup.match_id == match_id && (!best || newer(*s, *best))) best = std::move(s);
    }
    return best;
}

void remove_match_saves(const fs::path& dir, std::uint64_t match_id) {
    std::error_code ec;
    for (const std::uint32_t week : {0u, 1u}) fs::remove(dir / file_name(match_id, week), ec);
}

// Blocks of {bytes to copy, zeros to add}, both 16 bit, each followed by its bytes.
std::vector<std::uint8_t> squeeze(std::span<const std::uint8_t> b) {
    std::vector<std::uint8_t> out;
    out.reserve(b.size() / 2);
    std::size_t at = 0;
    const auto zeros_at = [&](std::size_t i) {
        std::size_t n = 0;
        while (i + n < b.size() && b[i + n] == 0 && n < 0xFFFF) ++n;
        return n;
    };
    while (at < b.size()) {
        std::size_t end = at, zeros = 0;
        while (end < b.size() && end - at < 0xFFFF) {
            if (b[end] != 0) {
                ++end;
                continue;
            }
            zeros = zeros_at(end);
            if (zeros > 4) break;                // a block's head costs four bytes
            end = std::min(end + std::max<std::size_t>(zeros, 1), at + 0xFFFF);
            zeros = 0;
        }
        for (const std::size_t n : {end - at, zeros}) {
            out.push_back(static_cast<std::uint8_t>(n & 0xFF));
            out.push_back(static_cast<std::uint8_t>(n >> 8));
        }
        out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(end));
        at = end + zeros;
    }
    return out;
}

bool unsqueeze(std::span<const std::uint8_t> p, std::size_t size, std::vector<std::uint8_t>& out) {
    out.clear();
    if (size > kMaxCityBytes) return false;
    out.reserve(size);
    for (std::size_t at = 0; at < p.size();) {
        if (p.size() - at < 4) return false;
        const std::size_t copy = p[at] | (p[at + 1] << 8), zeros = p[at + 2] | (p[at + 3] << 8);
        at += 4;
        if (p.size() - at < copy || size - out.size() < copy + zeros) return false;
        out.insert(out.end(), p.begin() + static_cast<std::ptrdiff_t>(at), p.begin() + static_cast<std::ptrdiff_t>(at + copy));
        out.insert(out.end(), zeros, std::uint8_t{0});
        at += copy;
    }
    return out.size() == size;
}

}  // namespace goc::game::mp
