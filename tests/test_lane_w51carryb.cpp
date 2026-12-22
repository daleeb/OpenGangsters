// Lane w51carry-b (1.4, 2026-12-07): row, second half.
// 4A / 4B (the armed tests: a gun in hand, not "every made man"; a gunless shooter
// keeps weapon 0 and always misses) and (0x4E0AB0, the return to base, and its Assault /
// Kidnap callers). The retail reads are
// (## W51-W51CARRY-B).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/combat/combat.h"
#include "core/entity/person_arms.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

struct CountRng final : goc::core::IRng {
    std::uint32_t x = 12345;
    std::size_t drawn = 0;
    std::uint32_t next_u32() override {
        ++drawn;
        x = x * 1103515245u + 12345u;
        return x >> 8;
    }
    void seed(std::uint32_t s) override { x = s; }
};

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

bool shooting_at(const World& w, std::size_t i, std::size_t target) {
    const auto* q = w.orders().queue(i);
    return q && q->has_current() && q->current()->kind == OrderKind::Shoot &&
           q->current()->target_index1 == static_cast<std::uint32_t>(target) + 1;
}

}  // namespace

// ---- 4B ------------------------------------------------------------------------------

// 0x6F22D0: the in-reach switch has arms for codes 1 / 2 / 3 / 9 / 10 only; any other
// code (0 = no gun) takes the default v39 = 0 and phase 4. 0x5A80A0: a code
// with no hit row has chance 0, so 0x6F7490's roll always misses, its two draws made.
GOC_TEST(w51_453_gunless_code_never_in_reach_never_hits) {
    EXPECT_EQ(goc::core::weapon_chase_range(0), -1);
    EXPECT_EQ(goc::core::weapon_chase_range(4), -1);
    EXPECT_EQ(goc::core::weapon_chase_range(11), -1);
    EXPECT_EQ(goc::core::weapon_chase_range(9), 1);
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    const auto t = goc::data::HitDamageTables::load_from_dir(dd);
    if (!t) { std::printf("  (skipped: no tables)\n"); return; }
    CountRng rng;
    for (int k = 0; k < 400; ++k) {
        const std::size_t before = rng.drawn;
        EXPECT(goc::core::fire_shot(*t, 8, 1, 0, k % 8, rng) ==
               goc::core::ShotResult::MissOrGraze);
        EXPECT_EQ(rng.drawn - before, 2u);   // wobble 0x189, roll 0x18A
    }
}

// A player Shoot order on a hood with no gun (0x568870 case 3 compiles the goal with no weapon
// test): he fires weapon 0 (SetPhase 0x6F63F0: anim set := +0xC4 = 0), never the gang
// armory's best gun, and never kills.
GOC_TEST(w51_453_gunless_shooter_keeps_weapon_zero) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t atk = hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    // The armory holds a tommy gun: the old stand-in fired it.
    for (int slot = 0; slot < 10; ++slot)
        w.debug_set_armory(static_cast<std::size_t>(all[atk].gang), slot, 5);
    EXPECT(place_near(w, atk, 60, 60));
    EXPECT(place_near(w, vic, all[atk].fine_col + 2, all[atk].fine_row));
    all[atk].weapon = 0;
    all[atk].firearms = 255;
    all[vic].weapon = 0;
    all[vic].stealth = 0;
    w.orders().clear(atk);
    w.orders().clear(vic);
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);
    for (int t = 0; t < 400; ++t) {
        w.debug_run_ticks(1);
        EXPECT_EQ(static_cast<int>(all[atk].weapon), 0);
        EXPECT(all[atk].anim_set == 0 || all[atk].anim_set == 7);
    }
    EXPECT(all[vic].alive);
}

// ---- 4A ------------------------------------------------------------------------------

// The reactor gate: 0x6F7360 reads the man's own +0xC4; every gang engage (the hood's
// vt+0x14C, the head's 0x4C8520 and each man it hands a candidate to) ends in it. A gunless
// crew mate never returns fire; an armed victim does.
GOC_TEST(w51_453_unarmed_mate_never_returns_fire) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t atk = hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    std::size_t mate = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mate == SIZE_MAX; ++i)
        if (i != vic && i != atk && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 29 && all[i].gang == all[vic].gang)
            mate = i;
    EXPECT(mate != SIZE_MAX);
    if (mate == SIZE_MAX) return;
    EXPECT(place_near(w, atk, 60, 60));
    EXPECT(place_near(w, vic, all[atk].fine_col, all[atk].fine_row));
    EXPECT(place_near(w, mate, all[vic].fine_col, all[vic].fine_row));
    for (const std::size_t i : {atk, vic, mate}) {
        all[i].firearms = 8;
        all[i].stealth = 255;
        w.orders().clear(i);
    }
    all[atk].weapon = 9;
    all[vic].weapon = 9;
    all[mate].weapon = 0;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);
    bool vic_reacted = false, mate_reacted = false;
    for (int t = 0; t < 40; ++t) {
        w.debug_run_ticks(1);
        vic_reacted = vic_reacted || shooting_at(w, vic, atk);
        mate_reacted = mate_reacted || shooting_at(w, mate, atk);
    }
    // Re-pin (carry r7): the victim hood does not return fire by himself any more (0x6F1DD0
    // forwards a shot to his head, whose 0x4C8520 spread may or may not hand him a Shoot): only the
    // mate's refusal stays pinned, the 0x6F7360 gun gate (L33) - an unarmed man is handed nothing.
    (void)vic_reacted;
    EXPECT(!mate_reacted);
}

