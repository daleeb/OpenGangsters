// Lane carry round 7: (the person message vt+0x5C a gunshot sends before its roll,
// replacing the recode's 8-cell reaction ring). Retail anchors: the notify 0x6F7490 / 0x516860 /
// 0x425880 L22 (code 4); the hood arm 0x6F1DD0; the head's 0x4C9A60 cases 3 / 4 -> 0x4CA710(a4) ->
// 0x4CA9D0 (a4 3 / 4) -> 0x4C8520 / 0x4CB790; the constable 0x516450 case 4; the squad 0x745E70; the
// F.B.I. agent 0x4255A0 / senior 0x583400; the base 0x5D6B70 case 4.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include <algorithm>
#include "core/police/police_squad.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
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

bool c7_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c7_world() {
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

auto& c7_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

struct C7Cast {
    std::size_t v = SIZE_MAX;    // the victim hood
    std::size_t h = SIZE_MAX;    // his head
    std::size_t a = SIZE_MAX;    // a rival hood (the shooter)
    std::size_t ah = SIZE_MAX;   // the rival's head
    std::size_t mate = SIZE_MAX; // a second hood of the victim's head
    bool ok() const { return v != SIZE_MAX && h != SIZE_MAX && a != SIZE_MAX && ah != SIZE_MAX; }
};

bool c7_free(World& w, int c, int r) { return w.movement().walkable(c, r); }

// Put entity i on the first free cell of the rings around (c, r).
bool c7_put(World& w, std::size_t i, int c, int r) {
    auto& all = c7_all(w);
    for (int radius = 0; radius <= 5; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!c7_free(w, c + dx, r + dy)) continue;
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
C7Cast c7_cast(World& w) {
    C7Cast c;
    auto& all = c7_all(w);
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
    c7_put(w, c.v, 60, 60);
    c7_put(w, c.h, all[c.v].fine_col, all[c.v].fine_row);
    c7_put(w, c.a, all[c.v].fine_col + 2, all[c.v].fine_row);
    c7_put(w, c.ah, all[c.a].fine_col, all[c.a].fine_row);
    for (const std::size_t i : {c.v, c.h, c.a, c.ah}) {
        all[i].arrested = false;
        all[i].aboard = false;
        all[i].weapon = 9;
        all[i].stealth = 255;
    }
    return c;
}

// n more men of the victim's gang beside his head (the counts of 0x4C6600 read them).
void c7_crowd(World& w, const C7Cast& c, int n) {
    auto& all = c7_all(w);
    const int g = all[c.v].gang;
    for (std::size_t i = 0; i < all.size() && n > 0; ++i) {
        Entity& e = all[i];
        if (i == c.v || i == c.h || e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
        if (e.raw_tag != 29 && e.raw_tag != 28) continue;
        if (!c7_put(w, i, all[c.h].fine_col, all[c.h].fine_row)) continue;
        w.orders().clear(i);
        --n;
    }
}

std::size_t c7_tagged(World& w, int tag, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

int c7_under_attack_telegrams(World& w, std::size_t reporter) {
    int n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == goc::core::TelegramKind::UnderAttack &&
            ev.reporter_index1 == static_cast<std::uint32_t>(reporter) + 1)
            ++n;
    return n;
}

const Order* c7_cur(World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q && q->has_current() ? q->current() : nullptr;
}

}  // namespace

// 0x6F1DD0 (whole body): a hood shot by a rival never engages on his own (the class 29
// victim only forwards); with a head he sends vt+0x5C(shooter, 3) to him (LABEL_51) and files
// Msg_UnderAttack first. The head's 0x4C9A60 case 3 then dispatches the shooter's head.
GOC_TEST(carry_455_hood_shot_by_a_rival_forwards_code_3_to_his_head) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    const auto before = w->street_look_stats();
    w->telegram_feed().raw().clear();
    w->person_message(c.v, c.a, 4);
    const auto& st = w->street_look_stats();
    EXPECT_EQ(st.event3, before.event3 + 1);   // the head's case 3
    EXPECT_EQ(c7_under_attack_telegrams(*w, c.v), 1);
    // he did nothing on his own: no Shoot, no flee goal on the victim from the arm
    const Order* cur = c7_cur(*w, c.v);
    EXPECT(!cur || cur->kind != OrderKind::Shoot || c7_all(*w)[c.v].head_index1 != 0);
    EXPECT_EQ(static_cast<int>(c7_all(*w)[c.v].flee_from1), 0);
}

// The same arm with his head dead: nothing at all (the hood never engages by himself).
GOC_TEST(carry_455_hood_with_no_live_head_does_nothing) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    c7_all(*w)[c.h].alive = false;
    const auto before = w->street_look_stats();
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event3, before.event3);
    EXPECT(!c7_cur(*w, c.v));
}

