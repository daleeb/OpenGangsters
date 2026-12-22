// Lane left187 (stages 1-3 + landed on int/55). Pins for what the landing itself
// decided:
//   - GOCS v210: a pre-v210 file (cut after its v202 tail and stamped 204) rebuilds the ordered
//     lists at load (seed_gang_lists + 0x6E0890's column-major scan on the saved marks), equal to
//     the lists the save was written from;
//   - the ONE HQ check (0x6CFB30): its +0x1FC walk tests only vt+0xC8 == 0 on each entry
//     (no vt+0x20 type test), so a front premises on a business master that is first on the list
//     takes the HQ;
//   - gapsquad's 0x4DA9D0 home spot reads the same +0x1FC list (an exact tie keeps the earlier
//     list entry).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/gang_lists.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::World;

bool lf_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool lf_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::size_t lf_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

}  // namespace

// GOCS v210 migration: a v204 image has no list tail; the load derives the lists (person lists
// settled on today's membership in store order, cell lists by the column-major rebuild scan).
GOC_TEST(left187_pre_v210_save_rebuilds_the_lists) {
    if (!lf_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(lf_load(w, "Scene1"));
    w.debug_rebuild_gang_lists();
    for (std::size_t g = 0; g < 4; ++g) (void)w.weekly_reset_order(g);
    EXPECT_EQ(goc::core::current_save_version(), 301u);   // w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    const std::string tmp = goctest::temp_fixture("goc_left187_v204");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    std::vector<char> bytes;
    {
        std::ifstream f(tmp, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    std::size_t img = 0, e202 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(w, &img))
        if (name == "v202") e202 = end;
    EXPECT(e202 > 0 && img > e202 && bytes.size() >= img - e202);
    if (e202 == 0 || img <= e202 || bytes.size() < img - e202) return;
    bytes.resize(bytes.size() - (img - e202));   // the v210 tail goes
    EXPECT(goctest::downgrade_gocs_image(bytes, 204u));
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    World w2;
    EXPECT(lf_load(w2, "Scene1"));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    std::size_t cells = 0, people = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        const auto& a = w.gang_lists(g);
        const auto& b = w2.gang_lists(g);
        EXPECT(a.lt_fc.v == b.lt_fc.v);
        EXPECT(a.pool.v == b.pool.v);
        EXPECT(a.parked.v == b.parked.v);
        EXPECT(a.posted.v == b.posted.v);
        for (std::size_t k = 0; k < a.cells.size(); ++k) {
            EXPECT(a.cells[k].v == b.cells[k].v);
            cells += b.cells[k].size();
        }
        people += b.lt_fc.size() + b.pool.size();
    }
    std::printf("  v204 load: %zu cell entries, %zu men on +0xFC / +0x13C\n", cells, people);
    EXPECT(cells > 0);
    EXPECT(people > 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x6CFB30: the walk takes the first +0x1FC entry whose vt+0xC8 is 0 and tests no type,
// so a front (a premises riding a type 3 / 9 business master, the recode's form of a type-2 entry)
// is a candidate; it sorts first here because it is the only undamaged entry.
GOC_TEST(left187_hq_check_walk_takes_a_front_premises) {
    if (!lf_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(lf_load(w, "Scene1"));
    const std::size_t h = lf_human(w);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    // Damage every premises h holds (0x6EE290's write: works state 2), the HQ included.
    int damaged = 0;
    for (Cell& c : grid->cells_mutable()) {
        if (!c.premises || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises->owner_gang != static_cast<int>(h)) continue;
        c.premises->status = 2;
        c.premises->count = 5;
        ++damaged;
    }
    EXPECT(damaged >= 1);
    // A business master with no premises becomes h's front (works 0, open, no disposal).
    Cell* front = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.premises) continue;
        if ((c.type != 3 && c.type != 9) || c.works_state != 0 || c.closed_weeks != 0 ||
            c.pending_disposal() == 1)
            continue;
        front = &c;
        break;
    }
    EXPECT(front != nullptr);
    if (!front) return;
    goc::core::CellPremises pr;
    pr.ill_type = 10;
    pr.owner_gang = static_cast<std::int8_t>(h);
    pr.status = 0;
    front->premises = pr;
    w.debug_rebuild_gang_lists();
    const std::vector<std::uint32_t> list = w.debug_premises_list(h);
    EXPECT(!list.empty());
    EXPECT(w.debug_weekly_hq_check(h));
    EXPECT_EQ(w.gangs()[h].hq_col, static_cast<int>(front->fine_col));
    EXPECT_EQ(w.gangs()[h].hq_row, static_cast<int>(front->fine_row));
}
