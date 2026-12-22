// Lane w51left (1.4, 2026-12-08): row, the rest. the last caller: a
// class-28 / 31 head's goal-13 phase-7 arm is 0x4C3DD0 case 13, not the hood arm:
// the crew down (0x4E1AC0) -> the return to base 0x4E0AB0; else the re-target 0x4E1260 asked of
// himself, and the pop only when nobody is found and (his crew gathered, 0x4C5F70, or none of
// them still has an opponent, 0x4E2630). Reads: (##).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/combat/bout.h"
#include "core/combat/combat.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    ctx->w.reanchor_systems();
    return ctx;
}

// A live street hood (raw tag 29) of a gang, not `skip`, not of `not_gang`.
std::size_t hood(World& w, std::size_t skip = SIZE_MAX, int not_gang = -2,
                 std::size_t skip2 = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == skip || i == skip2) continue;
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.gang != not_gang)
            return i;
    }
    return SIZE_MAX;
}

bool place_near(World& w, std::size_t i, int c, int r) {
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    for (int radius = 0; radius <= 4; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!mv.walkable(c + dx, r + dy)) continue;
                if (c + dx == all[i].fine_col && r + dy == all[i].fine_row) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = 48;
                all[i].sub_y = 48;
                return true;
            }
    return false;
}


const goc::game::AppAssets& assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

// Scene1 with the Actions / Cart / hit tables and the anim shapes (real row lengths).
std::unique_ptr<Ctx> fight_scene() {
    auto ctx = scene1();
    if (!ctx) return nullptr;
    const auto& a = assets();
    if (a.cart_table) ctx->w.set_cart_table(&*a.cart_table);
    if (a.actions) ctx->w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) ctx->w.set_anim_shapes(a.anim_shapes);
    return ctx;
}

const goc::core::BoutRecord* record_of(const World& w, std::size_t i) {
    for (const auto& r : w.orders().bouts())
        if (r.self == i) return &r;
    return nullptr;
}

// Two crews of different gangs: a class-28 head with three of his men, and a foe head with a man.
struct Crews {
    std::size_t head = SIZE_MAX, foe_head = SIZE_MAX, foe = SIZE_MAX;
    std::vector<std::size_t> men;
};
bool crews(World& w, Crews& c) {
    auto& all = w.entities_mutable().all_mutable();
    c.head = hood(w);
    if (c.head == SIZE_MAX) return false;
    const int g = all[c.head].gang;
    c.foe_head = hood(w, c.head, g);
    if (c.foe_head == SIZE_MAX) return false;
    const int fg = all[c.foe_head].gang;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == c.head || i == c.foe_head || p.kind != EntityKind::Person || !p.alive ||
            !p.on_map() || p.raw_tag != 29)
            continue;
        if (p.gang == g && c.men.size() < 3) c.men.push_back(i);
        else if (p.gang == fg && c.foe == SIZE_MAX) c.foe = i;
    }
    if (c.men.size() != 3 || c.foe == SIZE_MAX) return false;
    for (const std::size_t h : {c.head, c.foe_head}) {
        w.orders().clear(h);
        all[h].raw_tag = 28;
        all[h].type_index = 0;
        all[h].head_index1 = 0;
        all[h].squad.clear();
        all[h].beaten = 0;
    }
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person &&
            (all[i].head_index1 == c.head + 1 || all[i].head_index1 == c.foe_head + 1))
            all[i].head_index1 = 0;
    for (const std::size_t m : c.men) {
        w.orders().clear(m);
        all[m].head_index1 = static_cast<std::uint32_t>(c.head) + 1;
        all[m].beaten = 0;
    }
    w.orders().clear(c.foe);
    all[c.foe].head_index1 = static_cast<std::uint32_t>(c.foe_head) + 1;
    EXPECT(place_near(w, c.head, 60, 60));
    for (const std::size_t m : c.men) EXPECT(place_near(w, m, 64, 60));
    EXPECT(place_near(w, c.foe_head, 70, 66));
    EXPECT(place_near(w, c.foe, 66, 60));
    return true;
}

void assault(World& w, std::size_t head, std::size_t target) {
    Order a;
    a.kind = OrderKind::AssaultPerson;
    a.flags = goc::core::kOrderAggressive;
    a.target_index1 = static_cast<std::uint32_t>(target) + 1;
    a.target_id = w.entities().all()[target].id;
    a.set_phase(1);
    w.orders().assign(head, a);
}

}  // namespace