// 0x6F1DD0 gates: the top goal (a Shoot goal 3), a GoTo carrying the no-distract bit (L29), a held
// man (L72), a police shooter or a civilian (LABEL_52 / L109: only classes 28 / 29 / 31 pass), and
// the sender himself send nothing to the head.
GOC_TEST(carry_455_hood_arm_gates) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    const auto n3 = [&] { return w->street_look_stats().event3; };
    const auto base = n3();
    // a Shoot goal on top: goal 3 is no arm
    Order shoot;
    shoot.kind = OrderKind::Shoot;
    shoot.target_index1 = static_cast<std::uint32_t>(c.a) + 1;
    shoot.target_id = all[c.a].id;
    w->orders().set_order(c.v, shoot);
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(n3(), base);
    w->orders().clear(c.v);
    // a no-distract GoTo
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = goc::core::kOrderNoDistract;
    go.dest_col = all[c.v].fine_col;
    go.dest_row = all[c.v].fine_row;
    w->orders().set_order(c.v, go);
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(n3(), base);
    w->orders().clear(c.v);
    // held
    all[c.v].arrested = true;
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(n3(), base);
    all[c.v].arrested = false;
    // the sender is a civilian or a policeman
    const std::size_t civ = c7_tagged(*w, 16);
    const std::size_t cop = c7_tagged(*w, 17);
    EXPECT(civ != SIZE_MAX && cop != SIZE_MAX);
    if (civ != SIZE_MAX) { w->person_message(c.v, civ, 4); EXPECT_EQ(n3(), base); }
    if (cop != SIZE_MAX) { w->person_message(c.v, cop, 4); EXPECT_EQ(n3(), base); }
    // himself
    w->person_message(c.v, c.v, 4);
    EXPECT_EQ(n3(), base);
    // and with every gate open the arm does run
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(n3(), base + 1);
}

// 0x6F1DD0 LABEL_52: a sender of his own gang (+0x74 equal) goes to the head as code 0, not 3.
GOC_TEST(carry_455_hood_shot_by_his_own_gang_sends_code_0) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    // the rival hood changes sides
    all[c.a].gang = all[c.v].gang;
    all[c.a].head_index1 = all[c.v].head_index1;
    const auto before = w->street_look_stats();
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event3, before.event3);
    EXPECT_EQ(w->street_look_stats().event0, before.event0 + 1);
}

// 0x4C9A60 case 4: the head files Msg_UnderAttack (gang != 15) and runs the same switch.
GOC_TEST(carry_455_head_shot_directly_files_the_telegram_and_runs_case_4) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    const auto before = w->street_look_stats();
    w->telegram_feed().raw().clear();
    w->person_message(c.h, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event4, before.event4 + 1);
    EXPECT_EQ(c7_under_attack_telegrams(*w, c.h), 1);
    // held: nothing, no telegram (the held test comes first on foot)
    w->telegram_feed().raw().clear();
    c7_all(*w)[c.h].arrested = true;
    w->person_message(c.h, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event4, before.event4 + 1);
    EXPECT_EQ(c7_under_attack_telegrams(*w, c.h), 0);
}

