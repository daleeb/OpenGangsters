// Goal 13 through World, with the switch on. Scene1 with the
// real Actions, Cart, hit tables and animation bank. Every fight must end, nobody
// dies of it, and a save mid-fight carries on. The off path is pinned by the rest
// of the suite and by golden.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/combat/bout.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> fight_world(bool on) {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());   // as the pinned pacing soaks
    w.set_close_combat(on);
    w.scheduler().set_speed_level(0);
    return w;
}

auto& mutable_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A hood of `gang`: a class 31, as the capture had, then 29s. Skip the 28 boss.
// A: and skip the gang's command (class 30, the recode's tag-31 boss): 0x5D2740 @0x5D5A18
// leaves every class but 16 in goal 13, phase 7 once his pairing breaks, so the command stays
// until the gang weekly (0x6CFB30 f.300 / f.868) clears his stack; "every fight ends" is
// pinned for the men who pop (w51_458_phase7_no_arm_stays pins the command's stay).
std::size_t find_hood(World& w, int gang, int skip = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29) && skip-- == 0)
            return i;
    }
    return all.size();
}

// Open ground nearest the attacker's own cell, so the fight is in the street.
void stage_adjacent(World& w, std::size_t att, std::size_t tgt) {
    auto& all = mutable_all(w);
    Entity& a = all[att];
    Entity& t = all[tgt];
    const auto* grid = w.grid();
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(a.fine_col + c),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(a.fine_col + c + 1),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                a.fine_col = static_cast<std::uint16_t>(a.fine_col + c);
                a.fine_row = static_cast<std::uint16_t>(a.fine_row + r);
                t.fine_col = static_cast<std::uint16_t>(a.fine_col + 1);
                t.fine_row = a.fine_row;
                a.sub_x = a.sub_y = t.sub_x = t.sub_y = 48;
                return;
            }
        }
}

void issue_assault(World& w, std::size_t att, std::size_t tgt) {
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = w.entities().all()[tgt].id;
    w.orders().set_order(att, o);
}

void one_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

// One of gang 0 is sent to beat one of gang 1, side by side. Placed once the week's lists are
// handed out (0x48FF60 sets every man it picks down on the start of his team), and the target
// alone: before a man with his team the attacker gives up (0x4E02E0).
std::pair<std::size_t, std::size_t> stage_assault(World& w) {
    one_tick(w);
    const std::size_t a = find_hood(w, 0), t = find_hood(w, 1);
    for (const std::size_t i : {a, t}) {
        w.orders().clear(i);
        w.movement().cancel_goto(i);
    }
    mutable_all(w)[t].head_index1 = 0;
    stage_adjacent(w, a, t);
    issue_assault(w, a, t);
    return {a, t};
}

struct Run {
    int start = -1, end = -1;       // ticks the attacker's goal began / left
    int order_done = -1;
    int cues = 0, kicks = 0, coups = 0;
};

Run run_fight(World& w, std::size_t att, std::size_t tgt, int limit) {
    Run r;
    for (int t = 0; t < limit; ++t) {
        one_tick(w);
        // d.6: the bout's event frames are +0xC5 counts (kAnimEvent), one per update
        // the 0x6AC6D0 test passes (0x6F22D0 f.4002-f.4003); the action names the row.
        for (const auto& c : w.orders().take_combat_cues()) {
            if (c.category != goc::core::OrderSystem::CombatSoundCue::kAnimEvent) continue;
            if (c.action == 15 || c.action == 16) ++r.cues;
            if (c.action == 12) ++r.kicks;
            if (c.action == 14) ++r.coups;
        }
        const bool in = w.orders().in_close_combat(att) || w.orders().in_close_combat(tgt);
        if (in && r.start < 0) r.start = t;
        if (!in && r.start >= 0 && r.end < 0) r.end = t;
        const auto* q = w.orders().queue(att);
        const bool order_live = q && q->current() && q->current()->kind == OrderKind::AssaultPerson;
        if (!order_live && r.order_done < 0) r.order_done = t;
        if (r.order_done >= 0 && w.orders().bouts().empty()) break;
    }
    return r;
}

}  // namespace

GOC_TEST(close_combat_assault_runs_to_its_end_through_world) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->close_combat());
    const auto [a, t] = stage_assault(*w);
    const Run r = run_fight(*w, a, t, 6000);
    EXPECT(r.start >= 0);
    EXPECT(r.end >= r.start);
    EXPECT(r.order_done >= 0);
    EXPECT(w->orders().bouts().empty());
    const auto& all = w->entities().all();
    EXPECT(all[a].alive);   // Nobody dies of a beating
    EXPECT(all[t].alive);
    std::printf("  fight: start t%d end t%d order done t%d, strikes %d kicks %d coups %d\n",
                r.start, r.end, r.order_done, r.cues, r.kicks, r.coups);
}

// A spread of match-ups over RNG states: every one ends, nobody dies, the mover
// has them back. The bound is the recode's cap (2048 person updates) in base ticks
// plus the walk in; anything near it would be a hang the cap hid, so the longest is
// printed for the report.
GOC_TEST(close_combat_every_fight_ends) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    int longest = 0, fights = 0;
    std::vector<int> lengths;   // contact to end, base ticks, for the report
    one_tick(*w);   // 0x48FF60: the week's lists set the men down before the first pair is staged
    for (int n = 0; n < 12; ++n) {
        const std::size_t a = find_hood(*w, n % 2 == 0 ? 0 : 1, n / 4);
        const std::size_t t = find_hood(*w, n % 2 == 0 ? 1 : 2, n / 3);
        if (a >= w->entities().all().size() || t >= w->entities().all().size()) continue;
        // 0x5D2740 @0x5D5A18 / 0x6F22D0 case 0xD: a man whose leader is alive keeps goal 13 until the leader's
        // next order copy (B53, b17_a_beaten_crewman_waits_for_his_leader); the men on their own pop.
        mutable_all(*w)[a].head_index1 = 0;
        mutable_all(*w)[t].head_index1 = 0;
        for (const std::size_t i : {a, t}) {
            w->orders().clear(i);
            w->movement().cancel_goto(i);
        }
        stage_adjacent(*w, a, t);
        issue_assault(*w, a, t);
        const Run r = run_fight(*w, a, t, 5000);
        EXPECT(r.order_done >= 0);
        EXPECT(w->orders().bouts().empty());
        EXPECT(w->entities().all()[a].alive && w->entities().all()[t].alive);
        if (r.start >= 0 && r.end > r.start) {
            ++fights;
            lengths.push_back(r.end - r.start);
            if (r.end - r.start > longest) longest = r.end - r.start;
        }
    }
    EXPECT(fights > 0);
    std::printf("  %d fights, longest %d ticks; each:", fights, longest);
    for (int len : lengths) std::printf(" %d", len);
    std::printf("\n");
}

GOC_TEST(close_combat_opponent_dies_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const auto [a, t] = stage_assault(*w);
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    EXPECT(w->orders().in_close_combat(a));
    mutable_all(*w)[t].alive = false;
    for (int i = 0; i < 200 && !w->orders().bouts().empty(); ++i) one_tick(*w);
    EXPECT(!w->orders().in_close_combat(a));
    EXPECT(!w->orders().in_close_combat(t));
    EXPECT(w->entities().all()[a].alive);
}

GOC_TEST(close_combat_fighter_arrested_or_vanished_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int mode = 0; mode < 2; ++mode) {
        auto w = fight_world(true);
        EXPECT(w.has_value());
        if (!w) return;
        const auto [a, t] = stage_assault(*w);
        for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
        EXPECT(w->orders().in_close_combat(a));
        if (mode == 0) mutable_all(*w)[a].arrested = true;
        else mutable_all(*w)[t].custody = true;
        for (int i = 0; i < 200 && !w->orders().bouts().empty(); ++i) one_tick(*w);
        EXPECT(!w->orders().in_close_combat(a));
        EXPECT(!w->orders().in_close_combat(t));
    }
}