// 0x4C3DD0 (@0x4C4982-@0x4C498D): phase 7, no opponent, the crew down (0x4E1AC0: he and
// every +0x114 man in goal 13 with stamina <= 2, his action in its set) -> 0x4010D7 = 0x4E0AB0: the
// Assault ends in place for a kind-16 order home, SetWeapon(0) on him and his men; the goal 13 went
// with the old order.
GOC_TEST(w51_471_beaten_crew_head_goes_home_from_phase_7) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    Crews c;
    EXPECT(crews(w, c));
    if (c.head == SIZE_MAX || c.men.size() != 3 || c.foe == SIZE_MAX) return;
    all[c.head].weapon = 3;
    for (const std::size_t m : c.men) all[m].weapon = 1;
    assault(w, c.head, c.foe);
    w.debug_stage_lone_fight(c.head, 1u << 10);   // stamina 1
    for (const std::size_t m : c.men) w.debug_stage_lone_fight(m, 2u << 10);   // stamina 2
    all[c.head].action = 24;   // in 0x4E1AC0's set; 0x5DE580 reads no beaten level from it
    w.debug_fight_update(c.head);
    const auto* q = w.orders().queue(c.head);
    EXPECT(q && q->has_current());
    if (q && q->has_current()) EXPECT(q->current()->kind == OrderKind::ReturnToBase);
    EXPECT_EQ(static_cast<int>(all[c.head].weapon), 0);
    for (const std::size_t m : c.men) EXPECT_EQ(static_cast<int>(all[m].weapon), 0);
    bool head_in_13 = false;
    for (const auto& r : w.orders().bouts())
        if (r.self == c.head && r.top_is_13()) head_in_13 = true;
    EXPECT(!head_in_13);
}

// One man of the crew still fresh: not down, so no return to base; the head re-targets through
// HIMSELF (0x40510F with ecx = esi for class 1Ch, @0x4C4994-@0x4C49B3): his man's opponent's head
// (0x4E1260), free in goal 13, is found, so the goal stays. The hood arm asked his +0xBC (none),
// found nobody and popped.
GOC_TEST(w51_471_head_retargets_through_his_own_crew) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    Crews c;
    EXPECT(crews(w, c));
    if (c.head == SIZE_MAX || c.men.size() != 3 || c.foe == SIZE_MAX) return;
    all[c.head].weapon = 3;
    assault(w, c.head, c.foe);
    w.debug_stage_fight(c.men[0], c.foe, goc::core::bout_word::kStaminaMask);
    w.debug_stage_lone_fight(c.foe_head, goc::core::bout_word::kStaminaMask);
    w.debug_stage_lone_fight(c.head, 1u << 10);
    all[c.head].action = 24;
    w.debug_fight_update(c.head);
    const goc::core::BoutRecord* hr = nullptr;
    for (const auto& r : w.orders().bouts())
        if (r.self == c.head) hr = &r;
    // Found: no pop (with nobody found his empty live squad reads gathered, 0x4C5F70, and the goal
    // would pop). The base update's mirror check (0x5D2740 case 0xD) then drops the
    // pick at once, as the foe head names nobody yet: opp 0, phase 7, still in goal 13.
    EXPECT(hr != nullptr);
    if (hr) {
        EXPECT_EQ(static_cast<int>(hr->phase), 7);
        EXPECT(hr->top_is_13());
    }
    const auto* q = w.orders().queue(c.head);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::AssaultPerson);
    EXPECT_EQ(static_cast<int>(all[c.head].weapon), 3);
}

// Nobody to re-target, and 0x4E2630 finds no man of his crew with an opponent: the goal pops
// (0x407FD1) and his order stays (no return to base: the crew is not down).
GOC_TEST(w51_471_head_pops_when_his_crew_is_free) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    Crews c;
    EXPECT(crews(w, c));
    if (c.head == SIZE_MAX || c.men.size() != 3 || c.foe == SIZE_MAX) return;
    assault(w, c.head, c.foe);
    w.debug_stage_lone_fight(c.head, goc::core::bout_word::kStaminaMask);
    w.debug_fight_update(c.head);
    bool in_bout = false;
    for (const auto& r : w.orders().bouts())
        if (r.self == c.head) in_bout = true;
    EXPECT(!in_bout);
    const auto* q = w.orders().queue(c.head);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::AssaultPerson);
}

// ---- a: the Stop goal ----------------------------------------------------------------

