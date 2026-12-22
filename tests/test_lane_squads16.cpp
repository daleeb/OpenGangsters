// Lane squads r16: 0x4E13F0's victim +0x114 men Stops. Retail anchors in each
// pin: 0x4E13F0 (@0x4E1555-@0x4E15DE), 0x4E1790 (the submit), 0x4DCC30.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::World;

namespace {

std::optional<World> s16_scene1() {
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

bool s16_pick(World& w, std::size_t& man, std::size_t& civ) {
    const auto& all = w.entities().all();
    man = civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].squad.empty())
            man = i;
    if (man == SIZE_MAX) return false;
    for (std::size_t k = 0; k < w.civilians().civilian_count() && civ == SIZE_MAX; ++k) {
        const auto p = w.civilians().probe(k);
        if (!p.walking || p.entity >= all.size() || !all[p.entity].alive) continue;
        const Entity& c = all[p.entity];
        if (c.marker1 != 0 || !c.on_map()) continue;
        civ = p.entity;
    }
    if (civ == SIZE_MAX) return false;
    auto& am = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (int r = 3; r <= 8; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int c = am[civ].fine_col + dx, rr = am[civ].fine_row + dy;
                if (w.movement().walkable(c, rr)) {
                    am[man].fine_col = static_cast<std::uint16_t>(c);
                    am[man].fine_row = static_cast<std::uint16_t>(rr);
                    return true;
                }
            }
    return false;
}

// Re-stage (gapmisc round 12): a class-28 man off his gang's spot with no order
// takes 0x4C3DD0's idle arm (an order home) and is walking away before the captor is round him. A
// posted manager (+0x150 bit 0: a free business cell names him, 0x4C3DD0) stands, so the rig
// posts the victim it made a class 28, as a kidnapped shop manager is.
void s16_post(World& w, std::size_t man) {
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (goc::core::Cell& c : grid.cells_mutable())
        if (c.is_business() && c.runner_entity == 0 && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF) {
            c.runner_entity = static_cast<std::uint32_t>(man) + 1;
            const_cast<EntityStore&>(w.entities()).all_mutable()[man].post_cleared = false;
            return;
        }
}

struct Rig {
    std::optional<World> ow;
    std::size_t man = SIZE_MAX, vic = SIZE_MAX;
    std::vector<std::size_t> men;
    bool ok = false;
};

// A class-28 victim of another gang with `crew` hoods on his +0x114, beside a walking civilian;
// the captor (a hood of gang A, unarmed, nobody known) kidnaps him. vic_fists / man_fists decide
// the contest 0x4E1790 (255 vs 0: the captor loses; 0 vs 255: the victim submits).
void s16_rig(Rig& r, int vic_fists, int man_fists, int crew) {
    r.ow = s16_scene1();
    if (!r.ow) return;
    World& w = *r.ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t civ = 0;
    if (!s16_pick(w, r.man, civ)) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (std::size_t i = 0; i < all.size() && r.vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[r.man].gang &&
            !all[i].arrested && !all[i].custody)
            r.vic = i;
    if (r.vic == SIZE_MAX) return;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == r.vic + 1 || all[i].head_index1 == r.man + 1)
            all[i].head_index1 = 0;
    for (std::size_t i = 0; i < all.size() && static_cast<int>(r.men.size()) < crew; ++i)
        if (i != r.vic && i != r.man && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].gang == all[r.vic].gang && all[i].raw_tag == 29 &&
            !all[i].arrested && !all[i].custody) {
            all[i].head_index1 = static_cast<std::uint32_t>(r.vic) + 1;
            all[i].skills_aux[1] = 0;
            w.orders().clear(i);
            r.men.push_back(i);
        }
    if (static_cast<int>(r.men.size()) < crew) return;
    w.orders().clear(r.vic);
    all[r.vic].raw_tag = 28;
    all[r.vic].type_index = 28;
    all[r.vic].weapon = 0;
    all[r.vic].identity_known_mask = 0;
    all[r.man].identity_known_mask = 0;
    all[r.vic].squad.clear();
    all[r.vic].fine_col = all[civ].fine_col;
    all[r.vic].fine_row = all[civ].fine_row;
    all[r.vic].sub_x = all[r.vic].sub_y = 48;
    all[r.man].weapon = 0;
    all[r.man].head_index1 = 0;
    all[r.vic].skills_aux[1] = static_cast<std::uint8_t>(vic_fists);
    all[r.man].skills_aux[1] = static_cast<std::uint8_t>(man_fists);
    w.reanchor_systems();
    s16_post(w, r.vic);
    w.orders().clear(r.man);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(r.vic) + 1;
    o.target_id = all[r.vic].id;
    o.money = 10;
    w.orders().assign(r.man, o);
    r.ok = true;
}