// Mid-fight save: the records and the beaten bits come back, and both worlds
// carry on through identical decisions to the same ending.
GOC_TEST(close_combat_survives_a_save_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const auto [a, t] = stage_assault(*w);
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    for (int i = 0; i < 12; ++i) one_tick(*w);
    EXPECT(!w->orders().bouts().empty());
    const auto before = w->orders().bouts();
    const std::string tmp = goctest::temp_fixture("goc_close_combat_midfight");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = fight_world(true);
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& after = w2->orders().bouts();
    EXPECT_EQ(after.size(), before.size());
    for (std::size_t k = 0; k < after.size() && k < before.size(); ++k) {
        EXPECT_EQ(after[k].self, before[k].self);
        EXPECT_EQ(after[k].opp1, before[k].opp1);
        EXPECT_EQ(after[k].phase, before[k].phase);
        EXPECT_EQ(after[k].word, before[k].word);
    }
    const Run r1 = run_fight(*w, a, t, 3000);
    const Run r2 = run_fight(*w2, a, t, 3000);
    EXPECT(w->orders().bouts().empty());
    EXPECT(w2->orders().bouts().empty());
    EXPECT_EQ(r1.order_done, r2.order_done);
    const Entity& x = w->entities().all()[a];
    const Entity& y = w2->entities().all()[a];
    EXPECT_EQ(x.fine_col, y.fine_col);
    EXPECT_EQ(x.fine_row, y.fine_row);
    EXPECT_EQ(x.beaten, y.beaten);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// One save with no fight stays loadable by the v59-shaped default: no records.
GOC_TEST(close_combat_switch_off_makes_no_records) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(false);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    for (int i = 0; i < 800; ++i) {
        one_tick(*w);
        EXPECT(w->orders().bouts().empty());
    }
}

// The cues: one per event frame, and the strike rows do not repeat frame after
// frame while an animation sits clamped on its last frame.
GOC_TEST(close_combat_event_frames_are_one_shots) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const auto [a, t] = stage_assault(*w);
    const Run r = run_fight(*w, a, t, 6000);
    EXPECT(r.start >= 0);
    // A move runs at most once per pick; the cap says what a repeat would look
    // like: hundreds, not a handful.
    EXPECT(r.cues + r.kicks + r.coups < 64);
}

// Staged (World::debug_stage_fight): an opponent who is down at a pick takes the
// kick (move 14, action 12); with a pistol in hand, his stamina at 1 and a landed
// swing, the coup (move 15, action 14). Each plays its one-shot at its event frame
// and nobody dies of either. In play neither pick is reached: the walk the
// knock-down pushes on the attacker ends the pairing first.
GOC_TEST(close_combat_staged_kick_and_coup) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int coup = 0; coup < 2; ++coup) {
        bool seen = false;
        int tries = 0;
        for (; tries < 24 && !seen; ++tries) {
            auto w = fight_world(true);
            EXPECT(w.has_value());
            if (!w) return;
            w->debug_burn_rng(tries * 7);
            one_tick(*w);   // the order system takes its world context at the first tick
            const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
            stage_adjacent(*w, a, t);
            auto& all = mutable_all(*w);
            all[a].skills_aux[1] = 255;   // Fists and Knives: the swing lands
            all[a].skills_aux[4] = 255;
            all[t].stealth = 0;
            if (coup) all[a].weapon = 9;
            w->debug_stage_fight(a, t, 0x8000u | ((coup ? 1u : 15u) << 10));
            // d.6: a held event frame counts once per update (0x6F22D0 f.4002), so a
            // kick / coup is a run of consecutive updates with its event.
            int kicks = 0, coups = 0;
            bool kick_prev = false, coup_prev = false;
            for (int i = 0; i < 600 && !w->orders().bouts().empty(); ++i) {
                one_tick(*w);
                bool kick_now = false, coup_now = false;
                for (const auto& c : w->orders().take_combat_cues()) {
                    if (c.category != goc::core::OrderSystem::CombatSoundCue::kAnimEvent)
                        continue;
                    if (c.action == 12) kick_now = true;
                    if (c.action == 14) coup_now = true;
                }
                if (kick_now && !kick_prev) ++kicks;
                if (coup_now && !coup_prev) ++coups;
                kick_prev = kick_now;
                coup_prev = coup_now;
            }
            EXPECT(w->orders().bouts().empty());
            EXPECT(w->entities().all()[a].alive);
            EXPECT(w->entities().all()[t].alive);
            EXPECT(coups <= 1);   // stamina 1: the coup is the last blow
            seen = coup ? coups == 1 : kicks > 0;
        }
        EXPECT(seen);
        std::printf("  %s seen after %d staged fight(s)\n", coup ? "coup" : "kick", tries);
    }
}
// d.6: 0x6F22D0 f.4002-f.4003 (@0x6F602D-@0x6F604E) counts +0xC5 on every update the
// 0x6AC6D0 test passes - no per-frame dedupe. A fighter held on the kick's event frame (action
// 12, frame 4) for three updates gives three kAnimEvent cues (the recode used to give one).
GOC_TEST(close_combat_w51_460d6_held_event_frame_counts_each_update) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, 0x8000u | (15u << 10));
    one_tick(*w);
    (void)w->orders().take_combat_cues();
    // One goal-13 update at a time (World::debug_fight_update = the record's vt+0x4C), the
    // kick's event frame forced before each: three passes of 0x6AC6D0, three counts.
    int events = 0, ticks = 0;
    for (int i = 0; i < 3; ++i) {
        auto& all = mutable_all(*w);
        all[a].action = 12;
        all[a].frame = 4;
        all[a].anim_set = 0;
        w->debug_fight_update(a);
        ++ticks;
        for (const auto& c : w->orders().take_combat_cues())
            if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimEvent &&
                c.actor_index1 == a + 1 && c.action == 12)
                ++events;
    }
    std::printf("  held kick frame: %d update(s), %d event(s)\n", ticks, events);
    EXPECT_EQ(ticks, 3);
    EXPECT_EQ(events, ticks);
}

