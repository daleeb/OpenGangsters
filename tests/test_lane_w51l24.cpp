// L24 (people_ai): occupant chains, quota empty-pool fallbacks, the staff pay's
// list-members-only walk and the recruit wave's pool count, the extort pool cap, the cells' +0x3C
// gang tiers.
//   The per-cell occupant chain (0x61EEA0 push-front, 0x7125C0 setPos), save round trip
//   0x6D7080 f.449-f.542: the failed-kind mask clear, arm 2 (empty pool) debits / hire
//   0x4B4D40 walks list members only; 0x6D4690 f.235 gates the recruit wave on v99
//   0x695790: the Extort pool cap 6 * (int16)(9 * 0x568160(18))
//   0x528FB0 / 0x529000 / 0x525710 L132: the +0x3C tier byte, save round trip
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::World;

bool l24_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> l24_scene1() {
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

std::vector<Entity>& l24_people(World& w) {
    return const_cast<EntityStore&>(w.entities()).all_mutable();
}

Entity l24_person(std::uint16_t col, std::uint16_t row) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.alive = true;
    e.fine_col = col;
    e.fine_row = row;
    return e;
}

}  // namespace

// 0x61EEA0 pushes an object to the FRONT of its cell's chain; the walk (0x61EF40 / 0x61EF60)
// reads newest first. The load order is store order, so a fresh scene reads reverse store order.
GOC_TEST(w51_174_chain_is_newest_placement_first) {
    EntityStore st;
    for (int k = 0; k < 4; ++k) st.add(l24_person(10, 10));
    st.add(l24_person(11, 10));
    std::vector<std::size_t> v{0, 1, 2, 3};
    st.chain_sort(v);
    EXPECT_EQ(v[0], std::size_t{3});   // the load order's reverse
    EXPECT_EQ(v[3], std::size_t{0});
    // Man 0 steps away and back: a new placement, so he is the head (0x7125C0 detach + attach).
    auto& all = st.all_mutable();
    all[0].fine_col = 11;
    st.sync_chains();
    all[0].fine_col = 10;
    std::vector<std::size_t> w{0, 1, 2, 3};
    st.chain_sort(w);
    EXPECT_EQ(w[0], std::size_t{0});
    EXPECT_EQ(w[1], std::size_t{3});
    // A man off the map (dead) and back is a new placement as well.
    all[2].alive = false;
    st.sync_chains();
    all[2].alive = true;
    std::vector<std::size_t> x{0, 1, 2, 3};
    st.chain_sort(x);
    EXPECT_EQ(x[0], std::size_t{2});
}

