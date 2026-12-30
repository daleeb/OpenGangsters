#include <charconv>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/move/traffic.h"
#include "core/move/vehicle_mover.h"
#include "data/xtx/data_file.h"
#include "data/xtx/vehicle_script.h"
#include "test_framework.h"

namespace goctest {
std::vector<Case>& registry() { static std::vector<Case> r; return r; }
int& failures() { static int f = 0; return f; }
int& checks() { static int c = 0; return c; }
}  // namespace goctest

// Usage: goc_tests [--filter substring] [--shard K/N]  (no args = run everything, as ctest does)
// --shard K/N runs every N-th matching test starting at the K-th (0 <= K < N), in registration
// order, so N processes with K = 0..N-1 together run each matching test exactly once.
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // keep output on crashes
    goc::core::mover_spin_fatal() = true;        // a mover spin aborts the run (kMoverPassCap)
    // VehicleScript.vs, as the app gives it to every World (Session::inject_tables).
    static const auto vehicle_scripts = goc::data::VehicleScriptTable::load(GOC_GAME_ROOT);
    if (vehicle_scripts) goc::core::TrafficSystem::default_vehicle_scripts() = &*vehicle_scripts;
    std::string filter;
    long shard_k = 0, shard_n = 1;
    bool sharded = false;
    const auto number = [](std::string_view s, long& v) {
        const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        return ec == std::errc{} && end == s.data() + s.size();
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (i + 1 >= argc) {
            std::fprintf(stderr, "missing argument for %s\n", argv[i]);
            return 2;
        }
        const std::string_view value = argv[++i];
        if (arg == "--filter" && filter.empty() && !value.empty() && !value.starts_with("--")) {
            filter = value;
        } else if (arg == "--shard" && !sharded) {
            const auto slash = value.find('/');
            if (slash == value.npos || !number(value.substr(0, slash), shard_k) ||
                !number(value.substr(slash + 1), shard_n) || shard_n < 1 ||
                shard_k < 0 || shard_k >= shard_n) {
                std::fprintf(stderr, "bad --shard %s (want K/N, 0 <= K < N)\n", argv[i]);
                return 2;
            }
            sharded = true;
        } else {
            std::fprintf(stderr, "usage: goc_tests [--filter substring] [--shard K/N]\n");
            return 2;
        }
    }
    int skipped = 0, diagnostic = 0;
    int run = 0;
    long matched = 0;
    for (auto& c : goctest::registry()) {
        if (!filter.empty() && c.name.find(filter) == std::string::npos) continue;
        if (matched++ % shard_n != shard_k) continue;
        std::printf("[ RUN  ] %s\n", c.name.c_str());
        goc::data::reset_retail_names();   // Retail's literals persist; each test starts clean
        const int before = goctest::failures();
        const int count = goctest::checks();
        goctest::skipped() = false;
        c.fn();
        ++run;
        const char* result = " OK ";
        if (goctest::failures() != before) result = "FAIL";
        else if (goctest::skipped()) { result = "SKIP"; ++skipped; }
        else if (goctest::checks() == count) { result = "READ"; ++diagnostic; }
        std::printf("[ %s ] %s\n", result, c.name.c_str());
    }
    if (!matched) {
        std::fprintf(stderr, "No tests matched '%s'\n", filter.c_str());
        return 2;
    }
    std::printf("%d skipped, %d without assertions\n", skipped, diagnostic);
    std::printf("\n%d test(s), %d check(s), %d failure(s)\n",
                run, goctest::checks(), goctest::failures());
    return goctest::failures() == 0 ? 0 : 1;
}