// ---- the soak measurement (GOC_SOAK class, -s9) --------------------
namespace {

struct SoakRead {
    int end_week = 0, outcome = 0, best_w5 = -1, best_w10 = -1, best_w14 = -1, pass100 = -1;
    int cap_hits = 0;
    long long cash_w5 = 0, cash_w10 = 0;   // the human's
    int assault_orders = 0, records_made = 0, peak_records = 0, longest_updates = 0;
    int left_fighting = 0, beaten_left = 0;
    int sets[16] = {};   // a hood's fighting set as his record is made (0x5D7110 case 0xD)
};

// An idle Scene1 like the pacing tests (the app's week, retail's scenario byte),
// but with the real tables, so the switch is live. `crew_fights`: the player also
// sends a hood at a rival hood every week.
SoakRead soak_read(bool on, int weeks, bool crew_fights, std::uint32_t seed = 0) {
    SoakRead out;
    auto w = fight_world(on);
    if (!w || !w->grid()) return out;
    wire_app_chargen_table(*w);   // the men the app's gangs hire
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    w->set_opponents_ai(0);
    if (seed != 0) w->debug_burn_rng(static_cast<int>(seed));
    std::vector<std::uint8_t> was_on_assault;
    std::vector<std::uint8_t> had_record;
    was_on_assault.resize(w->entities().all().size());
    had_record.resize(w->entities().all().size());
    while (static_cast<int>(w->week()) < weeks && w->outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w->week();
        if (crew_fights) {
            for (int k = 0; k < 3; ++k) {
                const std::size_t a = find_hood(*w, 0, k + 1), t = find_hood(*w, 1 + (k % 2), k + 1);   // not the boss
                if (a < w->entities().all().size() && t < w->entities().all().size())
                    issue_assault(*w, a, t);
            }
        }
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) {
            w->advance(0.25);
            (void)w->orders().take_combat_cues();
            const auto& all = w->entities().all();
            if (was_on_assault.size() < all.size()) {
                was_on_assault.resize(all.size());
                had_record.resize(all.size());
            }
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (all[i].kind != EntityKind::Person || all[i].gang < 0) continue;
                const auto* q = w->orders().queue(i);
                const bool assault = q && q->current() && q->current()->kind == OrderKind::AssaultPerson;
                if (assault && !was_on_assault[i]) ++out.assault_orders;
                was_on_assault[i] = assault ? 1 : 0;
            }
            std::fill(had_record.begin(), had_record.end(), std::uint8_t{0});
            for (const auto& r : w->orders().bouts()) {
                if (r.age > out.longest_updates) out.longest_updates = r.age;
                if (r.age == 1) {
                    ++out.records_made;
                    const Entity& f = all[r.self];
                    if (f.raw_tag == 28 || f.raw_tag == 29 || f.raw_tag == 31) ++out.sets[f.anim_set & 15];
                }
            }
            if (static_cast<int>(w->orders().bouts().size()) > out.peak_records)
                out.peak_records = static_cast<int>(w->orders().bouts().size());
        }
        if (guard >= 30000) break;
        int best = 0;
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            if (!w->gangs()[g].active || w->gangs()[g].human) continue;
            const int b = w->grid()->claimed_blocks(static_cast<int>(g));
            if (b > best) best = b;
        }
        if (w->week() == 5) out.best_w5 = best;
        if (w->week() == 10) out.best_w10 = best;
        if (w->week() == 14) out.best_w14 = best;
        if (out.pass100 < 0 && best >= 100) out.pass100 = static_cast<int>(w->week());
        if (w->week() == 5) out.cash_w5 = static_cast<long long>(w->gangs()[0].cash);
        if (w->week() == 10) out.cash_w10 = static_cast<long long>(w->gangs()[0].cash);
    }
    out.end_week = static_cast<int>(w->week());
    out.outcome = static_cast<int>(w->outcome());
    for (int i = 0; i < 2000 && !w->orders().bouts().empty(); ++i) w->advance(0.25);
    out.left_fighting = static_cast<int>(w->orders().bouts().size());
    out.cap_hits = out.longest_updates >= 2048 ? 1 : 0;   // No cap; a record this old is a hang
    for (const Entity& e : w->entities().all())
        if (e.beaten != 0) ++out.beaten_left;
    return out;
}

void print_read(const char* name, std::uint32_t seed, const SoakRead& r) {
    std::printf(
        "  %s seed %u: end wk %d outcome %d, best w5 %d w10 %d w14 %d, 100 blocks wk %d; assault "
        "orders %d, records %d, peak %d, longest %d updates, cap hits %d, left fighting %d; human "
        "cash w5 %lld w10 %lld\n",
        name, seed, r.end_week, r.outcome, r.best_w5, r.best_w10, r.best_w14, r.pass100,
        r.assault_orders, r.records_made, r.peak_records, r.longest_updates, r.cap_hits,
        r.left_fighting, r.cash_w5, r.cash_w10);
    std::printf("    hood sets:");
    for (int s = 0; s < 16; ++s)
        if (r.sets[s] != 0) std::printf(" set %d x%d", s, r.sets[s]);
    std::printf("\n");
}

bool soak_on() {
    char buf[8] = {};
    std::size_t n = 0;
#ifdef _MSC_VER
    return getenv_s(&n, buf, sizeof(buf), "GOC_SOAK") == 0 && n != 0;
#else
    (void)buf; (void)n;
    return std::getenv("GOC_SOAK") != nullptr;
#endif
}

}  // namespace

GOC_TEST(close_combat_switch_on_soak_reads) {
    if (!install_present() || !soak_on()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    // Four RNG streams of Scene1, 20 weeks, close combat on. "idle": nobody plays,
    // as in retail's idle capture, where the AI ran no fight in 15 weeks. "crew": a
    // scripted player also sends three hoods at rival hoods every week, so each
    // stream holds real fights. GOC_CC_SEEDS=1 adds the idle streams with it off, for
    // the before/after table
    char more[4] = {};
    std::size_t more_n = 0;
    (void)getenv_s(&more_n, more, sizeof(more), "GOC_CC_SEEDS");
    int fights = 0;
    for (std::uint32_t seed : {0u, 11u, 22u, 33u}) {
        if (more_n != 0) print_read("off ", seed, soak_read(false, 20, false, seed));
        const SoakRead idle = soak_read(true, 20, false, seed);
        print_read("idle", seed, idle);
        const SoakRead crew = soak_read(true, 20, true, seed);
        print_read("crew", seed, crew);
        // Every fight ended by itself: nobody left in a goal, and no record lived to
        // 2048 updates (retail has no cap; a record that old is a hang).
        EXPECT_EQ(idle.left_fighting, 0);
        EXPECT_EQ(idle.cap_hits, 0);
        EXPECT_EQ(crew.left_fighting, 0);
        EXPECT_EQ(crew.cap_hits, 0);
        fights += crew.records_made;
    }
    EXPECT(fights > 0);
}

// ---- review of the S9 / S10 code ----------------------------
namespace {

int px_x(const Entity& e) { return 96 * static_cast<int>(e.fine_col) + e.sub_x; }
int px_y(const Entity& e) { return 96 * static_cast<int>(e.fine_row) + e.sub_y; }

}  // namespace

// Phase 7's approach is 0x4089C2 / 0x403B98 on the heading 0x4056BE gives: 4 px an
// update along it. A pair a cell apart with a 2 px cross offset closes at that
// pace; the man does not jump.
GOC_TEST(close_combat_approach_never_jumps) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    mutable_all(*w)[t].sub_y = 50;
    // Re-pin (carry r4, d.4): the Assault's walk now ends inside 48 px (0x5DF4C0's pop on
    // 0x6F97A0, chase_target's assault_px), so a pair a cell apart is walked into 48 px by the
    // pursuit before any bout, and the approach has little left. The pair is staged in one cell,
    // 42 px apart: in range at once, and phase 7's 4 px approach closes it to its 10 px reach.
    mutable_all(*w)[t].fine_col = mutable_all(*w)[a].fine_col;
    mutable_all(*w)[a].sub_x = 20;
    mutable_all(*w)[t].sub_x = 62;
    // Re-stage (teamsched round 9, the merge-111 red): the first tick's
    // opening commit (0x6D4690 -> 0x48FF60 -> 0x4C8BB0 / 0x495C00, @0x6D4F97) now seats t on his
    // head's +0x114 and hands him its record at once (no muster holds them to the crew's
    // assembly). 0x4E02E0 (bout_side_matches, 0x4D6060) then counts his head's group
    // against the lone attacker, who is outnumbered and ends the order before any contact. The
    // staging frees t of his record and his head (+0xBC), as the pair stood before the commit.
    w->orders().clear(t);
    mutable_all(*w)[t].head_index1 = 0;
    issue_assault(*w, a, t);
    int worst = 0, moved = 0;
    for (int i = 0; i < 600; ++i) {
        const bool had_a = w->orders().in_close_combat(a), had_t = w->orders().in_close_combat(t);
        const Entity ea = w->entities().all()[a], et = w->entities().all()[t];
        one_tick(*w);
        (void)w->orders().take_combat_cues();
        const Entity& na = w->entities().all()[a];
        const Entity& nt = w->entities().all()[t];
        if (had_a && w->orders().in_close_combat(a)) {
            const int d = std::max(std::abs(px_x(na) - px_x(ea)), std::abs(px_y(na) - px_y(ea)));
            worst = std::max(worst, d);
            moved += d;
        }
        if (had_t && w->orders().in_close_combat(t)) {
            const int d = std::max(std::abs(px_x(nt) - px_x(et)), std::abs(px_y(nt) - px_y(et)));
            worst = std::max(worst, d);
            moved += d;
        }
        if (i > 20 && w->orders().bouts().empty()) break;
    }
    std::printf("  largest move in one tick of the fight: %d px (moved %d px in all)\n", worst, moved);
    EXPECT(moved > 0);
    EXPECT(worst <= 4);
}