// 0x5DE580 pushes 0x565C30(0, frames + 32 + rng & 0x1F) for a man on his knees (action 20). Its
// update, 0x5D2740 case 1 (@0x5D2990-@0x5D2A92): the get-up row is HELD on frame 0 while the count
// left exceeds the row's length; it ends (0x5E0670) only on an update that starts on frame 0 with
// the count spent, after the row has played and turned him to action 2.
GOC_TEST(w51_460a_stop_holds_the_first_frame_and_ends_on_frame_0) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = fight_scene();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t p = hood(w);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    w.orders().clear(p);
    all[p].action = 20;
    all[p].beaten = 0;
    all[p].frame = 0;
    w.debug_beaten_react(p);
    const goc::core::BoutRecord* r = record_of(w, p);
    EXPECT(r != nullptr);
    if (!r) return;
    const int c0 = r->stop_count;
    EXPECT(c0 >= 32);
    EXPECT_EQ(static_cast<int>(all[p].action), 20);
    w.debug_fight_update(p);
    EXPECT_EQ(static_cast<int>(all[p].frame), 0);   // held: the count left is past the row
    EXPECT_EQ(static_cast<int>(all[p].action), 20);
    int updates = 1;
    bool stood = false;
    while (record_of(w, p) && updates < 1000) {
        const int frame_before = all[p].frame;
        const int count_before = record_of(w, p)->stop_count;
        w.debug_fight_update(p);
        ++updates;
        stood = stood || all[p].action == 2;
        if (!record_of(w, p)) {
            EXPECT_EQ(frame_before, 0);
            EXPECT_EQ(count_before, 0);
        }
    }
    EXPECT(record_of(w, p) == nullptr);
    EXPECT(stood);
    EXPECT(updates > c0);
}

// 0x4E1C90 (vt+0xB8 of 28 / 31): a beaten head's reaction runs vt+0xB8 on each +0x114 man. A man
// still in his own goal 13 and caught on a hit row (action 19) gets the Stop ON TOP of it; while it
// lasts he is not in close combat, and when it ends (0x5E0670) goal 13 is back with his opponent.
GOC_TEST(w51_460a_head_reaction_stops_his_fighting_men) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = fight_scene();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    Crews c;
    EXPECT(crews(w, c));
    if (c.head == SIZE_MAX || c.men.size() != 3 || c.foe == SIZE_MAX) return;
    const std::size_t m = c.men[0];
    w.debug_stage_fight(m, c.foe, goc::core::bout_word::kStaminaMask);
    all[m].action = 19;
    all[m].beaten = 0;
    all[c.head].action = 20;
    all[c.head].beaten = 0;
    w.debug_beaten_react(c.head);
    const goc::core::BoutRecord* hr = record_of(w, c.head);
    EXPECT(hr != nullptr && !hr->stop_over);
    const goc::core::BoutRecord* mr = record_of(w, m);
    EXPECT(mr != nullptr);
    if (!mr) return;
    EXPECT(mr->stop_over);
    EXPECT_EQ(mr->opp1, static_cast<std::uint32_t>(c.foe) + 1);
    EXPECT(!w.orders().in_close_combat(m));
    EXPECT_EQ(static_cast<int>(all[m].action), 19);
    EXPECT_EQ(static_cast<int>(all[m].beaten), 3);
    // The men not on a hit row read no level from their action: nothing pushed.
    EXPECT(record_of(w, c.men[1]) == nullptr);
    int updates = 0;
    while (record_of(w, m) && record_of(w, m)->stop_over && updates < 1000) {
        w.debug_fight_update(m);
        ++updates;
    }
    mr = record_of(w, m);
    EXPECT(mr != nullptr);
    if (!mr) return;
    EXPECT(!mr->stop_over);
    EXPECT_EQ(mr->opp1, static_cast<std::uint32_t>(c.foe) + 1);
    EXPECT(w.orders().in_close_combat(m));
}

// GOCS v233: a Stop over a goal 13 and its count survive a save.
GOC_TEST(w51_460a_stop_over_survives_a_save) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = fight_scene();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    Crews c;
    EXPECT(crews(w, c));
    if (c.head == SIZE_MAX || c.men.size() != 3 || c.foe == SIZE_MAX) return;
    const std::size_t m = c.men[0];
    w.debug_stage_fight(m, c.foe, goc::core::bout_word::kStaminaMask);
    all[m].action = 22;
    all[m].beaten = 0;
    all[c.head].action = 19;
    all[c.head].beaten = 0;
    w.debug_beaten_react(c.head);
    const goc::core::BoutRecord* mr = record_of(w, m);
    const goc::core::BoutRecord* hr = record_of(w, c.head);
    EXPECT(mr != nullptr && mr->stop_over && hr != nullptr);
    if (!mr || !hr) return;
    const int mc = mr->stop_count, hc = hr->stop_count;
    EXPECT(hc >= 64);
    const std::string tmp = (fs::temp_directory_path() / "goc_w51left_stop_over.gocs").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto ctx2 = fight_scene();
    EXPECT(ctx2 != nullptr);
    if (!ctx2) return;
    EXPECT(goc::core::load_world_state(ctx2->w, "Scene1", tmp));
    const goc::core::BoutRecord* m2 = record_of(ctx2->w, m);
    const goc::core::BoutRecord* h2 = record_of(ctx2->w, c.head);
    EXPECT(m2 != nullptr && h2 != nullptr);
    if (m2 && h2) {
        EXPECT(m2->stop_over);
        EXPECT_EQ(static_cast<int>(m2->stop_count), mc);
        EXPECT(!h2->stop_over);
        EXPECT_EQ(static_cast<int>(h2->stop_count), hc);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