// Run until the Kidnap reaches phase 8 (the surround; the answer 1 has been given), then return.
bool s16_to_surround(Rig& r) {
    World& w = *r.ow;
    for (int t = 0; t < 4000 && w.orders().queue(r.man)->has_current(); ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(r.man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) return false;
        if (o->phase() == 8) return true;
    }
    return false;
}

}  // namespace

// 0x4E13F0 @0x4E1555-@0x4E15DE (the answer, before the contest): each +0x114 man of the victim gets
// Stop(0, 12000, captor) on his emptied order, whatever the contest will say.
GOC_TEST(squads_r16_victims_men_get_stop_12000_on_the_captor_at_the_answer_4E13F0) {
    Rig r;
    s16_rig(r, 0, 255, 2);
    if (!r.ow) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.ok);
    if (!r.ok) return;
    World& w = *r.ow;
    EXPECT(s16_to_surround(r));
    const std::uint32_t cap1 = static_cast<std::uint32_t>(r.man) + 1;
    for (const std::size_t m : r.men) {
        int c = 0;
        std::uint32_t t1 = 0;
        EXPECT(w.orders().stop12_of(m, c, t1));
        EXPECT_EQ(t1, cap1);
        EXPECT(c <= 12000 && c >= 11000);
        EXPECT(w.orders().stop12_crew_of(m));      // before the contest: no hold yet
        EXPECT(!w.orders().stop12_hold_of(m));
        EXPECT(!w.entities().all()[m].arrested);
    }
    int c = 0;
    std::uint32_t t1 = 0;
    EXPECT(w.orders().stop12_of(r.vic, c, t1));    // the victim's own (round 10)
    EXPECT(w.orders().stop12_crew_of(r.vic));
    EXPECT(!w.orders().stop12_hold_of(r.vic));
    EXPECT(!w.entities().all()[r.vic].arrested);
    EXPECT_EQ(w.entities().all()[r.vic].escort_officer, 0u);
}

// 0x4E1790: the submit holds the men (+0x84 |= 0x80 | 0x80000); the Stop they stood
// since the answer stays, now under their hold (the 0x4DCC30 release deletes it with his order).
GOC_TEST(squads_r16_a_submitted_victims_men_keep_their_stop_as_the_hold_4E1790) {
    Rig r;
    s16_rig(r, 0, 255, 2);
    if (!r.ow) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.ok);
    if (!r.ok) return;
    World& w = *r.ow;
    EXPECT(s16_to_surround(r));
    bool submitted = false;
    for (int t = 0; t < 4000 && !submitted; ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(r.man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        if (o->phase() == 3) submitted = true;
    }
    EXPECT(submitted);
    for (const std::size_t m : r.men) {
        EXPECT(w.entities().all()[m].arrested);
        EXPECT(w.orders().stop12_hold_of(m));
        EXPECT(!w.orders().stop12_crew_of(m));
        int c = 0;
        std::uint32_t t1 = 0;
        EXPECT(w.orders().stop12_of(m, c, t1));
        EXPECT_EQ(t1, static_cast<std::uint32_t>(r.man) + 1);
    }
    // Let go (the release 0x4DCC30 / 0x4DA9D0): bit 0x80 off, the hold's Stop goes with it.
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (const std::size_t m : r.men) all[m].arrested = false;
    w.debug_run_ticks(2);
    for (const std::size_t m : r.men) {
        int c = 0;
        std::uint32_t t1 = 0;
        EXPECT(!w.orders().stop12_of(m, c, t1));
    }
}