// A fight beside a wall: the approach, the picker's 5 px step and the sidestep walk
// do not carry a man off the street into a cell nobody can walk.
GOC_TEST(close_combat_by_a_wall_stays_on_the_street) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int stranded = 0, fights = 0;
    for (int seed = 0; seed < 16; ++seed) {
        auto w = fight_world(true);
        EXPECT(w.has_value());
        if (!w) return;
        if (seed != 0) w->debug_burn_rng(seed * 7);
        one_tick(*w);
        const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
        auto& all = mutable_all(*w);
        // A street cell whose east neighbour cannot be walked, nearest the attacker.
        bool placed = false;
        for (int r = 0; r < 120 && !placed; ++r)
            for (int c = 0; c < 120 && !placed; ++c) {
                const int cc = all[a].fine_col + c, rr = all[a].fine_row + r;
                if (!w->movement().walkable(cc, rr) || w->movement().walkable(cc + 1, rr)) continue;
                all[a].fine_col = all[t].fine_col = static_cast<std::uint16_t>(cc);
                all[a].fine_row = all[t].fine_row = static_cast<std::uint16_t>(rr);
                all[a].sub_x = 60;
                all[t].sub_x = 90;
                all[a].sub_y = all[t].sub_y = 48;
                placed = true;
            }
        EXPECT(placed);
        if (!placed) return;
        w->orders().clear(t);   // the opening commit's record and head (0x48FF60), as above
        all[t].head_index1 = 0;
        issue_assault(*w, a, t);
        const Run r = run_fight(*w, a, t, 5000);
        if (r.start >= 0) ++fights;
        for (const std::size_t i : {a, t}) {
            const Entity& e = w->entities().all()[i];
            if (!w->movement().walkable(e.fine_col, e.fine_row)) ++stranded;
        }
    }
    std::printf("  %d fights by a wall, %d men left on a cell nobody can walk\n", fights, stranded);
    EXPECT(fights > 0);
    EXPECT_EQ(stranded, 0);
}

// The fighters are pinned the moment a save mid-fight is loaded, not one update
// later; and a save whose fight records are out of order or name a man twice is
// refused (bout_of searches them sorted by owner).
GOC_TEST(close_combat_load_pins_and_checks_the_records) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = stage_assault(*w).first;
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    for (int i = 0; i < 12; ++i) one_tick(*w);
    const auto recs = w->orders().bouts();
    EXPECT_EQ(recs.size(), static_cast<std::size_t>(2));
    if (recs.size() != 2) return;
    const std::string tmp = goctest::temp_fixture("goc_close_combat_pins");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = fight_world(true);
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        for (const auto& r : w2->orders().bouts()) EXPECT(w2->movement().pinned(r.self));
    }
    // The two 26-byte records, found by their owner / opponent words.
    std::vector<std::uint8_t> img;
    {
        std::ifstream f(tmp, std::ios::binary);
        img.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    const auto le32 = [](std::uint32_t v) {
        return std::vector<std::uint8_t>{static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8),
                                         static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 24)};
    };
    std::vector<std::uint8_t> key = le32(recs[0].self);
    for (const std::uint8_t b : le32(recs[0].opp1)) key.push_back(b);
    std::vector<std::uint8_t> key2 = le32(recs[1].self);
    for (const std::uint8_t b : le32(recs[1].opp1)) key2.push_back(b);
    std::size_t at = img.size();
    for (std::size_t i = 12; i + 52 <= img.size(); ++i)
        if (std::equal(key.begin(), key.end(), img.begin() + static_cast<std::ptrdiff_t>(i)) &&
            std::equal(key2.begin(), key2.end(), img.begin() + static_cast<std::ptrdiff_t>(i + 26)))
            at = i;
    EXPECT(at < img.size());
    if (at >= img.size()) return;
    const auto stamp_and_load = [&](const std::vector<std::uint8_t>& bytes) {
        std::vector<std::uint8_t> out = bytes;
        std::uint32_t h = 2166136261u;   // FNV-1a-32 over the body, at bytes 8..11
        for (std::size_t i = 12; i < out.size(); ++i) { h ^= out[i]; h *= 16777619u; }
        for (int k = 0; k < 4; ++k) out[8 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(h >> (8 * k));
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        }
        auto w3 = fight_world(true);
        return w3 && goc::core::load_world_state(*w3, "Scene1", tmp);
    };
    EXPECT(stamp_and_load(img));   // the stamp is right: the untouched image loads
    std::vector<std::uint8_t> swapped = img;
    std::swap_ranges(swapped.begin() + static_cast<std::ptrdiff_t>(at),
                     swapped.begin() + static_cast<std::ptrdiff_t>(at + 26),
                     swapped.begin() + static_cast<std::ptrdiff_t>(at + 26));
    EXPECT(!stamp_and_load(swapped));
    std::vector<std::uint8_t> twice = img;
    std::copy(twice.begin() + static_cast<std::ptrdiff_t>(at), twice.begin() + static_cast<std::ptrdiff_t>(at + 26),
              twice.begin() + static_cast<std::ptrdiff_t>(at + 26));
    EXPECT(!stamp_and_load(twice));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The beaten man's Stop (0x5DE580): frames + 32 + rng & 0x1F on his knees, frames +
// 64 + rng & 0x3F down. The record keeps it in a byte; the longest the stock bank
// can ask for, by set.
GOC_TEST(close_combat_recover_wait_fits_its_byte) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = assets();
    EXPECT(a.actions.has_value());
    if (!a.actions) return;
    goc::core::BoutTables bt;
    bt.actions = &*a.actions;
    bt.shapes = &a.anim_shapes;
    int longest = 0, longest_set = -1, longest_action = 0;
    for (int set = 0; set < 16; ++set)
        for (const int action : {20, 19}) {
            const int row = a.actions->anim_for(set, action);
            for (int facing = 0; facing < 8; ++facing) {
                const int wait = goc::core::bout_anim_frames(bt, row, facing) + (action == 20 ? 32 + 31 : 64 + 63);
                if (wait > longest) { longest = wait; longest_set = set; longest_action = action; }
            }
        }
    std::printf("  longest Stop the stock bank asks for: %d updates (set %d, action %d)\n", longest,
                longest_set, longest_action);
    EXPECT(longest <= 255);
}

// ---- the weekly reset ends a fight ----------------
namespace {

// A tag-29 member on his gang's payroll: the people the weekly reset sends home.
std::size_t find_paid_hood(World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            e.raw_tag == 29 && e.wage > 0 && !e.arrested && !e.aboard)
            return i;
    }
    return all.size();
}

}  // namespace

