// L28B (combat / economy carry-overs): the posted man's weekly.
//   0x4C3AA0 runs in the +0x1BC walk (World::posted_weekly): position := home, the gate that
//   clears the posted bit, the money, +0xC0 := 0, a burning man reset to normal; the
//   posted bit is stored (Entity::post_cleared, GOCS v190); 0x525710 for a displaced runner.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool l28b_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> l28b_scene() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& l28b_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A live class-28 runner of an active gang, posted at the master cell that names him; his home is
// that cell. Returns his index or SIZE_MAX.
std::size_t l28b_posted(World& w, const Cell** cell) {
    auto& all = l28b_people(w);
    for (const Cell& c : w.grid()->cells()) {
        if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        Entity& e = all[c.runner_entity - 1];
        if (e.raw_tag != 28 || e.type_index == 31 || !e.alive || e.gang < 0 || e.gang > 3 ||
            !w.gangs()[static_cast<std::size_t>(e.gang)].active)
            continue;
        e.home_col = static_cast<std::uint8_t>(c.fine_col);
        e.home_row = static_cast<std::uint8_t>(c.fine_row);
        e.has_home = true;
        e.post_cleared = false;
        *cell = &c;
        return c.runner_entity - 1;
    }
    return SIZE_MAX;
}

}  // namespace

// 0x4C3AA0 L98: the weekly stands him on his home cell and drops his team link.
GOC_TEST(w51_210_posted_weekly_sets_him_at_home) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    auto& all = l28b_people(*w);
    all[p].fine_col = static_cast<std::uint16_t>(c->fine_col + 6);
    all[p].crew_leader_index1 = 5;
    w->debug_run_weekly_crew_morale();
    const Entity& e = w->entities().all()[p];
    EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(c->fine_col));
    EXPECT_EQ(static_cast<int>(e.fine_row), static_cast<int>(c->fine_row));
    EXPECT_EQ(e.crew_leader_index1, 0u);
    EXPECT(!e.post_cleared);
}

//  inside the walk: the till is banked at the gang weekly, in no later pass.
GOC_TEST(w51_210_posted_weekly_banks_the_till) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    auto& all = l28b_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[p].gang);
    all[p].till = 400;
    all[p].attitude_hostility[g] = 0;   // d <= 64: no cut
    all[p].attitude_fear[g] = 0;
    const std::int64_t before = w->gangs()[g].cash;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(w->entities().all()[p].till), 0);
    EXPECT_EQ(static_cast<long long>(w->gangs()[g].cash - before), 400ll);
}

// A home that is a type 2 / 3 / 9 cell run by another man clears the bit; no
// money, no +0xC0 store (the team link stays).
GOC_TEST(w51_210_gate_unposts_a_man_whose_home_is_run_by_another) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    const Cell* other = nullptr;
    for (const Cell& x : w->grid()->cells())
        if ((x.type == 3 || x.type == 9) && x.master_col == 0xFFFF && x.master_row == 0xFFFF &&
            x.runner_entity != p + 1) {
            other = &x;
            break;
        }
    EXPECT(other != nullptr);
    if (!other) return;
    auto& all = l28b_people(*w);
    all[p].home_col = static_cast<std::uint8_t>(other->fine_col);
    all[p].home_row = static_cast<std::uint8_t>(other->fine_row);
    all[p].till = 400;
    all[p].crew_leader_index1 = 5;
    const std::size_t g = static_cast<std::size_t>(all[p].gang);
    const std::int64_t before = w->gangs()[g].cash;
    w->debug_run_weekly_crew_morale();
    const Entity& e = w->entities().all()[p];
    EXPECT(e.post_cleared);
    EXPECT_EQ(static_cast<int>(e.till), 400);
    EXPECT_EQ(e.crew_leader_index1, 5u);
    EXPECT_EQ(static_cast<long long>(w->gangs()[g].cash - before), 0ll);
}

// L51: a burning posted man is saved by the weekly (state := normal, at home).
GOC_TEST(w51_210_burning_posted_man_is_reset) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    auto& all = l28b_people(*w);
    all[p].alive = false;
    all[p].burning = true;
    all[p].burn_timer = 9;
    all[p].fine_col = static_cast<std::uint16_t>(c->fine_col + 3);
    w->debug_run_weekly_crew_morale();
    const Entity& e = w->entities().all()[p];
    EXPECT(e.alive);
    EXPECT(!e.burning);
    EXPECT_EQ(static_cast<int>(e.burn_timer), 0);
    EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(c->fine_col));
}

// A dead (not burning, not falling) posted man is not walked: his body stays.
GOC_TEST(w51_210_dead_posted_man_is_not_reset) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    auto& all = l28b_people(*w);
    all[p].alive = false;
    all[p].fine_col = static_cast<std::uint16_t>(c->fine_col + 3);
    w->debug_run_weekly_crew_morale();
    const Entity& e = w->entities().all()[p];
    EXPECT(!e.alive);
    EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(c->fine_col + 3));
}

// 0x525710: the man a new occupier displaces is unposted and his home is the HQ.
GOC_TEST(w51_210_displaced_runner_goes_home_to_hq) {
    std::vector<Entity> ents(2);
    for (Entity& e : ents) {
        e.kind = EntityKind::Person;
        e.gang = 1;
        e.has_home = true;
        e.home_col = 40;
        e.home_row = 41;
        e.post_cleared = false;
    }
    std::vector<goc::core::GangDef> gangs(4);
    gangs[1].hq_col = 12;
    gangs[1].hq_row = 13;
    goc::core::unpost_displaced(ents, 1, 2, &gangs);
    EXPECT(ents[0].post_cleared);
    EXPECT_EQ(static_cast<int>(ents[0].home_col), 12);
    EXPECT_EQ(static_cast<int>(ents[0].home_row), 13);
    EXPECT(!ents[1].post_cleared);   // the new occupier is untouched here
    EXPECT_EQ(static_cast<int>(ents[1].home_col), 40);
    ents[0].post_cleared = false;
    goc::core::unpost_displaced(ents, 1, 1, &gangs);   // the same man re-installed: nothing
    EXPECT(!ents[0].post_cleared);
}

// The bit is saved (GOCS v190); the bit a man lost at the gate stays lost over a reload.
GOC_TEST(w51_210_posted_bit_survives_save) {
    if (!l28b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l28b_scene();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Cell* c = nullptr;
    const std::size_t p = l28b_posted(*w, &c);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    // A second cell's runner loses his bit (the gate's clear) while the cell still names him.
    std::size_t q = SIZE_MAX;
    auto& all = l28b_people(*w);
    for (const Cell& x : w->grid()->cells())
        if (x.runner_entity > 0 && x.runner_entity <= all.size() && x.runner_entity != p + 1) {
            q = x.runner_entity - 1;
            break;
        }
    EXPECT(q != SIZE_MAX);
    if (q == SIZE_MAX) return;
    all[q].post_cleared = true;
    const std::string tmp = goctest::temp_fixture("w51l28b_posted");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = l28b_scene();
    EXPECT(fresh.has_value());
    if (!fresh) return;
    EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
    EXPECT(!fresh->entities().all()[p].post_cleared);
    EXPECT(fresh->entities().all()[q].post_cleared);
    std::error_code ec;
    fs::remove(tmp, ec);
}
