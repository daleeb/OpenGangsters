// W51L245: the human-side class-28 head model (people_ai-23 s4 A-G).
// Retail anchors: 0x48FF60 @0x4912AE / 0x495C00 (every man an order is handed to
// is a new 0x160 class-28 head on his team's +0x1C0), 0x48E140 (the rollover's
// +0x1C0 walk: an unposted head is re-made a 0xCC hood back on his lieutenant's +0x1A0, a posted
// one goes to the command's +0x1BC), (a posted lieutenant becomes a class-28
// manager, his team pooled), 0x525710 (+0x150 bit 0 only on a class-28 / 31 record).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool l245_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> l245_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

bool l245_runner(const World& w, std::size_t i) {
    if (!w.grid()) return false;
    for (const auto& c : w.grid()->cells())
        if (c.runner_entity == i + 1) return true;
    return false;
}

struct L245Team {
    int hg = -1;
    std::size_t lt = SIZE_MAX;
    std::vector<std::size_t> men;
};

// A listed lieutenant (a page tab, not a runner) and three hoods linked to his team.
L245Team l245_pick(World& w) {
    L245Team t;
    t.hg = goc::game::human_gang_idx(w);
    if (t.hg < 0) return t;
    auto& all = w.entities_mutable().all_mutable();
    for (const std::size_t i : goc::core::command_tabs(w, t.hg))
        if (t.lt == SIZE_MAX && !l245_runner(w, i) && !all[i].custody && !all[i].arrested)
            t.lt = i;
    if (t.lt == SIZE_MAX) return t;
    for (std::size_t i = 0; i < all.size() && t.men.size() < 3; ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.gang != t.hg ||
            p.raw_tag != 29 || p.custody || p.arrested || p.parked || !p.squad.empty() ||
            p.squad_leader1 != 0 || l245_runner(w, i))
            continue;
        t.men.push_back(i);
    }
    for (const std::size_t m : t.men) {
        all[m].crew_leader_index1 = static_cast<std::uint32_t>(t.lt) + 1;
        all[m].head_index1 = 0;
    }
    return t;
}

// The first free business cell that is not the HQ.
goc::core::Cell* l245_shop(World& w) {
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    const int hg = goc::game::human_gang_idx(w);
    const int hq_c = w.gangs()[static_cast<std::size_t>(hg)].hq_col;
    const int hq_r = w.gangs()[static_cast<std::size_t>(hg)].hq_row;
    for (auto& c : grid->cells_mutable())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang == 0 && (c.fine_col != hq_c || c.fine_row != hq_r))
            return &c;
    return nullptr;
}

void l245_make_head(Entity& e) {
    e.raw_tag = 28;
    e.type_index = 28;
}

}  // namespace

// 0x48E140 (@0x48F170-@0x48F177): an unposted class-28 head is a hood again at the
// rollover, back on his lieutenant's +0x1A0 (the crew link stays), his squad men freed of him.
GOC_TEST(w51_245_unposted_head_back_on_his_team_as_a_hood_at_rollover) {
    if (!l245_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l245_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const L245Team t = l245_pick(*w);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3);
    if (t.lt == SIZE_MAX || t.men.size() != 3) return;
    auto& all = w->entities_mutable().all_mutable();
    const auto l1 = static_cast<std::uint32_t>(t.lt) + 1;
    l245_make_head(all[t.men[0]]);
    all[t.men[1]].head_index1 = static_cast<std::uint32_t>(t.men[0]) + 1;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[t.men[0]].raw_tag, 29);
    EXPECT_EQ(all[t.men[0]].type_index, 29);
    EXPECT_EQ(all[t.men[0]].crew_leader_index1, l1);
    EXPECT_EQ(all[t.men[1]].head_index1, 0u);
    EXPECT_EQ(all[t.men[1]].crew_leader_index1, l1);
}

