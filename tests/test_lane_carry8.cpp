// Lane carry round 8: (the person mailbox) and 4e (the phase-3 code-0 broadcast to
// the gang receivers through it). Retail anchors: the gang head's vt+0x60 0x4C9A20 (a node {sender +0,
// code +4} pushed at the FRONT of the +0x158 list by 0x514AF0, nothing for a dying head or himself),
// its vt+0x58 0x4C99D0 (0x514AB0 pops the front until empty, vt+0x5C each), the hood's vt+0x60 0x5A40C0
// (+0x48 / +0x4C, last writer wins) played by vt+0x58 0x6F7680 (vt+0x5C, then +0x48 := 0), the drain
// points 0x4C3DD0 @0x4C3EA6 / @0x4C4056 / 0x5D2740 0x6F22D0 L561 / L624 / L3674 / L3863,
// the delivery 0x5DD420 / 0x5DD630 (the shoot loop's vt+0x88(10, 3, 0, 0), 0x6F22D0) and the
// save (0x4D8190 L55: 0x401D9D = 0x5148F0 frees +0x158, 0x514950 writes nothing).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace fs = std::filesystem;

namespace {

bool c8_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c8_world() {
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
    w.advance(w.scheduler().tick_seconds());
    return w;
}

auto& c8_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

struct C8Cast {
    std::size_t v = SIZE_MAX;    // the victim hood
    std::size_t h = SIZE_MAX;    // his head
    std::size_t a = SIZE_MAX;    // a rival hood (the shooter)
    std::size_t ah = SIZE_MAX;   // the rival's head
    std::size_t mate = SIZE_MAX; // a second hood of the victim's head
    bool ok() const { return v != SIZE_MAX && h != SIZE_MAX && a != SIZE_MAX && ah != SIZE_MAX; }
};

bool c8_free(World& w, int c, int r) { return w.movement().walkable(c, r); }

// Put entity i on the first free cell of the rings around (c, r).
bool c8_put(World& w, std::size_t i, int c, int r) {
    auto& all = c8_all(w);
    for (int radius = 0; radius <= 5; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!c8_free(w, c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = all[i].sub_y = 48;
                return true;
            }
    return false;
}

// A victim hood with a live head (class 28) and a rival hood with a head of another gang, all on open
// street cells around (60, 60), no orders, the police moved off the scene, every other man of the two
// gangs sent to the far corner (the counts the head's arm reads are then the cast's alone).
C8Cast c8_cast(World& w) {
    C8Cast c;
    auto& all = c8_all(w);
    int gv = -1, ga = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang > 3) continue;
        if (e.head_index1 == 0 || e.head_index1 > all.size()) continue;
        const Entity& hd = all[e.head_index1 - 1];
        if (!hd.alive || hd.raw_tag != 28) continue;
        if (c.v == SIZE_MAX) {
            c.v = i;
            c.h = e.head_index1 - 1;
            gv = e.gang;
        } else if (e.gang != gv && c.a == SIZE_MAX) {
            c.a = i;
            c.ah = e.head_index1 - 1;
            ga = e.gang;
        }
    }
    if (!c.ok()) return c;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (i == c.v || i == c.h || i == c.a || i == c.ah) continue;
        const bool police = e.raw_tag >= 17 && e.raw_tag <= 20;
        const bool gang = e.gang == gv || e.gang == ga;
        if ((police || gang) && e.on_map()) {
            e.fine_col = 5;
            e.fine_row = 5;
        }
    }
    for (const std::size_t i : {c.v, c.h, c.a, c.ah}) w.orders().clear(i);
    c8_put(w, c.v, 60, 60);
    c8_put(w, c.h, all[c.v].fine_col, all[c.v].fine_row);
    c8_put(w, c.a, all[c.v].fine_col + 2, all[c.v].fine_row);
    c8_put(w, c.ah, all[c.a].fine_col, all[c.a].fine_row);
    for (const std::size_t i : {c.v, c.h, c.a, c.ah}) {
        all[i].arrested = false;
        all[i].aboard = false;
        all[i].weapon = 9;
        all[i].stealth = 255;
    }
    return c;
}

// n more men of the victim's gang beside his head (the counts of 0x4C6600 read them).
void c8_crowd(World& w, const C8Cast& c, int n) {
    auto& all = c8_all(w);
    const int g = all[c.v].gang;
    for (std::size_t i = 0; i < all.size() && n > 0; ++i) {
        Entity& e = all[i];
        if (i == c.v || i == c.h || e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
        if (e.raw_tag != 29 && e.raw_tag != 28) continue;
        if (!c8_put(w, i, all[c.h].fine_col, all[c.h].fine_row)) continue;
        w.orders().clear(i);
        --n;
    }
}

std::size_t c8_tagged(World& w, int tag, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

int c8_under_attack_telegrams(World& w, std::size_t reporter) {
    int n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == goc::core::TelegramKind::UnderAttack &&
            ev.reporter_index1 == static_cast<std::uint32_t>(reporter) + 1)
            ++n;
    return n;
}

const Order* c8_cur(World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q && q->has_current() ? q->current() : nullptr;
}


// Sets the +0x44 byte the look pass reads.
void c8_set_t(World& w, std::size_t i, std::uint8_t look_t_value) {
    auto& e = c8_all(w)[i];
    e.look_tick = look_t_value;   // carry r10 (3.B): the cadence reads the saved +0x44 byte itself
}

}  // namespace