// 0x4CA9D0 a4 = 3 / 4: v8 >= 3 and vt+0x148 armed -> vt+0x14C(shooter); otherwise 0x4CB790,
// the crew flee. An unarmed head with an armed rival flees with his crew; the shooter is a man of the
// rival's head, so the dispatch targets the rival head.
GOC_TEST(carry_455_unarmed_head_flees_his_crew_when_shot_at) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    all[c.h].weapon = 0;
    all[c.v].weapon = 0;
    // the rival head is fighting (goal 3): a Shoot order on the victim
    Order shoot;
    shoot.kind = OrderKind::Shoot;
    shoot.target_index1 = static_cast<std::uint32_t>(c.v) + 1;
    shoot.target_id = all[c.v].id;
    w->orders().set_order(c.ah, shoot);
    const auto before = w->street_look_stats();
    w->person_message(c.h, c.a, 4);
    const auto& st = w->street_look_stats();
    EXPECT_EQ(st.event4, before.event4 + 1);
    EXPECT_EQ(st.engages, before.engages);
    EXPECT(st.flees > before.flees);
    const Order* cur = c7_cur(*w, c.h);
    EXPECT(cur && cur->kind == OrderKind::GoTo && (cur->flags & goc::core::kOrderNoDistract));
}

// ...and an armed head with the numbers engages: 0x4C8520 over the rival head's group.
GOC_TEST(carry_455_armed_head_engages_the_shooters_group) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    c7_crowd(*w, c, 4);
    Order shoot;
    shoot.kind = OrderKind::Shoot;
    shoot.target_index1 = static_cast<std::uint32_t>(c.v) + 1;
    shoot.target_id = all[c.v].id;
    w->orders().set_order(c.ah, shoot);
    const auto before = w->street_look_stats();
    w->person_message(c.h, c.a, 4);
    const auto& st = w->street_look_stats();
    EXPECT_EQ(st.event4, before.event4 + 1);
    EXPECT(st.engages > before.engages);
    EXPECT_EQ(st.flees, before.flees);
}

