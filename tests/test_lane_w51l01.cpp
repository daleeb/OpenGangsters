// L01 (combat): 458 / 459 / 460 / 461 pins.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/combat/choreo.h"
#include "core/entity/person_arms.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::FireSystem;
using goc::core::World;

namespace {

bool l1_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> l1_scene1() {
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

// A scripted draw sequence (each next_u32 returns the next value, then 0).
struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return i < v.size() ? v[i++] : 0; }
    void seed(std::uint32_t) override {}
};

Cell cell_of(int type, std::uint8_t kind = 0xFF) {
    Cell c;
    c.type = static_cast<std::uint8_t>(type);
    c.civic_kind = kind;
    return c;
}

Entity person_at(std::uint16_t col, std::uint16_t row, std::uint8_t tag) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.fine_col = col;
    e.fine_row = row;
    e.sub_x = 48;
    e.sub_y = 48;
    return e;
}

}  // namespace

// 0x558D00 / 0x558EC0 case 7 (@0x558DF7-@0x558E17): k = the ITERATED cell's +0x44;
// 1..2 marked, 0 only when it is the trigger, anything else (0xFF = none, 3..) not.
GOC_TEST(w51_454_church_marks_church_and_orphanage_cells) {
    const Cell trigger = cell_of(7, 1);
    const Cell church = cell_of(7, 1);
    const Cell orphanage = cell_of(7, 2);
    const Cell kitchen = cell_of(7, 3);
    EXPECT(FireSystem::footprint_member_rule(trigger, church));
    EXPECT(FireSystem::footprint_member_rule(trigger, orphanage));
    EXPECT(FireSystem::footprint_member_rule(trigger, trigger));
    EXPECT(!FireSystem::footprint_member_rule(trigger, kitchen));
}

GOC_TEST(w51_454_kitchen_trigger_marks_itself_and_churches_not_kitchens) {
    const Cell kitchen = cell_of(7, 0);
    const Cell other_kitchen = cell_of(7, 0);
    const Cell church = cell_of(7, 1);
    EXPECT(FireSystem::footprint_member_rule(kitchen, kitchen));          // k == 0: the trigger
    EXPECT(!FireSystem::footprint_member_rule(kitchen, other_kitchen));   // k == 0: not the trigger
    EXPECT(FireSystem::footprint_member_rule(kitchen, church));           // the trigger's own kind is not read
}

GOC_TEST(w51_454_subkind_ff_never_marked) {
    const Cell trigger = cell_of(7, 1);
    const Cell none = cell_of(7, 0xFF);
    EXPECT(!FireSystem::footprint_member_rule(trigger, none));
    // a non-charity trigger marks no type-7 cell (vt+0x20 != 7 -> no)
    const Cell lot = cell_of(1);
    EXPECT(!FireSystem::footprint_member_rule(lot, cell_of(7, 1)));
}

// Types 0 / 4 / 5 / 10+ are the default arm (cases 4, 5 in the default list): never marked,
// not even the trigger itself; 1 / 2 mark only the trigger.
GOC_TEST(w51_454_type5_trigger_not_self_marked) {
    for (const int t : {0, 4, 5, 10, 11}) {
        const Cell c = cell_of(t);
        EXPECT(!FireSystem::footprint_member_rule(c, c));
    }
    const Cell lot = cell_of(1);
    EXPECT(FireSystem::footprint_member_rule(lot, lot));
    EXPECT(!FireSystem::footprint_member_rule(lot, cell_of(1)));
    const Cell two = cell_of(2);
    EXPECT(FireSystem::footprint_member_rule(two, two));
    EXPECT(!FireSystem::footprint_member_rule(two, cell_of(2)));
    // 6 / 8: the same type in the block; 3 / 9: the trigger, or a linked part.
    EXPECT(FireSystem::footprint_member_rule(cell_of(6), cell_of(6)));
    EXPECT(FireSystem::footprint_member_rule(cell_of(8), cell_of(8)));
    EXPECT(!FireSystem::footprint_member_rule(cell_of(8), cell_of(6)));
    Cell master = cell_of(3);
    master.fine_col = 12;
    master.fine_row = 7;
    Cell part = cell_of(3);
    part.master_col = 12;
    part.master_row = 7;
    EXPECT(FireSystem::footprint_member_rule(master, master));
    EXPECT(FireSystem::footprint_member_rule(master, part));
    part.master_col = 13;
    EXPECT(!FireSystem::footprint_member_rule(master, part));
}