// 0x4C9A20 + 0x514AF0 + 0x4C99D0 + 0x514AB0: a head's queue is a list whose front is the newest node;
// the drain pops the front until empty and runs vt+0x5C (0x4C9A60) on each.
GOC_TEST(carry_216_head_queue_is_newest_first_and_the_drain_empties_it) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    w->debug_mail_post(c.h, c.a, 3);
    w->debug_mail_post(c.h, c.ah, 4);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 2);
    std::uint8_t code = 99;
    EXPECT_EQ(w->debug_mail_top(c.h, &code), static_cast<std::uint32_t>(c.ah) + 1);   // the newest
    EXPECT_EQ(static_cast<int>(code), 4);
    const auto before = w->street_look_stats();
    w->debug_mail_drain(c.h);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT_EQ(w->street_look_stats().event3, before.event3 + 1);   // 0x4C9A60 case 3
    EXPECT_EQ(w->street_look_stats().event4, before.event4 + 1);   // 0x4C9A60 case 4
}

// 0x5A40C0: the hood's single slot, last writer wins; 0x6F7680 plays it (vt+0x5C) and clears +0x48.
GOC_TEST(carry_216_hood_slot_keeps_the_last_writer_and_is_cleared_by_the_play) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    w->debug_mail_post(c.v, c.a, 0);
    w->debug_mail_post(c.v, c.a, 4);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 1);
    std::uint8_t code = 99;
    EXPECT_EQ(w->debug_mail_top(c.v, &code), static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(static_cast<int>(code), 4);   // the code 0 was overwritten
    w->telegram_feed().raw().clear();
    const auto before = w->street_look_stats();
    w->debug_mail_drain(c.v);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    EXPECT_EQ(c8_under_attack_telegrams(*w, c.v), 1);                  // 0x6F1DD0 code 4
    EXPECT_EQ(w->street_look_stats().event3, before.event3 + 1);       // -> his head, code 3
    EXPECT_EQ(w->street_look_stats().event0, before.event0);           // the code 0 never played
    w->debug_mail_drain(c.v);                                          // empty slot: nothing
    EXPECT_EQ(c8_under_attack_telegrams(*w, c.v), 1);
}

// 0x4C9A20 / 0x5A40C0: no node for the sender himself or a dying receiver; the other person classes
// are not receivers of this mailbox (the base civilian's slot is a named reduction).
GOC_TEST(carry_216_post_gates) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c8_all(*w);
    w->debug_mail_post(c.h, c.h, 0);   // this != a2
    w->debug_mail_post(c.v, c.v, 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    all[c.h].alive = false;            // +0x24 & 0x38000000
    all[c.v].alive = false;
    w->debug_mail_post(c.h, c.a, 0);
    w->debug_mail_post(c.v, c.a, 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    all[c.h].alive = true;
    all[c.v].alive = true;
    // a police officer / official: not a receiver of this mailbox (carry r9: the civilian is one)
    for (const int tag : {17, 21, 24}) {
        const std::size_t o = c8_tagged(*w, tag);
        if (o == SIZE_MAX) continue;
        w->debug_mail_post(o, c.a, 0);
        EXPECT_EQ(static_cast<int>(w->debug_mail_count(o)), 0);
    }
}

// 0x5DD630(10, 3, 0, 0) -> 0x5DD420 -> vt+0x60: a head queues, a hood stores, nobody beyond the
// square of radius 10 hears, the sender never hears himself; an immediate delivery (a5 = 1) is vt+0x5C.
GOC_TEST(carry_467_4e_phase3_broadcast_reaches_gang_receivers_through_the_mailbox) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c8_all(*w);
    // the rival's head stands outside the square (11 cells away), mine inside
    EXPECT(c8_put(*w, c.ah, all[c.a].fine_col + 12, all[c.a].fine_row));
    w->debug_police_broadcast(c.a, 10, 3, 0, false);
    std::uint8_t code = 99;
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 1);                    // 0x4C9A20
    EXPECT_EQ(w->debug_mail_top(c.h, &code), static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(static_cast<int>(code), 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 1);                    // 0x5A40C0
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.a)), 0);                    // the sender
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.ah)), 0);                   // out of range
    // the immediate form (vt+0x5C): the head's case 0 runs at once, nothing is queued
    w->debug_mail_drain(c.h);
    w->debug_mail_drain(c.v);
    const auto before = w->street_look_stats();
    w->debug_police_broadcast(c.a, 10, 3, 0, true);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT(w->street_look_stats().event0 > before.event0);
}

