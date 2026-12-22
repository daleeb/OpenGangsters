#include "data/xtx/vehicle_script.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::data {

namespace {

struct Reader {
    const std::vector<std::uint8_t>& d;
    std::size_t p = 0;
    bool ok = true;
    bool skip(std::size_t n) {
        if (!ok || p + n > d.size()) return ok = false;
        p += n;
        return true;
    }
    std::uint8_t u8() {
        if (!ok || p + 1 > d.size()) { ok = false; return 0; }
        return d[p++];
    }
    std::uint16_t u16() {
        if (!ok || p + 2 > d.size()) { ok = false; return 0; }
        const std::uint16_t v = static_cast<std::uint16_t>(d[p] | (d[p + 1] << 8));
        p += 2;
        return v;
    }
};

// Component-wise case-insensitive resolve (Windows rule; Linux needs it).
std::filesystem::path resolve_ci(std::filesystem::path base, std::initializer_list<const char*> parts) {
    namespace fs = std::filesystem;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    for (const char* part : parts) {
        std::error_code ec;
        fs::path direct = base / part;
        if (fs::exists(direct, ec)) { base = direct; continue; }
        bool found = false;
        for (const auto& e : fs::directory_iterator(base, ec)) {
            if (lower(e.path().filename().string()) == lower(part)) { base = e.path(); found = true; break; }
        }
        if (!found) return base / part;
    }
    return base;
}

}  // namespace

std::optional<VehicleScriptTable> VehicleScriptTable::parse(const std::vector<std::uint8_t>& bytes) {
    Reader r{bytes};
    VehicleScriptTable t;
    const std::uint16_t count = r.u16();
    if (!r.ok) return std::nullopt;
    t.scripts.resize(count);
    for (auto& sc : t.scripts) {
        // 0x6A4AC0: 4, 4, 1, 1, eleven 4-byte, five 1-byte reads into a scratch (59 bytes).
        if (!r.skip(59)) return std::nullopt;
        const std::uint16_t step_count = r.u16();
        if (!r.ok || !r.skip(0)) return std::nullopt;
        const std::size_t name_at = r.p;
        if (!r.skip(50)) return std::nullopt;
        const char* nm = reinterpret_cast<const char*>(bytes.data() + name_at);
        std::size_t n = 0;
        while (n < 50 && nm[n] != '\0') ++n;
        sc.name.assign(nm, n);
        sc.steps.resize(step_count);
        for (auto& st : sc.steps) {
            // 0x6A4620: u16 n (+4), u8 turn (+0), u16 len (+2), then n x {u8, u8, u16}.
            const std::uint16_t n_subs = r.u16();
            st.turn = r.u8();
            st.len = r.u16();
            if (!r.ok) return std::nullopt;
            st.subs.resize(n_subs);
            for (auto& s : st.subs) {
                s.op = r.u8();
                s.arg = r.u8();
                s.trigger = r.u16();
            }
            if (!r.ok) return std::nullopt;
        }
    }
    return t;
}

std::optional<VehicleScriptTable> VehicleScriptTable::load(const std::filesystem::path& game_root) {
    const auto path = resolve_ci(game_root, {"Graphics", "VehicleScript.vs"});
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse(bytes);
}

const std::array<std::int32_t, 33>& vehicle_tan16() {
    static const std::array<std::int32_t, 33> table = [] {
        std::array<std::int32_t, 33> t{};
        for (int q = 0; q < 33; ++q) {
            const double x = static_cast<double>(q) * 3.1415926536 * 0.0078125;
            t[static_cast<std::size_t>(q)] = static_cast<std::int32_t>(std::tan(x) * 65536.0);  // __ftol: truncate
        }
        return t;
    }();
    return table;
}

const std::array<TrafficTypeRecord, kTrafficTypeRecords>& stock_traffic_type_records() {
    static const std::array<TrafficTypeRecord, kTrafficTypeRecords> bank = [] {
        // Verified against the section 14 of Scene1-10. Car idx 1 differs from 0 / 2 in bytes 4 / 6.
        static const std::uint8_t raw[kTrafficTypeRecords][11] = {
            {0x10, 0x06, 0x04, 0x02, 0x03, 0x04, 0x02, 0x04, 0x18, 0x30, 0x02},
            {0x10, 0x06, 0x04, 0x02, 0x04, 0x04, 0x03, 0x04, 0x18, 0x30, 0x02},
            {0x10, 0x06, 0x04, 0x02, 0x03, 0x04, 0x02, 0x04, 0x18, 0x30, 0x02},
            {0x10, 0x0C, 0x0A, 0x0C, 0x03, 0x03, 0x02, 0x04, 0x18, 0x30, 0x01},
            {0x04, 0x28, 0x28, 0x00, 0x03, 0x03, 0x02, 0x06, 0x20, 0x78, 0x00},
            {0x02, 0x00, 0x00, 0x00, 0x04, 0x04, 0x03, 0x07, 0x30, 0x78, 0x00},
            {0x02, 0x28, 0x00, 0x28, 0x04, 0x04, 0x03, 0x07, 0x30, 0x78, 0x00},
        };
        std::array<TrafficTypeRecord, kTrafficTypeRecords> out{};
        for (std::size_t i = 0; i < kTrafficTypeRecords; ++i) std::memcpy(out[i].b.data(), raw[i], 11);
        return out;
    }();
    return bank;
}

std::array<TrafficTypeRecord, kTrafficTypeRecords> traffic_type_records_from(
    const std::array<std::uint8_t, kTrafficTypeRecords * kTrafficTypeRecordBytes>& block) {
    std::array<TrafficTypeRecord, kTrafficTypeRecords> out{};
    for (std::size_t i = 0; i < kTrafficTypeRecords; ++i)
        std::memcpy(out[i].b.data(), block.data() + i * kTrafficTypeRecordBytes, kTrafficTypeRecordBytes);
    return out;
}

}  // namespace goc::data