// ---- ---------------------------------------------------------------------------------

// 0x4E0AB0: the current order ends in place (the pending queue is not touched), a kind-16
// order to the command's +0x2D0 (the gang HQ) becomes current, and SetWeapon(0) runs
// on him (L71) and on every man of his +0x114 list, the dead included, drawing nothing.
GOC_TEST(w51_471_return_to_base_unarms_the_whole_crew) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t head = hood(w);
    EXPECT(head != SIZE_MAX);
    if (head == SIZE_MAX) return;
    const int g = all[head].gang;
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 3; ++i)
        if (i != head && all[i].kind == EntityKind::Person && all[i].raw_tag == 29 &&
            all[i].gang == g)
            men.push_back(i);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    all[head].raw_tag = 28;
    all[head].type_index = 0;
    all[head].weapon = 3;
    w.orders().clear(head);   // (clear() frees a leader's squad: the list is built after it)
    all[head].squad.clear();
    for (const std::size_t m : men) {
        all[m].head_index1 = static_cast<std::uint32_t>(head) + 1;
        all[m].weapon = 1;
        all[head].squad.push_back(static_cast<std::uint32_t>(m) + 1);
    }
    all[men[0]].alive = false;   // no life test on the list walk
    Order a;
    a.kind = OrderKind::AssaultPerson;
    a.flags = goc::core::kOrderAggressive | goc::core::kOrderReport;
    a.target_index1 = static_cast<std::uint32_t>(men[1]) + 1;
    a.set_phase(1);
    w.orders().assign(head, a);
    Order next;
    next.kind = OrderKind::GoTo;
    next.dest_col = 10;
    next.dest_row = 10;
    w.orders().assign(head, next);
    const std::int32_t* ar = w.armory(static_cast<std::size_t>(g));
    std::vector<std::int32_t> armory_before;
    if (ar) armory_before.assign(ar, ar + 10);
    const std::uint32_t gen = w.orders().queue(head)->generation();
    CountRng rng;
    w.orders().return_to_base(head, w.movement(), w.entities_mutable(), rng);
    EXPECT_EQ(rng.drawn, 0u);
    EXPECT_EQ(static_cast<int>(all[head].weapon), 0);
    for (const std::size_t m : men) EXPECT_EQ(static_cast<int>(all[m].weapon), 0);
    if (ar) EXPECT(std::vector<std::int32_t>(ar, ar + 10) == armory_before);
    const auto* q = w.orders().queue(head);
    EXPECT(q->has_current());
    EXPECT(q->current()->kind == OrderKind::ReturnToBase);
    EXPECT_EQ(static_cast<int>(q->current()->phase()), 0);
    EXPECT_EQ(q->generation(), gen);   // in place: no 0x4C5D70 done path
    EXPECT_EQ(q->pending_count(), 1u);
    EXPECT(q->pending().front().kind == OrderKind::GoTo);
    const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
    if (gd.hq_col >= 0) {
        EXPECT_EQ(static_cast<int>(q->current()->dest_col), gd.hq_col);
        EXPECT_EQ(static_cast<int>(q->current()->dest_row), gd.hq_row);
    }
}