// The open question of round 15: when the contest is WON by the victim (0x4E1790, answer 3)
// nothing flushes the men's Stop: 0x4DCC30 returns for a man with bit 0x80 clear and no +0x68
// (@0x4DCC53), and 0x404CC3 / the captor's brawl touch the victim's head only. The Stop stays
// and runs down (0x5D2740 case 0xC), whilst the victim himself is let go.
GOC_TEST(squads_r16_a_won_contest_leaves_the_men_standing_in_their_stop_4E1790_4DCC30) {
    Rig r;
    s16_rig(r, 255, 0, 2);
    if (!r.ow) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.ok);
    if (!r.ok) return;
    World& w = *r.ow;
    EXPECT(s16_to_surround(r));
    int phase = -1;
    for (int t = 0; t < 4000; ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(r.man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        if (o->phase() != 8) { phase = o->phase(); break; }
    }
    EXPECT_EQ(phase, 0);                       // the hold broke
    w.orders().clear(r.man);                   // (phase 0 would grab again: a fresh round of Stops)
    EXPECT(!w.entities().all()[r.vic].arrested);
    int before[2] = {0, 0};
    for (std::size_t k = 0; k < r.men.size(); ++k) {
        const std::size_t m = r.men[k];
        std::uint32_t t1 = 0;
        EXPECT(w.orders().stop12_of(m, before[k], t1));
        EXPECT(w.orders().stop12_crew_of(m));
        EXPECT(!w.entities().all()[m].arrested);
    }
    for (int t = 0; t < 600; ++t) w.debug_run_ticks(1);
    for (std::size_t k = 0; k < r.men.size(); ++k) {
        int c = 0;
        std::uint32_t t1 = 0;
        const bool live = w.orders().stop12_of(r.men[k], c, t1);
        std::printf("  man %zu: Stop count %d -> %d (live %d)\n", k, before[k], c, live ? 1 : 0);
        EXPECT(live);
        EXPECT(c < before[k]);                 // running down, not flushed
        EXPECT(c > 0);
    }
}

// The flavours ride the GOCS v274 tail: a man's pre-contest Stop and a submitted man's hold.
GOC_TEST(squads_r16_the_mens_stop_flavours_survive_a_save) {
    Rig r;
    s16_rig(r, 0, 255, 2);
    if (!r.ow) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.ok);
    if (!r.ok) return;
    World& w = *r.ow;
    EXPECT(s16_to_surround(r));
    EXPECT(w.orders().stop12_crew_of(r.men[0]));
    const std::string tmp = goctest::temp_fixture("goc_squads_r16_crew");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto w2 = s16_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    for (const std::size_t m : r.men) {
        int c = 0, c2 = 0;
        std::uint32_t t1 = 0, t2 = 0;
        EXPECT(w.orders().stop12_of(m, c, t1));
        EXPECT(w2->orders().stop12_of(m, c2, t2));
        EXPECT_EQ(c2, c);
        EXPECT_EQ(t2, t1);
        EXPECT(w2->orders().stop12_crew_of(m));
        EXPECT(!w2->orders().stop12_hold_of(m));
    }
    int c = 0;
    std::uint32_t t1 = 0;
    EXPECT(w2->orders().stop12_of(r.vic, c, t1));
    EXPECT(w2->orders().stop12_crew_of(r.vic));
    EXPECT(!w2->orders().stop12_hold_of(r.vic));
    EXPECT(!w2->entities().all()[r.vic].arrested);
}