// Goal 13 sits on the person's order (vt+0xB0 0x5DE500 reads the top goal of the
// order's stack, order +0x54), and the weekly person reset 0x460300 deletes that
// order (@0x46038E) before it sets him in his gang's HQ: the
// fight ends with it. Before, the record outlived the reset: two rival hoods sent
// home to HQs 40 rows apart kept walking at each other in phase 7 until the
// recode's update cap (crew seed 22 of the soak, 2,044 updates).
GOC_TEST(s20_weekly_reset_ends_a_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(2400);
    one_tick(*w);
    const std::size_t a = find_paid_hood(*w, 0), t = find_paid_hood(*w, 1);
    EXPECT(a < w->entities().all().size());
    EXPECT(t < w->entities().all().size());
    if (a >= w->entities().all().size() || t >= w->entities().all().size()) return;
    // Up to the last tick of week 0, then the pair in contact.
    std::uint64_t step = 0;
    for (int guard = 0; guard < 100000 && w->week() == 0; ++guard) {
        const std::uint64_t before = w->week_progress_ticks();
        if (step != 0 && before + 2 * step >= w->ticks_per_week()) break;
        one_tick(*w);
        if (w->week() == 0) step = std::max<std::uint64_t>(step, w->week_progress_ticks() - before);
    }
    EXPECT_EQ(static_cast<int>(w->week()), 0);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    EXPECT(w->orders().in_close_combat(a));
    EXPECT(w->orders().in_close_combat(t));
    for (int guard = 0; guard < 200 && w->week() == 0; ++guard) one_tick(*w);
    EXPECT_EQ(static_cast<int>(w->week()), 1);
    const auto& all = w->entities().all();
    const auto& g0 = w->gangs()[0];
    const auto& g1 = w->gangs()[1];
    std::printf("  after the reset: a in goal 13 %d at (%d,%d) [HQ (%d,%d)], t in goal 13 %d at "
                "(%d,%d) [HQ (%d,%d)], records %zu\n",
                w->orders().in_close_combat(a) ? 1 : 0, all[a].fine_col, all[a].fine_row,
                g0.hq_col, g0.hq_row, w->orders().in_close_combat(t) ? 1 : 0, all[t].fine_col,
                all[t].fine_row, g1.hq_col, g1.hq_row, w->orders().bouts().size());
    EXPECT(!w->orders().in_close_combat(a));
    EXPECT(!w->orders().in_close_combat(t));
    EXPECT(std::none_of(w->orders().bouts().begin(), w->orders().bouts().end(),
                        [&](const goc::core::BoutRecord& r) { return r.self == a; }));
    EXPECT(std::none_of(w->orders().bouts().begin(), w->orders().bouts().end(),
                        [&](const goc::core::BoutRecord& r) { return r.self == t; }));
    // He stands at home: 0x460300 (action 2, its row, frame 0).
    EXPECT_EQ(static_cast<int>(all[a].fine_col), g0.hq_col);
    EXPECT_EQ(static_cast<int>(all[a].fine_row), g0.hq_row);
    EXPECT_EQ(static_cast<int>(all[a].action), 2);
}

// (round 11): 0x466240 pushes Stop(0, 1, *a2) (goal 12,
// count 1, +12 the opponent) UNDER the sidestep walk it pushes (0x405461). When the walk is over
// the Stop is his top goal: not goal 13 for its two updates (0x5D2740 case 0xC: at frame 0 face
// the opponent and draw; then count <= 0 pops it with vt+0x80), and goal 13 is on top again.
GOC_TEST(fightgroup_goal12_bout_sidestep_stop_faces_the_opponent_466240) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    int pushed = 0, popped = 0, loops = 0, faced = 0, bad = 0, in13_during = 0, rounds = 0;
    int req = 0, walks = 0, since = 0;
    std::vector<char> live(w->entities().all().size(), 0);
    // The fight is staged again every 120 ticks: the attacker at the end of a missed swing that asked
    // for the sidestep (0x466240), a standing opponent in contact.
    for (int i = 0; i < 20000 && (pushed < 8 || popped < 8); ++i) {
        if (w->orders().bouts().empty() || ++since > 120) {
            since = 0;
            for (auto& m : live) m = 0;
            stage_adjacent(*w, a, t);
            w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
            ++rounds;
        }
        std::vector<Entity> before;
        std::vector<int> count0;   // his Stop's count before the tick
        for (const std::size_t m : {a, t}) {
            before.push_back(w->entities().all()[m]);
            count0.push_back(-1000);
            for (const auto& x : w->orders().bouts())
                if (x.self == m && x.stop12) count0.back() = x.stop12_count;
        }
        one_tick(*w);
        (void)w->orders().take_combat_cues();
        int k = 0;
        for (const std::size_t m : {a, t}) {
            const int c0 = count0[static_cast<std::size_t>(k)];
            const Entity& b = before[static_cast<std::size_t>(k++)];
            const goc::core::BoutRecord* r = nullptr;
            for (const auto& x : w->orders().bouts())
                if (x.self == m) r = &x;
            if (r && (r->word & goc::core::bout_word::kSidestep) != 0) ++req;
            if (r && (r->step_x != 0 || r->step_y != 0)) ++walks;
            if (r && r->stop12) {
                if (!live[m]) { live[m] = 1; ++pushed; }
                if (w->orders().in_close_combat(m)) ++in13_during;
                if (r->stop12_target1 == 0 || r->stop12_target1 - 1 == m) ++bad;
                // The loop ran this update (the count stepped to <= 0): the loop start faced
                // the opponent when the frame was 0.
                if (r->stop12_count <= 0 && r->stop12_count < c0 && b.frame == 0 && r->step_x == 0 &&
                    r->step_y == 0) {
                    ++loops;
                    // Where the opponent stood at that moment: the one with the higher index moves later.
                    const std::size_t oi = r->stop12_target1 - 1;
                    const Entity& o = oi > m && (oi == a || oi == t) ? before[oi == a ? 0 : 1]
                                                                     : w->entities().all()[oi];
                    const Entity& n = w->entities().all()[m];
                    const int dx = (static_cast<int>(o.fine_col) - b.fine_col) * 96 + o.sub_x - b.sub_x;
                    const int dy = (static_cast<int>(o.fine_row) - b.fine_row) * 96 + o.sub_y - b.sub_y;
                    std::uint8_t fc = b.facing, flip = 0;
                    goc::core::MovementSystem::face_toward(dx, dy, w->movement().row_facings(b), fc, flip);
                    if (n.facing == fc) ++faced;
                    if (n.action != 2 && n.action != 4 && n.action != 5) ++bad;
                }
            } else if (live[m]) {
                live[m] = 0;
                ++popped;
            }
        }
    }
    std::printf("  sidestep Stops over %d staged fights: pushed %d, popped %d, loop starts %d faced %d, "
                "bad %d, in 13 during %d, sidestep requests %d, walk updates %d\n", rounds, pushed, popped, loops, faced, bad, in13_during, req, walks);
    EXPECT(pushed > 0);
    EXPECT(popped > 0);
    EXPECT_EQ(faced, loops);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(in13_during, 0);
}

// B (carry r13): the walk goal 0x466240 pushes stays on his stack after it lands on its target:
// 0x5D2740 case 2 pops it (`0x408896` false) on his NEXT update and runs vt+0x80, so a landed
// walk is a record with walk_live and no px left, he is not in goal 13 meanwhile, and one update later
// the flag is gone. (The old counter model ended the walk in the update that landed.)
GOC_TEST(carry13_bout_walk_lands_then_pops_on_the_next_update_5d2740_case2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    int landed = 0, popped = 0, bad = 0, since = 0;
    std::vector<char> was(w->entities().all().size(), 0);
    for (int i = 0; i < 20000 && landed < 6; ++i) {
        if (w->orders().bouts().empty() || ++since > 120) {
            since = 0;
            for (auto& m : was) m = 0;
            stage_adjacent(*w, a, t);
            w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
        }
        one_tick(*w);
        (void)w->orders().take_combat_cues();
        for (const std::size_t m : {a, t}) {
            const goc::core::BoutRecord* r = nullptr;
            for (const auto& x : w->orders().bouts())
                if (x.self == m) r = &x;
            const bool now = r && r->walk_live && r->step_x == 0 && r->step_y == 0;
            if (now) {
                if (!was[m]) ++landed;
                if (w->orders().in_close_combat(m)) ++bad;
            } else if (was[m]) {
                ++popped;
                if (r && r->walk_live) ++bad;
            }
            was[m] = now ? 1 : 0;
        }
    }
    std::printf("  landed walks %d, popped next update %d, bad %d\n", landed, popped, bad);
    EXPECT(landed > 0);
    EXPECT(popped > 0);
    EXPECT_EQ(bad, 0);
}

