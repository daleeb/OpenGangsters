// Lane garageclass (2026-12-06). A pre-v109 scenario save holds the
// garage as the 1.2 store left it; the upgrade re-classes each gang's garage from the
// scenario's authored lists (0x4474A0 @0x448D9F) so it matches a fresh load of the scene.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/world_queries.h"
#include "test_framework.h"

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;
namespace fs = std::filesystem;

namespace {

bool gc_scene1(World& w, std::uint32_t stamp) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    w.set_scenario_boot_stamp(stamp);
    return w.load(secs);
}

// The gang's garage classes in list order: (tag, model) per car.
std::vector<std::array<int, 2>> gc_classes(const World& w, std::size_t g) {
    std::vector<std::array<int, 2>> v;
    const auto& all = w.entities().all();
    for (const std::size_t i : w.car_list(g, 0))
        v.push_back({all[i].raw_tag, static_cast<int>(all[i].type_index)});
    return v;
}

// A 1.2 writer knew no vans: every seeded garage car of the store was a tag-13 sedan record (the
// per-entity raw_tag is what a pre-v109 save restores). Rebuild that image from a staged Scene1.
// `bought`: the first roster man of gang 0 holds a counted sedan and a counted van.
bool gc_v108_image(const std::string& tmp, bool bought, std::uint32_t* man1, std::size_t* hg) {
    World s;
    if (!gc_scene1(s, World::kStagedScenarioGarageStamp)) return false;
    for (Entity& e : s.entities_mutable().all_mutable())
        if (e.kind == EntityKind::Vehicle && e.gang >= 0 && e.raw_tag == 12) {
            e.raw_tag = 13;
            e.type_index = 0;
            e.sprite_row = 9;
        }
    if (bought) {
        for (std::size_t g = 0; g < s.gangs().size(); ++g)
            if (s.gangs()[g].human) *hg = g;
        const auto roster = goc::game::gang_roster(s);
        if (roster.empty()) return false;
        *man1 = static_cast<std::uint32_t>(roster[0]) + 1;
        s.entities_mutable().all_mutable()[*man1 - 1].lt_vehicles = {1, 1, 0};
    }
    if (!goc::core::save_world_state(s, "Scene1", tmp)) return false;
    std::ifstream f(tmp, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    if (!goctest::downgrade_gocs_image(b, 108)) return false;
    std::ofstream(tmp, std::ios::binary | std::ios::trunc)
        .write(b.data(), static_cast<std::streamsize>(b.size()));
    return true;
}

}  // namespace

// The upgraded save's garage holds the classes a fresh load of the scene builds (0x4474A0's lists:
// Scene1 g0 4 sedans / 3 vans / 1 roadster), count and wealth unchanged.
GOC_TEST(garageclass_pre_v109_scene1_garage_takes_the_authored_classes) {
    World fresh;
    if (!gc_scene1(fresh, 0)) { std::printf("  (skipped: no install)\n"); return; }
    const std::string tmp = goctest::temp_fixture("goc_garageclass_v108");
    std::uint32_t man = 0;
    std::size_t hg = 0;
    EXPECT(gc_v108_image(tmp, false, &man, &hg));
    World l;
    EXPECT(gc_scene1(l, 108));
    // v108 never stored cell-chain stamps. Simulate a bootstrap cohort
    // removed during migration, then reuse its last position after load.
    auto& store = l.entities_mutable();
    Entity extra;
    extra.kind = EntityKind::Person;
    extra.fine_col = 72;
    extra.fine_row = 62;
    store.add(extra);
    store.sync_chains();
    store.all_mutable().pop_back();
    EXPECT(goc::core::load_world_state(l, "Scene1", tmp));
    store.sync_chains();
    EXPECT_EQ(store.chain_stamps().size(), store.size());
    std::uint32_t sequence = 0;
    bool ordered = true;
    for (std::size_t i = 0; i < store.size(); ++i) {
        const auto expected = store.all()[i].kind == EntityKind::Person ? ++sequence : 0u;
        if (store.chain_stamp(i) != expected) ordered = false;
    }
    EXPECT(ordered);
    EXPECT_EQ(store.chain_counter(), sequence);
    for (std::size_t g = 0; g < 3; ++g) {
        for (int row = 0; row < 3; ++row) {
            std::printf("  g%zu row %d: fresh %d loaded %d\n", g, row,
                        fresh.res_vehicle_pool(g, row), l.res_vehicle_pool(g, row));
            EXPECT_EQ(l.res_vehicle_pool(g, row), fresh.res_vehicle_pool(g, row));
        }
        EXPECT(gc_classes(l, g) == gc_classes(fresh, g));
        EXPECT_EQ(l.garage_car_count(g), fresh.garage_car_count(g));
    }
    const auto previous = store.chain_counter();
    store.add(extra);
    store.sync_chains();
    EXPECT_EQ(store.chain_stamp(store.size() - 1), previous + 1u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A car the player bought in 1.2 (a counted sedan and a counted van on a man) is matched onto a
// garage car of its own class: he holds a sedan and a van, the garage keeps the rest, and the
// gang's cars per class are the fresh scene's.
GOC_TEST(garageclass_pre_v109_bought_cars_keep_their_class) {
    World fresh;
    if (!gc_scene1(fresh, 0)) { std::printf("  (skipped: no install)\n"); return; }
    const std::string tmp = goctest::temp_fixture("goc_garageclass_v108b");
    std::uint32_t man = 0;
    std::size_t hg = 0;
    EXPECT(gc_v108_image(tmp, true, &man, &hg));
    World l;
    EXPECT(gc_scene1(l, 108));
    EXPECT(goc::core::load_world_state(l, "Scene1", tmp));
    EXPECT_EQ(l.res_person_vehicles(man, 0), 1);
    EXPECT_EQ(l.res_person_vehicles(man, 1), 1);
    EXPECT_EQ(l.res_person_vehicles(man, 2), 0);
    EXPECT_EQ(l.garage_car_count(hg), fresh.garage_car_count(hg) - 2);
    EXPECT_EQ(l.res_vehicle_pool(hg, 0), fresh.res_vehicle_pool(hg, 0) - 1);
    EXPECT_EQ(l.res_vehicle_pool(hg, 1), fresh.res_vehicle_pool(hg, 1) - 1);
    EXPECT_EQ(l.res_vehicle_pool(hg, 2), fresh.res_vehicle_pool(hg, 2));
    int cars = 0;
    for (const Entity& e : l.entities().all())
        if (e.kind == EntityKind::Vehicle && e.gang == static_cast<int>(hg) && (e.raw_tag == 12 || e.raw_tag == 13))
            ++cars;
    EXPECT_EQ(cars, fresh.garage_car_count(hg));   // no car minted: count unchanged
    std::error_code ec;
    fs::remove(tmp, ec);
}