GOC_TEST(w51_174_chain_stamps_round_trip_the_save) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = l24_people(*w);
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map()) {
            if (a == SIZE_MAX) a = i;
            else if (b == SIZE_MAX) { b = i; break; }
        }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    // Two men on one cell, the older stepping away and back: the order is not store order.
    all[b].fine_col = all[a].fine_col;
    all[b].fine_row = all[a].fine_row;
    w->entities().sync_chains();
    const std::uint16_t c0 = all[a].fine_col;
    all[a].fine_col = static_cast<std::uint16_t>(c0 + 1);
    w->entities().sync_chains();
    all[a].fine_col = c0;
    std::vector<std::size_t> before{a, b};
    w->entities().chain_sort(before);
    EXPECT_EQ(before[0], a);
    const std::string tmp = (fs::temp_directory_path() / "w51l24_chain.goc").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = l24_scene1();
    EXPECT(fresh.has_value());
    if (!fresh) return;
    auto& all2 = l24_people(*fresh);
    all2[b].fine_col = all2[a].fine_col;
    all2[b].fine_row = all2[a].fine_row;
    EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
    std::vector<std::size_t> after{a, b};
    fresh->entities().chain_sort(after);
    EXPECT_EQ(after[0], a);
    EXPECT_EQ(fresh->entities().chain_counter(), w->entities().chain_counter());
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x6D7080 f.481-f.542: the pool is empty and +0xFC is empty, so the walk of +0x27C debits every
// node visited by (i16)+0x7E (f.505) before the class test; the first class-29 man is hired and
// re-made. With no class-29 man the pass only debits. f.450 clears +0x828 first.
GOC_TEST(w51_176_empty_pool_debits_every_listed_man_to_the_first_hood) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = 2;
    auto& all = l24_people(*w);
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0 &&
            all[i].on_map())
            men.push_back(i);
    EXPECT_EQ(men.size(), std::size_t{3});
    if (men.size() < 3) return;
    all[men[0]].raw_tag = 27;
    all[men[0]].wage = 40;
    all[men[1]].raw_tag = 29;
    all[men[1]].wage = 70;
    all[men[2]].raw_tag = 29;
    all[men[2]].wage = 90;
    for (const std::size_t i : men) w->debug_list_recruit(g, static_cast<std::uint32_t>(i) + 1);
    w->debug_set_gang_budget(g, 100000);
    w->debug_set_gang_failed_kinds(g, 0x24u);
    std::vector<std::size_t> pool;
    const auto made = w->debug_ai_quota_lieutenants(g, pool);
    EXPECT_EQ(w->gangs()[g].ledger.ai_budget, std::int64_t{100000 - 40 - 70});
    EXPECT_EQ(w->gangs()[g].failed_kinds, 0u);
    EXPECT_EQ(made.size(), std::size_t{1});
    if (made.size() == 1) EXPECT_EQ(made[0], men[1]);
    EXPECT_EQ(all[men[1]].raw_tag, 28);
    EXPECT_EQ(all[men[1]].type_index, 31);
    EXPECT_EQ(all[men[1]].gang, static_cast<int>(g));
    const auto& list = w->recruit_list(g);
    EXPECT_EQ(list.size(), std::size_t{2});
    EXPECT(std::find(list.begin(), list.end(), static_cast<std::uint32_t>(men[0]) + 1) !=
           list.end());
    EXPECT(std::find(list.begin(), list.end(), static_cast<std::uint32_t>(men[2]) + 1) !=
           list.end());
}

GOC_TEST(w51_176_empty_pool_without_hood_only_debits) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = 2;
    auto& all = l24_people(*w);
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0 &&
            all[i].on_map())
            men.push_back(i);
    EXPECT_EQ(men.size(), std::size_t{2});
    if (men.size() < 2) return;
    all[men[0]].raw_tag = 26;
    all[men[0]].wage = 55;
    all[men[1]].raw_tag = 27;
    all[men[1]].wage = 25;
    for (const std::size_t i : men) w->debug_list_recruit(g, static_cast<std::uint32_t>(i) + 1);
    w->debug_set_gang_budget(g, 5000);
    std::vector<std::size_t> pool;
    const auto made = w->debug_ai_quota_lieutenants(g, pool);
    EXPECT(made.empty());
    EXPECT_EQ(w->gangs()[g].ledger.ai_budget, std::int64_t{5000 - 55 - 25});
    EXPECT_EQ(w->recruit_list(g).size(), std::size_t{2});
}

GOC_TEST(w51_177_staff_pay_skips_men_with_no_employer) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->debug_skip_opening_plan();
    const std::size_t g = 2;
    auto& all = l24_people(*w);
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 || e.crew_leader_index1 != 0 || !e.on_map() || e.parked) continue;
        men.push_back(i);
    }
    EXPECT_EQ(men.size(), std::size_t{2});
    if (men.size() < 2) return;
    for (const std::size_t i : men) {
        all[i].wage = 0;
        all[i].wage_demand = 150;
        all[i].suspicion = 400;
    }
    all[men[0]].no_employer = true;
    all[men[1]].no_employer = false;
    w->debug_set_gang_budget(g, 1000000);
    w->debug_ai_staff_pay(g);
    EXPECT_EQ(all[men[0]].wage, std::uint16_t{0});
    const auto& hot = w->debug_ai_week_hot(g);
    EXPECT(std::find(hot.begin(), hot.end(), men[0]) == hot.end());
    EXPECT_EQ(all[men[1]].wage, std::uint16_t{150});
}