// The drain points: a head plays his queue at the 16th update (0x5D2740 after vt+0xA0) and
// not between; a hood in goal 1 plays at (tick + 8) & 0xF after the update's first step (0x6F22D0
// L561) and at the base executor's 16th update; a head on the returning-home leg plays at every update
// (0x4C3DD0 @0x4C3EA6, where the +0x150 bit 0 gate then drops the message).
GOC_TEST(carry_216_drain_points) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    // head (carry r11, 3.C: he runs the goal-1 arm himself, 0x4C3DD0's default -> 0x6F22D0 case 1,
    // so he steps twice, the arm's ++ and the base executor's): (look_t + 2) & 0xF == 0 plays
    w->debug_mail_post(c.h, c.a, 4);
    c8_set_t(*w, c.h, 13);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 1);   // 15: not a 16th update
    c8_set_t(*w, c.h, 14);
    const auto before = w->street_look_stats();
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT_EQ(w->street_look_stats().event4, before.event4 + 1);
    // hood, goal 1: the first step gives 8 -> (8 + 8) & 0xF == 0
    w->debug_mail_post(c.v, c.a, 4);
    c8_set_t(*w, c.v, 3);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 1);   // 4, 5: neither point
    c8_set_t(*w, c.v, 7);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);   // (8 + 8) & 0xF
    // hood, goal 1: the base executor's step lands on 16 (the first gives 15: (15 + 8) & 0xF != 0)
    w->debug_mail_post(c.v, c.a, 4);
    c8_set_t(*w, c.v, 14);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    // the returning-home head: every update
    Order home;
    home.kind = OrderKind::ReturnToBase;
    w->orders().set_order(c.h, home);
    w->debug_mail_post(c.h, c.a, 4);
    c8_set_t(*w, c.h, 3);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
}

// 0x4D8190 L55 (0x401D9D = 0x5148F0 on +0x158, then the stub 0x514950): a save frees the head's queue
// on the live object and writes nothing of it; the hood's +0x48 / +0x4C is in no save core (0x460D00,
// 0x6F7E20) and is dropped with it (named: the replay stays identical); a load starts empty.
GOC_TEST(carry_216_a_save_frees_the_mailbox_and_the_load_has_none) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    w->debug_mail_post(c.h, c.a, 0);
    w->debug_mail_post(c.v, c.a, 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 1);
    const std::string tmp = (fs::temp_directory_path() / "goc_carry8_mail.sav").string();
    EXPECT(goc::core::save_world_state(*w, "carry8", tmp));
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    auto w2 = c8_world();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "carry8", tmp));
    EXPECT_EQ(static_cast<int>(w2->debug_mail_count(c.h)), 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- Round 9: (the base classes' single mailbox slot) -----------------------------
// 0x5A40C0 (vt+0x60: +0x48 := sender, +0x4C := code, this != sender, not dying) is the civilian's /
// the command's / a gang-15 hood's slot; it is played by 0x5D2740 (++(+0x44), every 16th:
// vt+0xA0 then vt+0x58 = 0x5A3C70: vt+0x5C(sender, code), then +0x48 := 0); vt+0x5C is the base
// 0x5D6B70, whose code 0 / 4 / 10 is the flee 0x5DBF30 (vt+0xF8).
namespace {

std::size_t c9_civilian(World& w, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 16)
            return i;
    return SIZE_MAX;
}

}  // namespace

GOC_TEST(carry_9_base_slot_the_phase3_broadcast_posts_to_a_civilian_and_the_16th_step_plays_it) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    const std::size_t civ = c9_civilian(*w);
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    auto& all = c8_all(*w);
    EXPECT(c8_put(*w, civ, all[c.a].fine_col + 4, all[c.a].fine_row));
    w->orders().clear(civ);
    // 0x5DD420: a street person of class >= 0x10 in the square hears it; the slot keeps one message.
    w->debug_police_broadcast(c.a, 10, 3, 0, false);
    std::uint8_t code = 99;
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(civ)), 1);
    EXPECT_EQ(w->debug_mail_top(civ, &code), static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(static_cast<int>(code), 0);
    // beyond the square of radius 10: nobody hears
    const std::size_t far = c9_civilian(*w, civ);
    if (far != SIZE_MAX) {
        EXPECT(c8_put(*w, far, all[c.a].fine_col + 14, all[c.a].fine_row));
        w->debug_police_broadcast(c.a, 10, 3, 0, false);
        EXPECT_EQ(static_cast<int>(w->debug_mail_count(far)), 0);
    }
    // the play (vt+0x58) -> vt+0x5C(sender, 0) -> 0x5D6B70 case 0: the flee 0x5DBF30 from the sender
    w->debug_mail_drain(civ);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(civ)), 0);
    bool fled = false;
    for (int t = 0; t < 6 && !fled; ++t) {
        w->advance(w->scheduler().tick_seconds());
        fled = all[civ].flee_from1 == static_cast<std::uint32_t>(c.a) + 1;
    }
    EXPECT(fled);
}

