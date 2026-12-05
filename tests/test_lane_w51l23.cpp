// L23 (people_ai)..172 - the AI hire loop 0x6D7080, the specialist hires
// 0x676D60 / 0x6768D0, the purchase tasks 0x4B76B0 / 0x4B79B0 and the hire value 0x4607B0.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

EntityStore& store_of(World& w) { return const_cast<EntityStore&>(w.entities()); }

// A free man of `tag` standing by gang g's HQ, not yet listed.
std::size_t add_free(World& w, int g, std::uint8_t tag, std::uint32_t id) {
    const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
    Entity e;
    e.id = id;
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFE;
    e.gang = -1;
    e.sub_x = 48;
    e.sub_y = 48;
    e.fine_col = static_cast<std::uint16_t>(gd.hq_col + 2);
    e.fine_row = static_cast<std::uint16_t>(gd.hq_row + 2);
    e.intelligence = 70;
    EntityStore& ents = store_of(w);
    ents.add(e);
    const std::size_t i = ents.all().size() - 1;
    w.movement().ensure_agent(i);
    return i;
}

}  // namespace

GOC_TEST(w51_172_hire_value_reads_the_faction) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.intelligence = 80;
    e.gang = -1;
    e.attitude_fear[1] = 40;
    e.attitude_hostility[1] = 200;
    EXPECT(goc::core::hire_value(e, 1) != goc::core::hire_value(e, -1));
    Entity copy = e;
    copy.gang = 1;
    EXPECT_EQ(goc::core::hire_value(e, 1), goc::core::wage_quote(copy));   // 0x4607B0 == 0x460A20
    EXPECT_EQ(goc::core::hire_value(e, 7), goc::core::hire_value(e, -1));  // 0 past faction 3
    e.raw_tag = 27;
    copy.raw_tag = 27;
    EXPECT_EQ(goc::core::hire_value(e, 1), goc::core::wage_quote(copy));
    e.raw_tag = 28;
    e.type_index = 31;   // a class-31 lieutenant reads the 100 base
    EXPECT(goc::core::hire_value(e, -1) >= 100);
}

GOC_TEST(w51_166_vehicle_buy_reads_the_budget_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t g = 1;
    auto* arm = const_cast<std::int32_t*>(w->armory(g));
    arm[0] = 200;   // the weapons lane stands down
    w->debug_set_gang_cash(g, 3400);
    w->debug_set_gang_budget(g, 4000);   // under the dear car: no coin
    w->debug_set_gang_need_vehicles(g, true);
    const int garage0 = w->gangs()[g].garage_vehicles;
    w->debug_run_ai_purchases(g);
    EXPECT_EQ(w->gangs()[g].garage_vehicles, garage0 + 1);
    EXPECT(w->gangs()[g].cash < 500);   // no $500 cushion (0x4B79B0)
}

GOC_TEST(w51_166_weapon_buy_reads_the_budget_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t g = 1;
    auto* arm = const_cast<std::int32_t*>(w->armory(g));
    for (int s = 0; s < World::kArmorySlots; ++s) arm[s] = 0;
    w->debug_set_gang_cash(g, 552);
    w->debug_set_gang_budget(g, 5000);
    w->debug_run_ai_purchases(g);
    EXPECT(w->gangs()[g].cash < 552);   // 0x4B76B0: the budget alone decides
    EXPECT_EQ(5000 - w->gangs()[g].ledger.ai_budget, 552 - w->gangs()[g].cash);
}