// The blast's occupant reach is the class's vt+0xD0 forwarding, not the works mask: a struck
// charity reaches the struck cell alone; a shop its parts; a municipal cell the same +0x44.
GOC_TEST(w51_454_blast_on_charity_reaches_struck_cell_only) {
    const Cell church = cell_of(7, 1);
    const Cell orphanage = cell_of(7, 2);
    EXPECT(goc::core::fire_blast_reach(church, church));
    EXPECT(!goc::core::fire_blast_reach(church, orphanage));
    EXPECT(!goc::core::fire_blast_reach(cell_of(1), cell_of(1)));
    EXPECT(!goc::core::fire_blast_reach(cell_of(6), cell_of(6)));
    EXPECT(!goc::core::fire_blast_reach(cell_of(5), cell_of(5)));
    Cell shop = cell_of(3);
    shop.fine_col = 4;
    shop.fine_row = 4;
    Cell part = cell_of(3);
    part.master_col = 4;
    part.master_row = 4;
    EXPECT(goc::core::fire_blast_reach(shop, part));
    Cell hall1 = cell_of(8, 1), hall2 = cell_of(8, 2), hall1b = cell_of(8, 1);
    EXPECT(goc::core::fire_blast_reach(hall1, hall1b));
    EXPECT(!goc::core::fire_blast_reach(hall1, hall2));
}

GOC_TEST(savestate_w51_454_churned_charity_keeps_subkind) {
    if (!l1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    std::size_t idx = SIZE_MAX;
    for (std::size_t i = 0; i < grid->cells().size(); ++i)
        if (grid->cells()[i].type == 1 && grid->cells()[i].master_col == 0xFFFF) { idx = i; break; }
    EXPECT(idx != SIZE_MAX);
    if (idx == SIZE_MAX) return;
    Cell& c = grid->cells_mutable()[idx];
    c.type = 7;
    c.civic_kind = 2;
    grid->log_churn(idx);
    const std::string tmp = (fs::temp_directory_path() / "w51l01_churn.sav").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = l1_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(w2->grid() != nullptr);
    if (w2->grid()) {
        EXPECT_EQ(static_cast<int>(w2->grid()->cells()[idx].type), 7);
        EXPECT_EQ(static_cast<int>(w2->grid()->cells()[idx].civic_kind), 2);
    }
    EXPECT(goc::core::current_save_version() >= 121u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x5DC080 @0x5DC0AF: on a German host (dword_902860 == 7) a living person is put in
// life state 4 and dies through vt+0x30 at once, before the order block and every draw.
GOC_TEST(w51_461_german_fire_kills_at_once) {
    goc::core::BurnEnv env;
    env.die_at_once = true;
    Entity e = person_at(10, 10, 16);
    ScriptRng r;
    r.v = {1, 1, 1, 1, 1};
    EXPECT(goc::core::set_on_fire(e, env, r));
    EXPECT(!e.alive);
    EXPECT(!e.burning);
    EXPECT_EQ(static_cast<int>(e.action), 13);
    EXPECT_EQ(r.i, 0u);   // no draw
    EXPECT(!goc::core::set_on_fire(e, env, r));   // a dead person does not catch fire
}

GOC_TEST(w51_461_default_host_is_not_german) {
    World w;
    EXPECT(!w.host_german());
    goc::core::BurnEnv env;   // the default env: the burning run, three draws on the street
    Entity e = person_at(10, 10, 16);
    ScriptRng r;
    r.v = {1, 1, 37};
    EXPECT(goc::core::set_on_fire(e, env, r));
    EXPECT(e.burning);
    EXPECT_EQ(r.i, 3u);
    w.set_host_german(true);
    EXPECT(w.host_german());
}

// ---- 459: the bout pins ---------------------------------------------------------

namespace {

std::optional<World> l1_fight_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}

std::size_t l1_find_hood(World& w, int gang, int skip) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;   // the command
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29) && skip-- == 0)
            return i;
    }
    return all.size();
}

const goc::core::BoutRecord* l1_record(const World& w, std::size_t self) {
    for (const auto& r : w.orders().bouts())
        if (r.self == self) return &r;
    return nullptr;
}

void l1_one_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