// B (carry r14): 0x466240 arm 2 (the downed opponent) pushes TWO router walks around goal 13
// (0x4030D5 pops the 13, 0x407068(A -> B) then the 13 back, 0x407068(B -> A) on top): the walk out is
// 0x564060 / 0x565120's L (the smaller axis first, ties run y first), the walk back sits under the 13
// and runs when it pops (kBoutWalkBack, no goal 13).
GOC_TEST(carry14_downed_arm_pushes_the_l_walk_out_and_the_walk_back_466240_arm2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    const auto rec = [&](std::size_t m) -> const goc::core::BoutRecord* {
        for (const auto& x : w->orders().bouts())
            if (x.self == m) return &x;
        return nullptr;
    };
    const goc::core::Entity& ea = w->entities().all()[a];
    const int sx = 96 * ea.fine_col + ea.sub_x, sy = 96 * ea.fine_row + ea.sub_y;
    // The opponent's word: outcome 2, facing 6 (+x +y): A = start + (19, 19).
    const std::uint32_t ow = goc::core::bout_word::with_outcome(
        (goc::core::bout_word::kStaminaMask & ~0xF8u) | (6u << 3), 2);
    EXPECT(w->debug_fight_sidestep(a, ow));
    const goc::core::BoutRecord* r = rec(a);
    EXPECT(r != nullptr);
    if (!r) return;
    EXPECT(r->walk_live);
    // The L: one axis per goal, y first on the tie (0x565120), the second leg in `legs`.
    EXPECT((r->step_x == 0) != (r->step_y == 0));
    EXPECT_EQ(static_cast<int>(r->legs.size()), 1);
    EXPECT_EQ(static_cast<int>(r->back.size()), 2);
    EXPECT(!w->orders().in_close_combat(a));
    if (r->legs.size() == 1) {
        EXPECT_EQ(r->legs[0].x, sx + 19);
        EXPECT_EQ(r->legs[0].y, sy + 19);
    }
    if (r->back.size() == 2) {
        EXPECT_EQ(r->back[1].x, sx);
        EXPECT_EQ(r->back[1].y, sy);
    }
    // The pop with the walk back under it: the record stays as a walk with no goal 13.
    w->debug_fight_pop(a);
    r = rec(a);
    EXPECT(r != nullptr);
    if (!r) return;
    EXPECT(r->phase == 10);
    EXPECT(r->walk_live);
    EXPECT(r->back.empty());
    EXPECT(!w->orders().in_close_combat(a));
    // It walks back to B and is gone.
    for (int i = 0; i < 400 && rec(a); ++i) one_tick(*w);
    EXPECT(rec(a) == nullptr);
    const goc::core::Entity& eb = w->entities().all()[a];
    EXPECT_EQ(96 * eb.fine_col + eb.sub_x, sx);
    EXPECT_EQ(96 * eb.fine_row + eb.sub_y, sy);
}

namespace {
// The arm-2 setup of carry14 on a staged pair; returns the sidestepper's start (world px).
struct Arm2 {
    std::size_t a = 0, t = 0;
    int sx = 0, sy = 0;
};
const goc::core::BoutRecord* arm2_rec(World& w, std::size_t m) {
    for (const auto& x : w.orders().bouts())
        if (x.self == m) return &x;
    return nullptr;
}
}  // namespace

// B (carry r15): 0x5D6B70 case 19 pops the walk goals above his 13 and the 13 itself and
// nothing under it. The walk back 0x466240 arm 2 pushed under the 13 stays on the stack, under the Stop the
// beaten reaction (vt+0xB8, 0x5DE580) pushes, and runs when the Stop ends (0x5E0670's vt+0x80).
GOC_TEST(carry15_notify19_leaves_the_walk_back_under_the_beaten_stop_5d6b70_case19) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    const goc::core::Entity& ea = w->entities().all()[a];
    const int sx = 96 * ea.fine_col + ea.sub_x, sy = 96 * ea.fine_row + ea.sub_y;
    const std::uint32_t ow = goc::core::bout_word::with_outcome(
        (goc::core::bout_word::kStaminaMask & ~0xF8u) | (6u << 3), 2);
    EXPECT(w->debug_fight_sidestep(a, ow));
    const goc::core::BoutRecord* r = arm2_rec(*w, a);
    EXPECT(r != nullptr);
    if (!r) return;
    EXPECT_EQ(static_cast<int>(r->back.size()), 2);
    // His own outcome: down (bits 14-15 = 2), so the reaction is 0x5DE580's down arm and pushes a Stop.
    const_cast<goc::core::BoutRecord*>(r)->word = goc::core::bout_word::with_outcome(r->word, 2);
    w->debug_fight_notify19(a);
    r = arm2_rec(*w, a);
    EXPECT(r != nullptr);
    if (!r) return;
    EXPECT(r->phase == 9);                   // the beaten Stop is the top goal (no 13, no walk on top)
    EXPECT(!r->walk_live);
    EXPECT_EQ(static_cast<int>(r->back.size()), 2);   // the walk back is still under it
    EXPECT(r->stop_count > 0);
    // The Stop ends; the walk back is exposed (phase 10), runs, and the loser is where he stood.
    bool saw_walk = false;
    for (int i = 0; i < 1500 && arm2_rec(*w, a); ++i) {
        one_tick(*w);
        const goc::core::BoutRecord* q = arm2_rec(*w, a);
        if (q && q->phase == 10 && q->walk_live) saw_walk = true;
    }
    EXPECT(saw_walk);
    EXPECT(arm2_rec(*w, a) == nullptr);
    const goc::core::Entity& eb = w->entities().all()[a];
    EXPECT_EQ(96 * eb.fine_col + eb.sub_x, sx);
    EXPECT_EQ(96 * eb.fine_row + eb.sub_y, sy);
}

// Carry r15: a man whose only goal is the walk back (no 13 under it) loses every goal at notify 19 and
// takes no reaction (0x5D6B70 pop everything; the 13 branch never runs).
GOC_TEST(carry15_notify19_on_a_walk_back_only_man_pops_everything_5d6b70_case19) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    const std::uint32_t ow = goc::core::bout_word::with_outcome(
        (goc::core::bout_word::kStaminaMask & ~0xF8u) | (6u << 3), 2);
    EXPECT(w->debug_fight_sidestep(a, ow));
    w->debug_fight_pop(a);   // the 13 pops: the walk back is the top goal (phase 10)
    const goc::core::BoutRecord* r = arm2_rec(*w, a);
    EXPECT(r != nullptr && r->phase == 10);
    w->debug_fight_notify19(a);
    EXPECT(arm2_rec(*w, a) == nullptr);
    EXPECT_EQ(static_cast<int>(w->entities().all()[a].beaten), 0);
}