// GitHub #20: the whole sum of 0x4CA9D0 case 4 for a leader on a Kill, 1 to 3 men a side.
// His own men near him, himself among them (0x4C6600), + 1 + b - the other side's, as a byte; 3 or
// more and a gun: he fights (0x4C8520), else the crew runs (0x4CB790). b = 1 for the Kill, - 1 when
// the order is marked (+0xC bit 1), + 1 for a grudge (0x5A4400 > 0x80), - 1 for his wits
// (+0x80 > 0x20), and the byte is cut to 3. So b = 0 / 1 unmarked and 3 / 0 marked, without / with
// the grudge. At two men short a sum of -1 wraps to 255: he fights. That is the original's own.
GOC_TEST(gh20_the_odds_of_a_leader_shot_at_on_a_kill_order) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    const std::size_t rival = static_cast<std::size_t>(all[c.ah].gang);
    const std::size_t civilian = c7_tagged(*w, 16);
    EXPECT(civilian != SIZE_MAX);
    if (civilian == SIZE_MAX) return;
    const auto men = [&](int gang, std::size_t not_him) {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < all.size() && out.size() < 2; ++i)
            if (i != not_him && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
                all[i].gang == gang && all[i].raw_tag == 29)
                out.push_back(i);
        return out;
    };
    const auto own = men(all[c.h].gang, c.h), foes = men(all[c.ah].gang, c.ah);
    EXPECT(own.size() == 2 && foes.size() == 2);
    if (own.size() != 2 || foes.size() != 2) return;
    // [marked][grudge][own men - their men + 2]
    constexpr bool fights[2][2][5] = {{{true, false, false, false, true}, {false, false, false, true, true}},
                                      {{false, true, true, true, true}, {true, false, false, false, true}}};
    const std::vector<Entity> keep = all;
    for (const int marked : {0, 1})
        for (const int grudge : {0, 1})
            for (int a = 1; a <= 3; ++a)
                for (int b = 1; b <= 3; ++b) {
                    all = keep;
                    for (const std::size_t i : {c.v, c.a}) all[i].fine_col = all[i].fine_row = 5;
                    c7_put(*w, c.h, 60, 60);
                    c7_put(*w, c.ah, 63, 60);
                    for (int k = 1; k < a; ++k) c7_put(*w, own[static_cast<std::size_t>(k - 1)], 60, 60);
                    for (int k = 1; k < b; ++k) c7_put(*w, foes[static_cast<std::size_t>(k - 1)], 63, 60);
                    all[c.h].intelligence = 64;
                    all[c.h].attitude_hostility[rival] = grudge ? 100 : 0;
                    all[c.h].attitude_fear[rival] = 0;
                    Order kill;
                    kill.kind = OrderKind::KillPerson;
                    kill.target_index1 = static_cast<std::uint32_t>(c.ah) + 1;
                    kill.target_id = all[c.ah].id;
                    kill.flags = goc::core::kOrderCopy80 | (marked ? goc::core::kOrderAggressive : 0u);
                    w->orders().set_order(c.h, kill);
                    Order back;
                    back.kind = OrderKind::Shoot;
                    back.target_index1 = static_cast<std::uint32_t>(c.h) + 1;
                    back.target_id = all[c.h].id;
                    w->orders().set_order(c.ah, back);
                    w->debug_street_look_ring(civilian);   // the cell index reads the new places
                    const auto before = w->street_look_stats();
                    w->person_message(c.h, c.ah, 4);
                    const auto& st = w->street_look_stats();
                    const bool want = fights[marked][grudge][a - b + 2];
                    const bool ok = (st.engages > before.engages) == want && (st.flees > before.flees) == !want;
                    EXPECT(ok);
                    if (!ok) std::printf("  marked %d grudge %d, %d against %d: want %s\n", marked, grudge, a, b, want ? "fight" : "flight");
                    for (const std::size_t i : {c.h, c.ah, own[0], own[1]}) w->orders().clear(i);
                }
}

// GitHub #20 in play: a man on a street Kill and a rival leader who really fires at him, one against one,
// no grudge. The gunshot's notify (code 4) reaches 0x4C9A60 case 4, and 0x4CA9D0 sends him running
// (0x4CB790) from the first shot without the street order's mark; with it he stays on his Kill. The
// shooter has to be a leader: for a class 29 shooter 0x4C9A60 weighs his +0xBC instead.
GOC_TEST(gh20_a_street_killer_under_real_fire) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int dist : {2, 4})
        for (const bool marked : {false, true}) {
            auto w = c7_world();
            EXPECT(w.has_value());
            if (!w) return;
            const C7Cast c = c7_cast(*w);
            EXPECT(c.ok());
            if (!c.ok()) return;
            auto& all = c7_all(*w);
            const auto own = static_cast<std::size_t>(all[c.v].gang);
            const auto rival = static_cast<std::size_t>(all[c.a].gang);
            for (const std::size_t i : {c.h, c.ah}) all[i].fine_col = all[i].fine_row = 5;
            c7_put(*w, c.v, 60, 60);
            c7_put(*w, c.a, 60 + dist, 60);
            for (const std::size_t i : {c.v, c.a}) {
                all[i].intelligence = 64;
                all[i].firearms = 0;   // neither hits much: the nerve is the matter here
                for (std::size_t g = 0; g < 4; ++g) all[i].attitude_hostility[g] = all[i].attitude_fear[g] = 0;
            }
            const auto order_on = [&](OrderKind kind, std::size_t t, bool mark) {
                Order o;
                o.kind = kind;
                o.target_index1 = static_cast<std::uint32_t>(t) + 1;
                o.target_id = all[t].id;
                o.dest_col = all[t].fine_col;
                o.dest_row = all[t].fine_row;
                o.flags = mark ? goc::core::kOrderAggressive : 0u;
                return o;
            };
            // Both take a street order (0x6DA6D0 makes each the leader of his group).
            EXPECT_EQ(w->street_group_order(own, {c.v}, order_on(OrderKind::KillPerson, c.a, marked)), 1);
            EXPECT_EQ(w->street_group_order(rival, {c.a}, order_on(OrderKind::KillPerson, c.v, true)), 1);
            EXPECT(all[c.v].raw_tag == 28 && all[c.a].raw_tag == 28);
            w->orders().set_order(c.a, order_on(OrderKind::Shoot, c.v, true));   // no search first
            (void)w->orders().take_released_shots();
            int at_him = 0;
            bool ran = false;
            for (int t = 0; t < 400 && at_him < 5 && !ran; ++t) {
                w->debug_run_ticks(1);
                for (const auto& shot : w->orders().take_released_shots())
                    if (shot.shooter_index == c.a && shot.target_index1 == c.v + 1) ++at_him;
                ran = all[c.v].flee_from1 != 0;
                if (!all[c.v].alive || !all[c.a].alive) break;
            }
            EXPECT(at_him > 0 || ran);
            EXPECT_EQ(ran, !marked);
            const Order* o = c7_cur(*w, c.v);
            if (marked && all[c.v].alive && all[c.a].alive) EXPECT(o && o->kind == OrderKind::KillPerson);
            std::printf("  %d cells, %s: %d shots at him, he %s\n", dist, marked ? "marked" : "unmarked", at_him,
                        ran ? "runs" : "stays");
        }
}