// 0x48E140 L1097 (@0x48F0D6-@0x48F0FF): a posted live head leaves his team for the command's
// +0x1BC: +0xC0 := 0, +0xBC := 0. He stays a class-28 head and stays posted.
GOC_TEST(w51_245_posted_head_leaves_the_team_at_rollover) {
    if (!l245_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l245_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const L245Team t = l245_pick(*w);
    goc::core::Cell* shop = l245_shop(*w);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3 && shop != nullptr);
    if (t.lt == SIZE_MAX || t.men.size() != 3 || !shop) return;
    auto& all = w->entities_mutable().all_mutable();
    l245_make_head(all[t.men[0]]);
    shop->runner_entity = static_cast<std::uint32_t>(t.men[0]) + 1;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[t.men[0]].raw_tag, 28);
    EXPECT_EQ(all[t.men[0]].type_index, 28);
    EXPECT_EQ(all[t.men[0]].crew_leader_index1, 0u);
    EXPECT_EQ(all[t.men[0]].head_index1, 0u);
    EXPECT_EQ(shop->runner_entity, static_cast<std::uint32_t>(t.men[0]) + 1);
    // The other men stay on his team.
    EXPECT_EQ(all[t.men[1]].crew_leader_index1, static_cast<std::uint32_t>(t.lt) + 1);
}

// 0x525710: +0x150 bit 0 exists only on the 0x160 / 0x284 records. A rank-29 hood a
// cell names as its runner is not posted: the weekly resets him to the HQ (0x460300 L91).
GOC_TEST(w51_245_posted_hood_runner_is_not_posted) {
    if (!l245_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l245_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const L245Team t = l245_pick(*w);
    goc::core::Cell* shop = l245_shop(*w);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3 && shop != nullptr);
    if (t.lt == SIZE_MAX || t.men.size() != 3 || !shop) return;
    auto& all = w->entities_mutable().all_mutable();
    const auto& g = w->gangs()[static_cast<std::size_t>(t.hg)];
    Entity& hood = all[t.men[0]];
    shop->runner_entity = static_cast<std::uint32_t>(t.men[0]) + 1;
    hood.fine_col = shop->fine_col;
    hood.fine_row = shop->fine_row;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(hood.raw_tag, 29);
    EXPECT_EQ(static_cast<int>(hood.fine_col), g.hq_col);
    EXPECT_EQ(static_cast<int>(hood.fine_row), g.hq_row);
    // The same man as a class-28 manager stays at his post.
    all[t.men[1]].raw_tag = 28;
    all[t.men[1]].type_index = 28;
    all[t.men[1]].fine_col = shop->fine_col;
    all[t.men[1]].fine_row = shop->fine_row;
    shop->runner_entity = static_cast<std::uint32_t>(t.men[1]) + 1;
    // Merge 55 (lane/w51l28b): the posted weekly 0x4C3AA0 puts a posted man's position
    // words on his home cell and its gate reads that home's occupier, so a
    // manager's post is his home: the rig gives him the shop as home, as the posting does.
    all[t.men[1]].has_home = true;
    all[t.men[1]].home_col = static_cast<std::uint8_t>(shop->fine_col & 0xFF);
    all[t.men[1]].home_row = static_cast<std::uint8_t>(shop->fine_row & 0xFF);
    w->debug_run_weekly_crew_morale();
    EXPECT(all[t.men[1]].fine_col != g.hq_col || all[t.men[1]].fine_row != g.hq_row);
}

// 0x48E140: a posted live lieutenant has his team released to the pool and is
// re-made a posted class-28 manager on +0x1BC: no tab, no team, crew link 0.
GOC_TEST(w51_245_posted_lieutenant_becomes_a_manager) {
    if (!l245_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l245_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const L245Team t = l245_pick(*w);
    goc::core::Cell* shop = l245_shop(*w);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3 && shop != nullptr);
    if (t.lt == SIZE_MAX || t.men.size() != 3 || !shop) return;
    auto& all = w->entities_mutable().all_mutable();
    shop->runner_entity = static_cast<std::uint32_t>(t.lt) + 1;
    EXPECT(goc::core::is_command_tab(*w, t.hg, t.lt));
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[t.lt].raw_tag, 28);
    EXPECT_EQ(all[t.lt].type_index, 28);
    EXPECT_EQ(all[t.lt].crew_leader_index1, 0u);
    EXPECT(!goc::core::is_command_tab(*w, t.hg, t.lt));
    for (const std::size_t m : t.men) EXPECT_EQ(all[m].crew_leader_index1, 0u);
    // A second rollover finds nothing more to do.
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[t.lt].type_index, 28);
}