// 0x4D6060 0x4D45B0: shot at, an unarmed executor (vt+0x148: no gun and his
// armed men not a majority, 0x4E0950) goes home (0x4010D7 = 0x4E0AB0); an armed one stays on his
// order and engages (vt+0x14C).
GOC_TEST(w51_471_unarmed_executor_shot_at_goes_home) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t head = hood(w);
    EXPECT(head != SIZE_MAX);
    if (head == SIZE_MAX) return;
    const std::size_t foe = hood(w, head, all[head].gang);
    const std::size_t man = hood(w, head, all[foe].gang, foe);
    EXPECT(foe != SIZE_MAX && man != SIZE_MAX);
    if (foe == SIZE_MAX || man == SIZE_MAX) return;
    all[head].raw_tag = 28;
    all[head].type_index = 0;
    all[man].gang = all[head].gang;
    all[man].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[head].squad = {static_cast<std::uint32_t>(man) + 1};
    EXPECT(place_near(w, head, 60, 60));
    EXPECT(place_near(w, foe, all[head].fine_col + 2, all[head].fine_row));
    EXPECT(place_near(w, man, all[head].fine_col, all[head].fine_row));
    const auto assault = [&] {
        w.orders().clear(head);
        Order a;
        a.kind = OrderKind::AssaultPerson;
        a.target_index1 = static_cast<std::uint32_t>(foe) + 1;
        a.target_id = all[foe].id;
        a.set_phase(1);
        w.orders().assign(head, a);
        all[man].head_index1 = static_cast<std::uint32_t>(head) + 1;
        all[head].squad = {static_cast<std::uint32_t>(man) + 1};
    };
    CountRng rng;
    // One armed man of two (him + one): 2 / 2 = 1 < 1 is false -> unarmed.
    all[head].weapon = 0;
    all[man].weapon = 0;
    assault();
    EXPECT(w.orders().shoot_back_or_go_home(head, static_cast<std::uint32_t>(foe) + 1, all[foe].id,
                                            w.movement(), w.entities_mutable(), rng));
    EXPECT(w.orders().queue(head)->current()->kind == OrderKind::ReturnToBase);
    // Armed himself: he answers with vt+0x14C (0x4C8520 -> 0x6F7360 on himself) and keeps no
    // kind-16 order.
    all[head].weapon = 9;
    assault();
    EXPECT(!w.orders().shoot_back_or_go_home(head, static_cast<std::uint32_t>(foe) + 1,
                                             all[foe].id, w.movement(), w.entities_mutable(),
                                             rng));
    EXPECT(shooting_at(w, head, foe));
    EXPECT(goc::core::vt148_armed(all, static_cast<std::uint32_t>(head) + 1, nullptr));
}

// ---- ---------------------------------------------------------------------------------

namespace {

struct Ambush {
    std::size_t killer = SIZE_MAX, vict = SIZE_MAX, def = SIZE_MAX, man = SIZE_MAX;
    goc::core::Cell* house = nullptr;
};

// A Kill on an accountant (never a defender) inside a business, the hunter on its doorstep, one
// rival hood `def` inside and one more rival hood `man` out on the street; nobody else inside.
Ambush stage_ambush(World& w) {
    Ambush a;
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    a.killer = hood(w);
    if (a.killer == SIZE_MAX) return a;
    const int kg = all[a.killer].gang;
    a.vict = hood(w, a.killer, kg);
    if (a.vict == SIZE_MAX) return a;
    const int vg = all[a.vict].gang;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == a.killer || i == a.vict || p.kind != EntityKind::Person || !p.alive ||
            !p.on_map() || p.raw_tag != 29 || p.gang != vg)
            continue;
        if (a.def == SIZE_MAX) a.def = i;
        else if (a.man == SIZE_MAX) { a.man = i; break; }
    }
    if (a.man == SIZE_MAX) return a;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.kind_code < 1 || c.kind_code > 10) continue;
        if (mv.walkable(c.fine_col, c.fine_row)) continue;
        bool doorstep = false;
        for (int dy = -2; dy <= 2 && !doorstep; ++dy)
            for (int dx = -2; dx <= 2 && !doorstep; ++dx)
                if (mv.walkable(c.fine_col + dx, c.fine_row + dy)) doorstep = true;
        if (doorstep) {
            a.house = &c;
            break;
        }
    }
    if (!a.house) return a;
    a.house->runner_gang = -1;
    all[a.vict].raw_tag = 26;
    for (const std::size_t i : {a.vict, a.def}) {
        all[i].fine_col = a.house->fine_col;
        all[i].fine_row = a.house->fine_row;
        w.orders().clear(i);
    }
    for (std::size_t i = 0; i < all.size(); ++i)   // nobody else inside
        if (i != a.vict && i != a.killer && i != a.def && all[i].on_map() &&
            all[i].kind == EntityKind::Person) {
            const goc::core::Cell* c = grid->at(all[i].fine_col, all[i].fine_row);
            if (c && (c == a.house || (c->master_col == a.house->fine_col &&
                                       c->master_row == a.house->fine_row)))
                all[i].custody = true;
        }
    all[a.man].custody = false;
    EXPECT(place_near(w, a.killer, a.house->fine_col, a.house->fine_row));
    EXPECT(place_near(w, a.man, a.house->fine_col + 6, a.house->fine_row + 6));
    w.orders().clear(a.man);
    all[a.killer].stealth = 0;
    all[a.killer].weapon = 9;
    all[a.vict].seen_cooldown[static_cast<std::size_t>(kg)] = 166;
    return a;
}