// 0x5D6B70 case 4: the civilian, the accountant, the lawyer and the command flee the
// shooter (vt+0xF8 0x5DBF30) unless in goal 13 (vt+0xB0); they never engage.
GOC_TEST(carry_455_civilian_flees_when_shot_at) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    const std::size_t civ = c7_tagged(*w, 16);
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    auto& all = c7_all(*w);
    c7_put(*w, civ, all[c.v].fine_col, all[c.v].fine_row);
    w->orders().clear(civ);
    all[civ].flee_from1 = 0;
    w->person_message(civ, c.a, 4);
    w->debug_run_ticks(2);
    EXPECT(all[civ].flee_from1 == static_cast<std::uint32_t>(c.a) + 1);
}

// 0x516450 case 4: the constable shoots back (vt+0xFC 0x516770: a kind-3 goal on the shooter) and his
// squad (+0x88) hears code 3 (0x745E70: a Kill on the shooter unless it has one).
GOC_TEST(carry_455_constable_shoots_back_and_the_squad_takes_a_kill) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    std::size_t cop = SIZE_MAX, head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17 &&
            all[i].squad_index1 == 0 && all[i].on_map()) {
            if (head == SIZE_MAX) head = i;
            else { cop = i; break; }
        }
    EXPECT(cop != SIZE_MAX && head != SIZE_MAX);
    if (cop == SIZE_MAX || head == SIZE_MAX) return;
    // a squad of two: the first constable promoted to its head (class 18), the second his member
    EXPECT(goc::core::promote_to_squad_head(const_cast<goc::core::EntityStore&>(w->entities()),
                                            w->police_squads(), head, goc::core::SquadList::Guard));
    EXPECT(goc::core::squad_add_member(const_cast<goc::core::EntityStore&>(w->entities()),
                                       w->police_squads(), head, cop));
    c7_put(*w, cop, all[c.a].fine_col + 1, all[c.a].fine_row);
    c7_put(*w, head, all[cop].fine_col, all[cop].fine_row);
    w->orders().clear(cop);
    w->orders().clear(head);
    all[cop].police_stats = {150, 8, 250, 9};
    w->person_message(cop, c.a, 4);
    const Order* co = c7_cur(*w, cop);
    EXPECT(co && co->kind == OrderKind::KillPerson &&
           co->target_index1 == static_cast<std::uint32_t>(c.a) + 1);
    const Order* ho = c7_cur(*w, head);
    EXPECT(ho && ho->kind == OrderKind::KillPerson &&
           ho->target_index1 == static_cast<std::uint32_t>(c.a) + 1);
}

