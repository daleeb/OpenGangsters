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
    for (int i = 1; i + 1 < argc + 1; ++i) {
        if (i + 1 < argc && std::strcmp(argv[i], "--filter") == 0) filter = argv[i + 1];
        if (i + 1 < argc && std::strcmp(argv[i], "--shard") == 0) {
            char* end = nullptr;
            const long k = std::strtol(argv[i + 1], &end, 10);
            const long n = (end && *end == '/') ? std::strtol(end + 1, nullptr, 10) : 0;
            if (n < 1 || k < 0 || k >= n) {
                std::printf("bad --shard %s (want K/N, 0 <= K < N)\n", argv[i + 1]);
                return 2;
            }
            shard_k = k;
            shard_n = n;
        }
    }
    int run = 0;
    long matched = 0;
    for (auto& c : goctest::registry()) {
        if (!filter.empty() && c.name.find(filter) == std::string::npos) continue;
        if (matched++ % shard_n != shard_k) continue;
        std::printf("[ RUN  ] %s\n", c.name.c_str());
        goc::data::reset_retail_names();   // Retail's literals persist; each test starts clean
        const int before = goctest::failures();
        c.fn();
        ++run;
        std::printf("[ %s ] %s\n",
                    goctest::failures() == before ? " OK " : "FAIL", c.name.c_str());
    }
    std::printf("\n%d test(s), %d check(s), %d failure(s)\n",
                run, goctest::checks(), goctest::failures());
    return goctest::failures() == 0 ? 0 : 1;
}