GOC_TEST(w51_177_recruit_wave_gate_reads_the_whole_pool) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->debug_skip_opening_plan();
    const std::size_t g = 2;
    w->debug_set_gang_budget(g, 1000000);
    auto& all = l24_people(*w);
    int hot = 0;
    for (std::size_t i = 0; i < all.size() && hot < 4; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 || e.crew_leader_index1 != 0 || !e.on_map()) continue;
        e.suspicion = 400;
        ++hot;
    }
    EXPECT_EQ(hot, 4);
    w->debug_run_gang_ai();
    // v99 = the raw +0x148 count, the four hot men included: at least those four and the whole
    // pool the planner saw less the men the quota took.
    const std::size_t pool = w->debug_ai_week_wave_pool(g);
    const std::size_t seen = w->debug_ai_week_free(g).size();
    const std::size_t quota = w->debug_ai_week_quota(g).size();
    std::printf("  wave pool %zu, planner pool %zu, quota %zu\n", pool, seen, quota);
    EXPECT(pool >= 4);
    EXPECT(pool + quota >= seen || pool == seen);
}

GOC_TEST(w51_179_extort_cap_is_six_int16_nine_capacity) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    const int x = w->debug_ai_order_capacity(goc::core::OrderKind::ExtortBusiness);
    const int cap = w->debug_ai_extort_pool_cap();
    EXPECT_EQ(x, 24);
    EXPECT_EQ(cap, 1296);
    EXPECT_EQ(cap, 6 * static_cast<int>(static_cast<std::int16_t>(9 * x)));
}

// 0x529000: slot g steps (b & mask) + 1 on the UNSHIFTED value, clamped to 3, OR-ed in at 2g.
GOC_TEST(w51_181_tier_steps_as_0x529000) {
    Cell c;
    const std::uint8_t expect1[4] = {1, 4, 16, 64};
    const std::uint8_t expect2[4] = {3, 12, 48, 192};
    for (int g = 0; g < 4; ++g) {
        goc::core::step_gang_tier(c, g);
        EXPECT_EQ(goc::core::gang_tier(c, g), expect1[g]);
        goc::core::step_gang_tier(c, g);
        EXPECT_EQ(goc::core::gang_tier(c, g), expect2[g]);
        goc::core::step_gang_tier(c, g);   // a third step changes nothing
        EXPECT_EQ(goc::core::gang_tier(c, g), expect2[g]);
    }
    EXPECT_EQ(c.gang_tiers, std::uint8_t{0xFF});
    Cell d;
    goc::core::step_gang_tier(d, 4);
    goc::core::step_gang_tier(d, 15);
    EXPECT_EQ(d.gang_tiers, std::uint8_t{0});
    EXPECT_EQ(goc::core::gang_tier(d, 4), std::uint8_t{0});
    d.gang_tiers = 2;   // slot 0 holds 2: steps to 3
    goc::core::step_gang_tier(d, 0);
    EXPECT_EQ(goc::core::gang_tier(d, 0), std::uint8_t{3});
}

// 0x61FC30: a business master's occupying gang, else 15 (no step).
GOC_TEST(w51_181_occupier_gang_and_new_occupier_clear) {
    Cell m;
    m.type = 3;
    EXPECT_EQ(goc::core::cell_occupier_gang(m), 15);
    m.runner_gang = 2;
    EXPECT_EQ(goc::core::cell_occupier_gang(m), 2);
    Cell lot;
    lot.type = 0;
    lot.runner_gang = 1;
    EXPECT_EQ(goc::core::cell_occupier_gang(lot), 15);
    // 0x525710 L132: a new occupier clears +0x3C (set_gang_host / vacate_cell).
    goc::core::CityGrid grid;
    Cell k;
    k.type = 3;
    k.runner_gang = 1;
    k.gang_tiers = 0x44;
    goc::core::set_gang_host(grid, k, 2);
    EXPECT_EQ(k.gang_tiers, std::uint8_t{0});
}

GOC_TEST(w51_181_tiers_round_trip_the_save) {
    if (!l24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l24_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    const std::size_t at = grid.cells().size() / 3;
    grid.cells_mutable()[at].gang_tiers = 0x31;
    const std::string tmp = (fs::temp_directory_path() / "w51l24_tiers.goc").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto fresh = l24_scene1();
    EXPECT(fresh.has_value());
    if (!fresh) return;
    EXPECT(goc::core::load_world_state(*fresh, "Scene1", tmp));
    EXPECT_EQ(fresh->grid()->cells()[at].gang_tiers, std::uint8_t{0x31});
    std::error_code ec;
    fs::remove(tmp, ec);
}