// B (carry r15): 0x5D2740 case 2, the other-cell arm: entering a boulevard / median
// street cell (shape 54 / 37 / 38) sets the walk goal's speed byte to Run (+16 = 1, +0x64 bit 1) and runs
// vt+0x80, so the row is the run row (action 1); the next other street shape puts it back to Walk.
GOC_TEST(carry15_walk_into_a_boulevard_cell_runs_5d2740_l766_l822) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    const auto* grid = w->grid();
    const auto fast = [](const goc::core::Cell* c) {
        return c && c->type == 0 && (c->shape == 54 || c->shape == 37 || c->shape == 38);
    };
    int wc = -1, wr = -1;
    for (int r = 0; r < static_cast<int>(grid->fine_height()) && wc < 0; ++r)
        for (int c = 1; c < static_cast<int>(grid->fine_width()); ++c) {
            const auto* cc = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            const auto* cw = grid->at(static_cast<std::uint32_t>(c - 1), static_cast<std::uint32_t>(r));
            if (fast(cc) && cw && cw->type == 0 && !fast(cw)) {
                wc = c - 1;
                wr = r;
                break;
            }
        }
    EXPECT(wc >= 0);
    if (wc < 0) return;
    {
        auto& all = mutable_all(*w);
        for (const std::size_t m : {a, t}) {
            all[m].fine_col = static_cast<std::uint16_t>(wc);
            all[m].fine_row = static_cast<std::uint16_t>(wr);
            all[m].sub_x = 88;
            all[m].sub_y = 48;
        }
    }
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    // Facing 5 of the downed opponent: A = B + (27, 0): east, into the next cell.
    const std::uint32_t ow = goc::core::bout_word::with_outcome(
        (goc::core::bout_word::kStaminaMask & ~0xF8u) | (5u << 3), 2);
    EXPECT(w->debug_fight_sidestep(a, ow));
    bool ran = false;
    for (int i = 0; i < 60 && arm2_rec(*w, a) && arm2_rec(*w, a)->walk_live; ++i) {
        one_tick(*w);
        const goc::core::BoutRecord* q = arm2_rec(*w, a);
        const goc::core::Entity& e = w->entities().all()[a];
        if (q && q->walk_live && e.fine_col == wc + 1 && q->goal_run && e.action == 1) ran = true;
    }
    EXPECT(ran);
}

namespace {
// A fixed door scan for the 0x564060 building-arm pin: every building cell opens onto `door`.
struct FixedDoor final : goc::core::MovementSystem::RouteArms {
    int dc = 0, dr = 0, dsx = 48, dsy = 48;
    mutable int scans = 0;
    bool door_exit(int, int, goc::core::IRng&, int& oc, int& orow, int& osx, int& osy) const override {
        ++scans;
        oc = dc;
        orow = dr;
        osx = dsx;
        osy = dsy;
        return true;
    }
    void resolve_master(int&, int&) const override {}
};
}  // namespace

// Carry r15: 0x564060 with the start inside a building (0x4080C6 = 0x6064C0, GetType 1..11): the
// start copy is the door scan's point, so the goals are the leg start -> door (flag 1, L124), then the route
// door -> dest. With no arms the same pair is the street router alone (no leg from the building cell).
GOC_TEST(carry15_route_goals_start_in_a_building_walks_to_the_door_first_564060) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    int bc = -1, br = -1, sc = -1, sr = -1;
    const auto street = [&](int c, int r) {
        const auto* x = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return x && x->type == 0;
    };
    for (int r = 1; r + 6 < static_cast<int>(grid->fine_height()) && bc < 0; ++r)
        for (int c = 1; c + 6 < static_cast<int>(grid->fine_width()); ++c) {
            const auto* x = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (x && x->type >= 1 && x->type <= 11 && street(c + 1, r) && street(c + 4, r) &&
                street(c + 3, r) && street(c + 2, r)) {
                bc = c;
                br = r;
                sc = c + 4;
                sr = r;
                break;
            }
        }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    FixedDoor arms;
    arms.dc = bc + 1;
    arms.dr = br;
    goc::core::DefaultRng rng(7);
    std::vector<goc::core::MovementSystem::WorldGoal> g;
    EXPECT(w->movement().route_goals(0, bc, br, 48, 48, sc, sr, 48, 48, 0, g, &arms, &rng));
    EXPECT_EQ(arms.scans, 1);   // only the start is a building
    EXPECT(!g.empty());
    if (g.empty()) return;
    EXPECT(g.front().flag);     // the connector leg start -> start copy is pushed with flag 1
    // The last goal is the dest's own point.
    EXPECT_EQ(g.back().x, sc * 96 + 48);
    EXPECT_EQ(g.back().y, sr * 96 + 48);
    // The first goal lies on the way from the building cell's centre to the door point (next cell east).
    EXPECT(g.front().x >= bc * 96 + 48 && g.front().x <= (bc + 1) * 96 + 48);
    // 0x565E40 L44: the post man's prefix starts in the same building.
    std::vector<goc::core::MovementSystem::LaneGoal> lane;
    const auto last = g.back();
    EXPECT(w->movement().lane_far(0, bc, br, 48, 48, {last}, rng, lane, &arms));
    EXPECT_EQ(arms.scans, 2);
    EXPECT(!lane.empty());
}

namespace {
// Carry r16: Scene1 with the retail mover on (the 0x5DC8C0 scan reads its claim counters), as gaptraffic's pins.
struct Carry16RetailMover {
    bool was = goc::core::TrafficSystem::retail_mover_default();
    Carry16RetailMover() { goc::core::TrafficSystem::retail_mover_default() = true; }
    ~Carry16RetailMover() { goc::core::TrafficSystem::retail_mover_default() = was; }
    Carry16RetailMover(const Carry16RetailMover&) = delete;
    Carry16RetailMover& operator=(const Carry16RetailMover&) = delete;
};

// A staged kerb walk: the downed arm's walk out east (facing 5 of the downed opponent: A = B + (27, 0)) from a
// lane cell of shape 0 / 8 (0x5D2740: the goal heading east scans east), a vehicle claim on his own cell.
struct Carry16Kerb {
    std::size_t a = 0, t = 0;
    int wc = -1, wr = -1;
};
bool carry16_stage_kerb(World& w, Carry16Kerb& k) {
    one_tick(w);
    k.a = find_hood(w, 0);
    k.t = find_hood(w, 1);
    stage_adjacent(w, k.a, k.t);
    const auto* grid = w.grid();
    for (int r = 2; r < static_cast<int>(grid->fine_height()) - 2 && k.wc < 0; ++r)
        for (int c = 2; c < static_cast<int>(grid->fine_width()) - 2; ++c) {
            const auto* cc = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (cc && cc->type == 0 && (cc->shape == 0 || cc->shape == 8)) {
                k.wc = c;
                k.wr = r;
                break;
            }
        }
    if (k.wc < 0) return false;
    auto& all = mutable_all(w);
    for (const std::size_t m : {k.a, k.t}) {
        all[m].fine_col = static_cast<std::uint16_t>(k.wc);
        all[m].fine_row = static_cast<std::uint16_t>(k.wr);
        all[m].sub_x = 40;
        all[m].sub_y = 20;
    }
    w.debug_stage_fight(k.a, k.t, goc::core::bout_word::kStaminaMask | 0x80000000u);
    const std::uint32_t ow = goc::core::bout_word::with_outcome(
        (goc::core::bout_word::kStaminaMask & ~0xF8u) | (5u << 3), 2);
    return w.debug_fight_sidestep(k.a, ow);
}
}  // namespace