// 0x4255A0 case 4: the F.B.I. agent only forwards to his detail (+0x88); the recode's
// details are records with no street place, so the agent does nothing at all; and he never flees.
GOC_TEST(carry_455_fbi_agent_forwards_only) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    std::size_t agent = c7_tagged(*w, 19);
    if (agent == SIZE_MAX) {   // Scene1 ships no agent on the street: a constable stands for him
        agent = c7_tagged(*w, 17);
        EXPECT(agent != SIZE_MAX);
        if (agent == SIZE_MAX) return;
        all[agent].raw_tag = 19;
    }
    c7_put(*w, agent, all[c.a].fine_col + 1, all[c.a].fine_row);
    w->orders().clear(agent);
    w->person_message(agent, c.a, 4);
    w->debug_run_ticks(2);
    EXPECT(!c7_cur(*w, agent));
    EXPECT_EQ(static_cast<int>(all[agent].flee_from1), 0);
}

// The notify runs inside the shooter's update, before the roll: a Shoot order on a hood whose head can
// answer: by the tick the first shot is released the head's case 3 has run.
GOC_TEST(carry_455_reaction_runs_before_the_roll) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    Order shoot;
    shoot.kind = OrderKind::Shoot;
    shoot.target_index1 = static_cast<std::uint32_t>(c.v) + 1;
    shoot.target_id = all[c.v].id;
    w->orders().set_order(c.a, shoot);
    const auto before = w->street_look_stats().event3;
    bool fired = false;
    for (int t = 0; t < 120 && !fired; ++t) {
        w->debug_run_ticks(1);
        fired = !w->orders().take_released_shots().empty();
        if (fired) EXPECT(w->street_look_stats().event3 > before);
    }
    EXPECT(fired);
}

// 0x6F1DD0: a hood riding in a car (vt+0xA4) answers code 4 only: Msg_UnderAttack, then (not
// held, gun in hand) his head's case 3; nothing for any other top state.
GOC_TEST(carry_455_riding_hood_files_the_telegram_and_calls_his_head) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    c7_all(*w)[c.v].aboard = true;
    const auto before = w->street_look_stats();
    w->telegram_feed().raw().clear();
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event3, before.event3 + 1);
    EXPECT_EQ(c7_under_attack_telegrams(*w, c.v), 1);
    // unarmed: the telegram only
    w->telegram_feed().raw().clear();
    c7_all(*w)[c.v].weapon = 0;
    w->person_message(c.v, c.a, 4);
    EXPECT_EQ(w->street_look_stats().event3, before.event3 + 1);
    EXPECT_EQ(c7_under_attack_telegrams(*w, c.v), 1);
}

// 0x5D6B70: the command (class 30) runs the base arm too (his vtable's +0x5C): he flees the shooter.
GOC_TEST(carry_455_the_command_flees_when_shot_at) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    const std::size_t boss = w->designated_boss_index1(static_cast<std::size_t>(all[c.v].gang));
    EXPECT(boss != 0);
    if (boss == 0) return;
    const std::size_t b = boss - 1;
    c7_put(*w, b, all[c.a].fine_col + 1, all[c.a].fine_row);
    w->orders().clear(b);
    all[b].flee_from1 = 0;
    const auto before = w->street_look_stats();
    w->person_message(b, c.a, 4);
    w->debug_run_ticks(2);
    EXPECT_EQ(all[b].flee_from1, static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(w->street_look_stats().event4, before.event4);   // not the head's 0x4C9A60
}