GOC_TEST(w51_165_171_hire_runs_the_register_and_keeps_the_old_word) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t man = add_free(*w, 1, 29, 0xFA1C0001u);
    // A man of g2 flagged as having no employer (+0x74 null) but carrying g2's code.
    Entity& e = store_of(*w).all_mutable()[man];
    e.gang = 2;
    e.no_employer = true;
    e.baked_wage = 77;
    w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
    w->debug_set_gang_budget(1, 50000);
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    w->debug_run_ai_recruit(1);
    const Entity& h = w->entities().all()[man];
    EXPECT_EQ(h.gang, 1);
    EXPECT(!h.no_employer);   // 0x6D8D10 L26: +0x74 := the gang
    // The unemployed arm debits his old +0x7E word (L418) before the register.
    EXPECT_EQ(50000 - w->gangs()[1].ledger.ai_budget, 77);
    // A release keeps the word.
    const int quote = h.wage;
    w->debug_release_gang_member(man);
    EXPECT_EQ(w->entities().all()[man].paid_wage(), quote);
    EXPECT_EQ(static_cast<int>(w->entities().all()[man].wage), 0);
}

GOC_TEST(w51_171_every_unemployed_hire_debits_the_old_word_and_joins)
{
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    std::vector<std::size_t> men;
    for (int i = 0; i < 8; ++i) {
        men.push_back(add_free(*w, 1, 29, 0xFA1C0010u + static_cast<std::uint32_t>(i)));
        store_of(*w).all_mutable()[men.back()].baked_wage = 10;
        w->debug_list_recruit(1, static_cast<std::uint32_t>(men.back()) + 1);
    }
    w->debug_set_gang_cash(1, 1000000);   // clause 3: cash / (22 - a) > +0x4FC
    w->debug_set_gang_lanes(1, 0, 0, 0);
    w->debug_set_gang_budget(1, 50000);
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    w->debug_run_ai_recruit(1);
    int hired = 0;
    for (const std::size_t m : men)
        if (w->entities().all()[m].gang == 1) ++hired;
    std::printf("  hired %d of 8\n", hired);
    EXPECT(hired > 0);
    EXPECT_EQ(50000 - w->gangs()[1].ledger.ai_budget, 10 * hired);   // L418: the old +0x7E word
}

GOC_TEST(w51_169_lawyer_walk_uses_the_live_lanes_and_the_candidate_value) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t man = add_free(*w, 1, 27, 0xFA1C0020u);
    const_cast<goc::core::GangDef&>(w->gangs()[1]).attorney_index1 = 0;   // the slot is empty
    w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
    w->debug_set_gang_cash(1, 0);
    w->debug_set_gang_lanes(1, 0, 0, 0);
    int dear = -1;
    const int r = w->debug_ai_recruit_specialist_ret(1, 27, &dear);
    EXPECT_EQ(r, -1);   // 0x676D60 L107 fails: child 1 GainMoney wanted
    EXPECT_EQ(dear, goc::core::hire_value(w->entities().all()[man], 1));
    EXPECT_EQ(w->gangs()[1].attorney_index1, 0u);
    w->debug_set_gang_lanes(1, 10000000, 0, 0);
    const int r2 = w->debug_ai_recruit_specialist_ret(1, 27, &dear);
    EXPECT_EQ(r2, 2);
    EXPECT_EQ(w->gangs()[1].attorney_index1, static_cast<std::uint32_t>(man) + 1);
}

// Tasks 39 / 53's batch: every marked inner cell goes into area orders (kind
// Recruiting, crew 1, at most ten); the second call of the turn is the latch (+0x49 / +0x4A).
GOC_TEST(w51_170_specialist_batch_is_area_orders_and_latches) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    std::vector<goc::core::Order> batch;
    const int marks = w->debug_ai_specialist_batch(1, 26, batch);
    std::printf("  accountant scan: %d marks, %zu area order(s)\n", marks, batch.size());
    EXPECT(batch.size() <= 10);
    if (marks <= 0) EXPECT(batch.empty());
    int cells = 0;
    for (const auto& o : batch) {
        EXPECT(o.kind == goc::core::OrderKind::Recruit);
        EXPECT_EQ(static_cast<int>(o.crew), 1);
        EXPECT(o.area.count() > 0);
        cells += o.area.count();
    }
    EXPECT(cells <= marks);
    std::vector<goc::core::Order> again;
    EXPECT_EQ(w->debug_ai_specialist_batch(1, 26, again), 0);   // latched: no new scan
    EXPECT(again.empty());
}