// Two hoods in contact on open ground with a staged bout.
bool l1_stage(World& w, std::size_t& a, std::size_t& t, bool command_t = false) {
    l1_one_tick(w);   // the order system takes its world context at the first tick
    a = l1_find_hood(w, 0, 1);
    t = command_t ? w.designated_boss_index1(1) - 1 : l1_find_hood(w, 1, 1);
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    if (a >= all.size() || t >= all.size()) return false;
    const auto* grid = w.grid();
    Entity& ea = all[a];
    Entity& et = all[t];
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c + 1),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                ea.fine_col = static_cast<std::uint16_t>(ea.fine_col + c);
                ea.fine_row = static_cast<std::uint16_t>(ea.fine_row + r);
                et.fine_col = static_cast<std::uint16_t>(ea.fine_col + 1);
                et.fine_row = ea.fine_row;
                ea.sub_x = ea.sub_y = et.sub_x = et.sub_y = 48;
                w.debug_stage_fight(a, t, 0);
                return true;
            }
        }
    return false;
}

}  // namespace

// A: phase 7 with no opponent. 0x5D2740 @0x5D5A18: only class 16 pops; every other class
// stays in goal 13 (a gang-less hood takes the base arm, 0x6F6074 gang code 15). A hood with a
// gang goes through the hood arm and pops when his leader is not fighting. A BURNING opponent is
// not in the pop list (f.2717), so the survivor takes opp 0, phase 7 (the mirror arm f.2725), and
// (the cap, is NOT DONE: the stranded record stays until the cap at 2048 updates.)
GOC_TEST(w51_458_phase7_no_arm_stays) {
    if (!l1_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int gang_less = 0; gang_less < 3; ++gang_less) {   // 0 gang hood, 1 gang-less, 2 the command
        auto w = l1_fight_world();
        EXPECT(w.has_value());
        if (!w) return;
        std::size_t a = 0, t = 0;
        if (!l1_stage(*w, a, t, gang_less == 2)) { std::printf("  (skipped: no open ground)\n"); return; }
        auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        all[t].head_index1 = 0;
        // Nobody leads him: a leader's next order would end his fight (0x4D7B90 -> 0x568CF0).
        for (Entity& e : all) std::erase(e.squad, static_cast<std::uint32_t>(t) + 1);
        all[t].squad_leader1 = 0;
        if (gang_less == 1) all[t].gang = -1;
        all[a].burning = true;   // the opponent goes up in flames
        l1_one_tick(*w);
        const auto* r = l1_record(*w, t);
        if (gang_less != 0) {   // gang-less hood and command: the base arm, they stay
            EXPECT(r != nullptr);
            if (r) {
                EXPECT_EQ(static_cast<int>(r->phase), 7);
                EXPECT_EQ(static_cast<int>(r->opp1), 0);
            }
            // It is still there long after the pairing broke (until the recode's cap, NOT DONE).
            for (int i = 0; i < 1500; ++i) {
                all[a].burning = false;
                l1_one_tick(*w);
            }
            const auto* r2 = l1_record(*w, t);
            EXPECT(r2 != nullptr);
            if (r2) EXPECT(r2->age > 500);
        } else {
            // the hood arm: no leader fighting, nobody to re-target -> popped by the next update
            for (int i = 0; i < 6 && l1_record(*w, t); ++i) l1_one_tick(*w);   // bout updates run every other tick
            EXPECT(l1_record(*w, t) == nullptr);
        }
    }
}

// 4A (helper) / C: vt+0x148 of a crew head is the majority test of 0x4E0950:
// armed himself, or `(1 + men) / 2 < armed men`.
GOC_TEST(w51_458_head_armed_by_majority) {
    std::vector<Entity> all;
    Entity head = person_at(10, 10, 28);
    head.gang = 0;
    all.push_back(head);
    for (int i = 0; i < 3; ++i) {
        Entity m = person_at(10, 10, 29);
        m.gang = 0;
        m.head_index1 = 1;
        all.push_back(m);
    }
    all[1].weapon = 9;
    all[2].weapon = 3;
    EXPECT(!goc::core::vt148_armed(all, 1, nullptr));   // v3 = 4, v2 = 2: 4 / 2 = 2 < 2 is false
    all[3].weapon = 1;
    EXPECT(goc::core::vt148_armed(all, 1, nullptr));    // v2 = 3 > 2
    all[2].weapon = 0;
    all[3].weapon = 0;
    EXPECT(!goc::core::vt148_armed(all, 1, nullptr));   // one armed man of three
    all[0].weapon = 9;
    EXPECT(goc::core::vt148_armed(all, 1, nullptr));    // armed himself: always
    EXPECT(goc::core::vt148_armed(all, 2, nullptr));    // a hood: his own byte
    EXPECT(!goc::core::vt148_armed(all, 3, nullptr));
    EXPECT_EQ(goc::core::roster_staff(all, 1).size(), 3u);
}