// 0x745E70 codes 0 / 3 / 4: a squad head shot at takes a kind-26 Kill on the shooter (a hood), unless
// his order is one already.
GOC_TEST(carry_455_squad_head_shot_at_takes_a_kill) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    std::size_t head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17 &&
            all[i].squad_index1 == 0 && all[i].on_map()) {
            head = i;
            break;
        }
    EXPECT(head != SIZE_MAX);
    if (head == SIZE_MAX) return;
    EXPECT(goc::core::promote_to_squad_head(const_cast<goc::core::EntityStore&>(w->entities()),
                                            w->police_squads(), head, goc::core::SquadList::Guard));
    c7_put(*w, head, all[c.a].fine_col + 1, all[c.a].fine_row);
    w->orders().clear(head);
    w->person_message(head, c.a, 4);
    const Order* ho = c7_cur(*w, head);
    EXPECT(ho && ho->kind == OrderKind::KillPerson &&
           ho->target_index1 == static_cast<std::uint32_t>(c.a) + 1);
}

// ---- Round 10 ---------------------------------------------------------------------------------

// 0x4C9A60 (cases 3 / 4, LABEL_42): an armed head riding in a car, not held, calls his
// +0x154 car's vt+0x40 = 0x615730 (the car turns to the kerb to park); unarmed (vt+0x148 false) or held:
// nothing.
GOC_TEST(carry_10_an_armed_head_aboard_pulls_his_car_in_when_shot_at) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = c7_all(*w);
    auto& es = const_cast<goc::core::EntityStore&>(w->entities());
    // The human gang's head with a dealt car (the kit1 route: Give vehicle 0x683F10, then the commit's
    // deal 0x49C530 writes the +0x154 slot), and a rival man as the shooter.
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    if (hg < 0) { std::printf("  (skipped: no human gang)\n"); return; }
    struct { std::size_t h = SIZE_MAX, a = SIZE_MAX; } c;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive || !all[i].on_map()) continue;
        if (c.h == SIZE_MAX && all[i].raw_tag == 28 && all[i].gang == hg && all[i].type_index != 31) c.h = i;
        if (c.a == SIZE_MAX && all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != hg) c.a = i;
    }
    if (c.h == SIZE_MAX || c.a == SIZE_MAX) { std::printf("  (skipped: no cast)\n"); return; }
    for (const std::size_t i : {c.h}) w->orders().clear(i);
    if (!w->res_apply(31, static_cast<std::uint32_t>(c.h) + 1, 0, 0)) { std::printf("  (skipped: no vehicle)\n"); return; }
    goc::core::TeamSchedule ts;
    ts.gang = hg;
    ts.head1 = static_cast<std::uint32_t>(c.h) + 1;
    w->deal_team_cars(ts);
    const int gw = static_cast<int>(w->grid()->fine_width()), gh = static_cast<int>(w->grid()->fine_height());
    const int hc = w->gangs()[static_cast<std::size_t>(hg)].hq_col, hr = w->gangs()[static_cast<std::size_t>(hg)].hq_row;
    const auto dc = static_cast<std::uint16_t>(hc > gw / 2 ? 8 : gw - 9);
    const auto dr = static_cast<std::uint16_t>(hr > gh / 2 ? 8 : gh - 9);
    if (!w->driving().maybe_start_journey(es, c.h, dc, dr, w->movement())) {
        std::printf("  (skipped: no journey)\n");
        return;
    }
    std::uint32_t car1 = 0;
    (void)w->driving().car_goal_sub_state(c.h, &car1);
    if (car1 != 0) c7_put(*w, c.h, all[car1 - 1].fine_col, all[car1 - 1].fine_row);   // the walk to the car's door is short
    int t = 0;
    for (; t < 6000 && !all[c.h].aboard; ++t) {
        w->debug_run_ticks(1);
    }
    (void)w->driving().car_goal_sub_state(c.h, &car1);
    if (!all[c.h].aboard || car1 == 0) {
        std::printf("  (skipped: the head never drove: sub-state %d, aboard %d, riding %d, car1 %u)\n",
                    w->driving().car_goal_sub_state(c.h, &car1), all[c.h].aboard ? 1 : 0,
                    w->driving().riding(c.h) ? 1 : 0, car1);
        return;
    }
    const auto s0 = w->street_look_stats().head_car_stops;
    // unarmed (and no armed staff): nothing
    all[c.h].weapon = 0;
    for (Entity& m : all)
        if (m.kind == EntityKind::Person && m.head_index1 == static_cast<std::uint32_t>(c.h) + 1) m.weapon = 0;
    w->person_message(c.h, c.a, 4);
    EXPECT_EQ(w->street_look_stats().head_car_stops, s0);
    // held: nothing
    all[c.h].weapon = 9;
    all[c.h].arrested = true;
    w->person_message(c.h, c.a, 3);
    EXPECT_EQ(w->street_look_stats().head_car_stops, s0);
    all[c.h].arrested = false;
    // armed, free: the car pulls in (code 3 and code 4 alike)
    w->person_message(c.h, c.a, 3);
    EXPECT_EQ(w->street_look_stats().head_car_stops, s0 + 1);
    w->person_message(c.h, c.a, 4);
    EXPECT_EQ(w->street_look_stats().head_car_stops, s0 + 2);
    // any other code: nothing
    w->person_message(c.h, c.a, 0);
    EXPECT_EQ(w->street_look_stats().head_car_stops, s0 + 2);
}