void run_kill(World& w, const Ambush& a) {
    auto& all = w.entities_mutable().all_mutable();
    Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(a.vict) + 1;
    o.target_id = all[a.vict].id;
    w.orders().clear(a.killer);
    w.orders().assign(a.killer, o);
    for (int t = 0; t < 3000 && w.orders().queue(a.killer)->has_current(); ++t)
        w.debug_run_ticks(1);
}

}  // namespace

// 0x665A90: vt+0x58(intruder gang) on the object at the order position (0x61FBE0: +0x07
// in 1..10, the occupier a class 28..31 of his gang) -> LABEL_15, no fight. A killer entering his
// own gang's building is not ambushed by the rival inside, who would cut him down otherwise.
GOC_TEST(w51_473_own_gang_building_no_fight) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool own : {false, true}) {
        auto ctx = scene1();
        EXPECT(ctx != nullptr);
        if (!ctx) return;
        World& w = ctx->w;
        const Ambush a = stage_ambush(w);
        EXPECT(a.house != nullptr);
        if (!a.house) return;
        auto& all = w.entities_mutable().all_mutable();
        all[a.killer].firearms = 0;   // atk 0: he loses every round
        all[a.def].firearms = 200;
        if (own) a.house->runner_gang = static_cast<std::int8_t>(all[a.killer].gang);
        run_kill(w, a);
        std::printf("  own %d: killer %d def %d vict %d\n", own ? 1 : 0, int(all[a.killer].alive),
                    int(all[a.def].alive), int(all[a.vict].alive));
        EXPECT_EQ(all[a.killer].alive, own);
        EXPECT(all[a.def].alive);
    }
}

// 0x665A90: a class-28 / 31 defender brings every man of his +0x114 list in state 0,
// wherever he stands. An intruder who wins every round (atk 255 against def 0) cuts down the head
// inside and his man out on the street too; a class-29 defender brings nobody.
GOC_TEST(w51_473_head_defender_brings_his_crew_from_anywhere) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool head : {false, true}) {
        auto ctx = scene1();
        EXPECT(ctx != nullptr);
        if (!ctx) return;
        World& w = ctx->w;
        const Ambush a = stage_ambush(w);
        EXPECT(a.house != nullptr);
        if (!a.house) return;
        auto& all = w.entities_mutable().all_mutable();
        all[a.killer].firearms = 255;
        all[a.def].firearms = 0;
        all[a.man].firearms = 0;
        all[a.def].squad = {static_cast<std::uint32_t>(a.man) + 1};
        all[a.man].head_index1 = static_cast<std::uint32_t>(a.def) + 1;
        if (head) {
            all[a.def].raw_tag = 28;
            all[a.def].type_index = 0;
        }
        run_kill(w, a);
        std::printf("  head %d: killer %d def %d man %d\n", head ? 1 : 0,
                    int(all[a.killer].alive), int(all[a.def].alive), int(all[a.man].alive));
        EXPECT(all[a.killer].alive);
        EXPECT(!all[a.def].alive);
        EXPECT_EQ(all[a.man].alive, !head);
    }
}

// ---- (part) --------------------------------------------------------------------------

// 0x5D6B70 case 4: the base person's answer to a shot is the flee vt+0xF8 =
// 0x5DBF30 unless his top goal is 13. The command's vtable 0x781428 carries 0x5D6B70 at +0x5C
// and has no vt+0x14C, so a boss shot on the street runs (flee_from1 names the shooter); he
// never returns fire.
GOC_TEST(w51_455_command_flees_when_shot) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t atk = hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    std::size_t boss = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4 && boss == SIZE_MAX; ++g) {
        if (static_cast<int>(g) == all[atk].gang) continue;
        const std::uint32_t b1 = w.designated_boss_index1(g);
        if (b1 != 0 && b1 <= all.size() && all[b1 - 1].alive) boss = b1 - 1;
    }
    EXPECT(boss != SIZE_MAX);
    if (boss == SIZE_MAX) return;
    EXPECT(place_near(w, boss, 60, 60));
    EXPECT(place_near(w, atk, all[boss].fine_col + 2, all[boss].fine_row));
    all[atk].weapon = 9;
    all[atk].firearms = 1;     // misses: the boss lives to answer
    all[boss].stealth = 255;
    w.orders().clear(atk);
    w.orders().clear(boss);
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(boss) + 1;
    o.target_id = all[boss].id;
    w.orders().assign(atk, o);
    bool fled = false, shot_back = false;
    for (int t = 0; t < 200 && !fled; ++t) {
        w.debug_run_ticks(1);
        fled = all[boss].flee_from1 == static_cast<std::uint32_t>(atk) + 1;
        shot_back = shot_back || shooting_at(w, boss, atk);
    }
    EXPECT(fled || !all[boss].alive);
    EXPECT(!shot_back);
}