GOC_TEST(carry_9_base_slot_is_played_by_the_civilians_own_16th_step) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    // every walking civilian gets a code-4 message; the director's 0x5D2740 L505 step lands each on a
    // multiple of 16 within 16 steps of his own, so within 40 heavy ticks a walker's slot is empty
    // again (played) while a message posted to a civilian that never steps would stay.
    const auto& all = w->entities().all();
    std::vector<std::size_t> posted;
    for (std::size_t i = 0; i < all.size() && posted.size() < 40; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 16 && i != c.a) {
            w->debug_mail_post(i, c.a, 4);
            posted.push_back(i);
        }
    EXPECT(posted.size() >= 10);
    for (int t = 0; t < 60; ++t) w->advance(w->scheduler().tick_seconds());
    int played = 0;
    for (const std::size_t i : posted) played += w->debug_mail_count(i) == 0 ? 1 : 0;
    std::printf("  %d of %zu slots played in 60 ticks\n", played, posted.size());
    EXPECT(played * 2 >= static_cast<int>(posted.size()));
}

GOC_TEST(carry_9_base_slot_command_and_gang15_hood_play_at_the_base_16th) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C8Cast c = c8_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c8_all(*w);
    // the command (class 30): 0x460AE0 falls through to the base executor 0x5D2740 L505
    const std::uint32_t k1 = w->gang_slot_command_index1(static_cast<std::size_t>(all[c.v].gang));
    EXPECT(k1 != 0);
    if (k1 != 0 && all[k1 - 1].alive) {
        const std::size_t k = k1 - 1;
        w->debug_mail_post(k, c.a, 0);
        EXPECT_EQ(static_cast<int>(w->debug_mail_count(k)), 1);
        c8_set_t(*w, k, 3);
        w->debug_run_street_looks();
        EXPECT_EQ(static_cast<int>(w->debug_mail_count(k)), 1);   // not a 16th step
        c8_set_t(*w, k, 15);
        w->debug_run_street_looks();
        EXPECT_EQ(static_cast<int>(w->debug_mail_count(k)), 0);   // vt+0x58 at the 16th
    }
    // a gang-15 hood (never posted to before): the slot, played by the base executor's 16th step
    all[c.v].gang = -1;
    w->debug_mail_post(c.v, c.a, 0);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 1);
    c8_set_t(*w, c.v, 15);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 0);
    // 0x4C9A20: the head has a queue even without an employer.
    // 0x4C9A60: code 0 still reaches LABEL_101.
    all[c.h].gang = -1;
    w->debug_mail_post(c.h, c.a, 0);
    w->debug_mail_post(c.h, c.a, 4);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 2);
    c8_set_t(*w, c.h, 13);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 2);
    const auto played = w->police_look_stats().mail_played;
    c8_set_t(*w, c.h, 14);
    w->debug_run_street_looks();
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
    EXPECT(w->police_look_stats().mail_played >= played + 2);
}

// ---- Round 9: ---------------------------------------------------------------------
// 0x626DC0 0x6EC580: a business hosted by the gang's command (class 30: a gang-held
// cell with no runner) adds the week's signed profit to the treasury (`+0x1264 += profit; +0x514 =
// profit + cash`, no clamp, no cash test), and 0x627A20 forces its gross to 0 so the gang eats
// the running cost. The treasury therefore goes below zero in the rollover's money tick: this is what
// took the cold seed's g3 from $52 to $-418 before the succession gate (a retail rule, not a bug).
GOC_TEST(carry_g3_negcash_a_command_hosted_loss_takes_the_treasury_below_zero) {
    if (!c8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c8_world();
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = *const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* shop = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.occupied || c.runner_gang >= 0 || c.premises) continue;
        if (c.biz_kind == 0x80 || c.biz_kind >= w->econ_state()->records.size()) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->runner_gang = 3;      // held by gang 3's command: no runner person
    shop->runner_entity = 0;
    w->debug_set_gang_cash(3, 52);
    EXPECT(w->debug_run_master_money(*shop));
    EXPECT(shop->biz_profit < 0);   // the command's front sells nothing: the gang eats the cost
    EXPECT_EQ(w->gangs()[3].cash, 52 + static_cast<std::int64_t>(shop->biz_profit));
    EXPECT(w->gangs()[3].cash < 0);   // no floor on the treasury
}