// 0x630F30 0x702B40 L162: a spy with a goal on his stack runs the base executor, so his slot
// is posted to and played on the 16th step (the officials are static: no goal, no slot).
GOC_TEST(carry_10_a_spy_walking_plays_his_posted_slot_on_the_16th_step) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    std::size_t spy = SIZE_MAX;
    for (int t = 0; t < 600 && spy == SIZE_MAX; ++t) {
        w->debug_run_ticks(1);
        for (const auto& sp : w->spy_patrol().spies())
            if (sp.entity_index < all.size() && all[sp.entity_index].alive && all[sp.entity_index].on_map() &&
                (sp.phase == 1 || (sp.phase == 2 && sp.wait > 40))) {
                spy = sp.entity_index;
                break;
            }
    }
    if (spy == SIZE_MAX) {
        int n36 = 0;
        for (const Entity& e : all) if (e.kind == EntityKind::Person && e.raw_tag == 36) ++n36;
        std::printf("  (skipped: no walking spy; %d tag-36 persons)\n", n36);
        for (const Entity& e : all)
            if (e.kind == EntityKind::Person && e.raw_tag == 36)
                std::printf("    spy id %u alive %d on_map %d at %d,%d\n", e.id, e.alive ? 1 : 0, e.on_map() ? 1 : 0, e.fine_col, e.fine_row);
        return;
    }
    c7_put(*w, c.a, all[spy].fine_col + 1, all[spy].fine_row);
    w->debug_police_broadcast(c.a, 3, 3, 0xA, false);
    EXPECT_EQ(w->debug_mail_count(spy), 1u);
    const auto played0 = w->police_look_stats().mail_played;
    for (int t = 0; t < 40 && w->debug_mail_count(spy) != 0; ++t) w->debug_run_ticks(1);
    EXPECT_EQ(w->debug_mail_count(spy), 0u);
    EXPECT(w->police_look_stats().mail_played > played0);
}

// 3.B: the look cadence reads the saved +0x44 byte itself (retail 0x5A3440 saves it); a save
// round trip keeps it (no per-id phase is added or lost).
GOC_TEST(carry_10_the_look_byte_round_trips_with_no_phase) {
    if (!c7_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c7_world();
    EXPECT(w.has_value());
    if (!w) return;
    const C7Cast c = c7_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = c7_all(*w);
    all[c.v].look_tick = 0x5B;
    all[c.h].look_tick = 0x11;
    const fs::path f = fs::temp_directory_path() / "carry10_look.goc";
    EXPECT(goc::core::save_world_state(*w, "carry10", f.string()));
    auto w2 = c7_world();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "carry10", f.string()));
    EXPECT_EQ(static_cast<int>(c7_all(*w2)[c.v].look_tick), 0x5B);
    EXPECT_EQ(static_cast<int>(c7_all(*w2)[c.h].look_tick), 0x11);
    std::error_code ec;
    fs::remove(f, ec);
}