// Carry r16 (0x5D2740 LABEL_121): a step across a 48 px quadrant line on a lane cell whose scan 0x405083 =
// 0x5DC8C0 finds a vehicle claim parks him: Stop(0, 16) pushed over the walk (the record's park + stop_over, count 16),
// +0x64 bit 0 (Entity::walk_bits), vt+0x80 (action 2), no step and no frame advance this update. The Stop runs down on
// the person updates; its end 0x5E0670 pops it and the walk goes on (the bit is cleared by the next committed step, L827).
GOC_TEST(carry16_kerb_park_stops_the_bout_walk_over_a_claimed_lane_5d2740_label121) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Carry16RetailMover on;
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    EXPECT(ts.retail_mover());
    if (!ts.retail_mover()) return;
    Carry16Kerb k;
    if (!carry16_stage_kerb(*w, k)) { std::printf("  (skipped: no lane cell / no sidestep)\n"); return; }
    const goc::core::BoutRecord* r0 = arm2_rec(*w, k.a);
    EXPECT(r0 != nullptr && r0->walk_live);
    if (!r0) return;
    auto& cw = ts.retail_mover_world_mutable()->claims_mutable();
    const std::size_t fw = w->grid()->fine_width();
    std::fill(cw.begin(), cw.end(), 0u);
    cw[static_cast<std::size_t>(k.wr) * fw + static_cast<std::size_t>(k.wc)] = 0xFF00u;   // an east scan, sy <= 47
    int px0 = -1;
    bool parked = false;
    for (int i = 0; i < 40 && !parked; ++i) {
        one_tick(*w);
        const goc::core::BoutRecord* q = arm2_rec(*w, k.a);
        if (q && q->park) parked = true;
    }
    EXPECT(parked);
    if (!parked) return;
    const goc::core::BoutRecord* q = arm2_rec(*w, k.a);
    const goc::core::Entity& e = w->entities().all()[k.a];
    EXPECT(q->stop_over && q->walk_live);
    EXPECT(q->stop_count > 0 && q->stop_count <= 16);
    EXPECT((e.walk_bits & goc::core::Entity::kWalkKerb) != 0);
    EXPECT_EQ(static_cast<int>(e.action), 2);
    EXPECT(e.sub_x <= 47);   // he did not cross the line
    px0 = e.sub_x;
    {
        // GOCS v290: the park Stop and the person's kerb bit round-trip.
        const std::string tmp = goctest::temp_fixture("goc_carry16_park");
        EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
        auto w2 = fight_world(true);
        EXPECT(w2.has_value());
        if (w2) {
            EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
            const goc::core::BoutRecord* q2 = arm2_rec(*w2, k.a);
            EXPECT(q2 != nullptr);
            if (q2) {
                EXPECT(q2->park && q2->stop_over && q2->walk_live);
                EXPECT_EQ(static_cast<int>(q2->stop_count), static_cast<int>(arm2_rec(*w, k.a)->stop_count));
            }
            EXPECT_EQ(static_cast<int>(w2->entities().all()[k.a].walk_bits),
                      static_cast<int>(w->entities().all()[k.a].walk_bits));
        }
        std::error_code ec;
        fs::remove(tmp, ec);
    }
    // The claim stays: he holds (the Stop is re-pushed after each pop while the scan hits), he does not cross.
    for (int i = 0; i < 30; ++i) one_tick(*w);
    EXPECT(w->entities().all()[k.a].sub_x <= 47);
    EXPECT(px0 >= 40);
    // The claim goes: the Stop ends, the walk runs, and the kerb bit is cleared by the committed step.
    std::fill(cw.begin(), cw.end(), 0u);
    bool crossed = false;
    for (int i = 0; i < 200 && arm2_rec(*w, k.a) && !crossed; ++i) {
        one_tick(*w);
        const goc::core::BoutRecord* z = arm2_rec(*w, k.a);
        const goc::core::Entity& ez = w->entities().all()[k.a];
        if (z && !z->park && ez.sub_x >= 48) {
            crossed = true;
            EXPECT((ez.walk_bits & goc::core::Entity::kWalkKerb) == 0);
        }
    }
    EXPECT(crossed);
}

// Carry r16 (0x5E0560 / 0x5E0670): the Stop goal's idle pick at frame 0 with the count left. Sprite variant +0x60 == 3 with
// +0x64 bit 0 clear: action 6 and set 8 (the paper idle). Its end (0x5E0670 f.47-f.63): set 8 with an action other than 10
// does not pop: action := 10, frame 0, the Stop stays; the next end pops it and +0x58 := 0.
GOC_TEST(carry16_idle_pick_variant3_plays_the_paper_idle_and_the_stop_ends_through_action_10) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Carry16RetailMover on;
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    if (!ts.retail_mover()) return;
    Carry16Kerb k;
    if (!carry16_stage_kerb(*w, k)) { std::printf("  (skipped: no lane cell / no sidestep)\n"); return; }
    auto& cw = ts.retail_mover_world_mutable()->claims_mutable();
    const std::size_t fw = w->grid()->fine_width();
    std::fill(cw.begin(), cw.end(), 0u);
    cw[static_cast<std::size_t>(k.wr) * fw + static_cast<std::size_t>(k.wc)] = 0xFF00u;
    bool parked = false;
    for (int i = 0; i < 40 && !parked; ++i) {
        one_tick(*w);
        const goc::core::BoutRecord* q = arm2_rec(*w, k.a);
        if (q && q->park) parked = true;
    }
    EXPECT(parked);
    if (!parked) return;
    std::fill(cw.begin(), cw.end(), 0u);   // the walk is free to go on once the Stop ends
    auto& all = mutable_all(*w);
    all[k.a].sprite_row = static_cast<std::uint16_t>((all[k.a].sprite_row & ~3u) | 3u);   // +0x60 = 3
    all[k.a].walk_bits = 0;                                                               // +0x64 bit 0 clear
    bool paper = false, ten = false, popped = false;
    for (int i = 0; i < 300 && arm2_rec(*w, k.a); ++i) {
        one_tick(*w);
        const goc::core::Entity& e = w->entities().all()[k.a];
        const goc::core::BoutRecord* q = arm2_rec(*w, k.a);
        if (q && q->park && e.anim_set == 8 && e.action == 6) paper = true;
        if (q && q->park && e.anim_set == 8 && e.action == 10) ten = true;
        if (q && !q->park && paper && ten) { popped = true; break; }
    }
    EXPECT(paper);
    EXPECT(ten);
    EXPECT(popped);
    EXPECT_EQ(static_cast<int>(w->entities().all()[k.a].anim_set), 0);
}

// 0x5DE580 L65, 0x565C30, 0x5E0670. Pop one Stop.
GOC_TEST(carry16_beaten_over_a_park_resumes_the_remaining_kerb_count) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Carry16RetailMover on;
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    Carry16Kerb k;
    EXPECT(carry16_stage_kerb(*w, k));
    if (k.wc < 0) return;
    auto* r = const_cast<goc::core::BoutRecord*>(arm2_rec(*w, k.a));
    EXPECT(r != nullptr);
    if (!r) return;
    r->park = r->stop_over = true;
    r->stop_count = 7;
    auto& e = mutable_all(*w)[k.a];
    e.walk_bits |= goc::core::Entity::kWalkKerb;
    e.beaten = 1;
    w->debug_beaten_react(k.a);
    const auto* q = arm2_rec(*w, k.a);
    EXPECT(q && q->park_left == 7 && q->stop_count >= 32);
    const std::string tmp = goctest::temp_fixture("goc_ext_g_double_stop");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    q = arm2_rec(*w, k.a);
    EXPECT(q && q->park_left == 7);
    for (int t = 0; t < 500 && q && q->park_left >= 0; ++t) {
        w->debug_fight_update(k.a);
        q = arm2_rec(*w, k.a);
    }
    EXPECT(q && q->park && q->walk_live && q->stop_over);
    EXPECT(q && q->park_left == -1 && q->stop_count == 7);
    EXPECT_EQ(static_cast<int>(w->entities().all()[k.a].action), 2);
}

// One axis is already at its end. The direction on re-exposure
// (0x5D2740) is still the original diagonal.
GOC_TEST(carry16_direction_survives_a_finished_axis_and_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    Carry16Kerb k;
    if (!carry16_stage_kerb(*w, k)) { EXPECT(false); return; }
    auto* r = const_cast<goc::core::BoutRecord*>(arm2_rec(*w, k.a));
    EXPECT(r != nullptr);
    if (!r) return;
    r->step_x = 0;
    r->step_y = 10;
    r->gx = r->gy = 1;
    mutable_all(*w)[k.a].walk_bits |= goc::core::Entity::kWalkKerb;
    const std::string tmp = goctest::temp_fixture("goc_ext_g_direction");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    const auto x = w->entities().all()[k.a].sub_x;
    w->debug_fight_update(k.a);
    const auto& e = w->entities().all()[k.a];
    EXPECT_EQ(e.sub_x, x);
    EXPECT_EQ(e.facing, goc::core::MovementSystem::facing_from_delta(1, 1));
}
