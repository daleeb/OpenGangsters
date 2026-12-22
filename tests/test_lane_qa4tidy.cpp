// Lane qa4tidy: pins for the small tidy rows.
//
// A World moved through std::optional keeps CivilianDirector bound to its
// own grid, not the moved-from one (World::ReanchorOnMove, world.h; the move hook runs
// reanchor_systems -> civilians_.set_grid). own_door before the first tick used to read the
// moved-from grid and crash.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

bool qa4_load(goc::core::World& w, const char* scene) {
    const std::filesystem::path p =
        std::filesystem::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat");
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::vector<std::uint8_t> qa4_door_map(const goc::core::World& w) {
    std::vector<std::uint8_t> out;
    for (int r = 0; r < 800; r += 7)
        for (int c = 0; c < 800; c += 7)
            out.push_back(w.civilians().own_door(c, r, w.movement()) ? 1 : 0);
    return out;
}

}  // namespace

GOC_TEST(qa4tidy_moved_world_civdir_reads_its_own_grid) {
    goc::core::World src;
    if (!qa4_load(src, "Scene1")) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const std::vector<std::uint8_t> before = qa4_door_map(src);
    std::optional<goc::core::World> moved(std::move(src));
    // The moved-from World's grid is emptied by the move; own_door before any tick must read
    // the destination's grid and agree with the source's own answers.
    const std::vector<std::uint8_t> after = qa4_door_map(*moved);
    EXPECT(before == after);
    std::size_t doors = 0;
    for (const std::uint8_t b : before) doors += b;
    EXPECT(doors > 0);
}
