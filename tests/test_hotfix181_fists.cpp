// (1.9): who loses a fistfight walks home and is out for the week, with "Fix original bugs" only. Scene1 with
// the real fight tables; every fight starts at full strength, as a player's Assault does.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/entity/crew_list.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using namespace goc::core;

namespace {

const goc::game::AppAssets& assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> fight_world(bool fixes, bool start = true) {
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
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.set_fix_original_bugs(fixes);
    w.scheduler().set_speed_level(0);
    if (start) w.advance(w.scheduler().tick_seconds());
    return w;
}

void tick(World& w) { w.advance(w.scheduler().tick_seconds()); }
std::vector<Entity>& people(World& w) { return w.entities_mutable().all_mutable(); }

// An employed man: section 15 has a class 28 of each gang on no list of it, and 0x663EF0 never updates him.
std::size_t pick(World& w, int gang, int skip, bool leader) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == EntityKind::Person && e.alive && !e.arrested && e.gang == gang && e.on_map() && e.beaten_week == 0 &&
            (leader ? e.raw_tag == 28 : e.raw_tag == 29) && !e.no_employer && e.source_section != 15 && skip-- == 0)
            return i;
    }
    return all.size();
}

// Two men on open street, `a` beside `t`, a good walk from t's headquarters.
bool stage(World& w, std::size_t a, std::size_t t) {
    auto& all = people(w);
    const CityGrid& g = *w.grid();
    const auto free = [&](int c, int r) {
        const Cell* x = c >= 0 && r >= 0 ? g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r)) : nullptr;
        return x && x->type == 0 && w.movement().quad_walkable(c, r, 48, 48);
    };
    const GangDef& home = w.gangs()[static_cast<std::size_t>(all[t].gang)];
    for (int d = 20; d < 60; ++d)
        for (const int s : {1, -1}) {
            const int c = home.hq_col + s * d, r = home.hq_row + s * 10;
            if (!free(c, r) || !free(c + 1, r)) continue;
            for (const auto& [who, col] : {std::pair{a, c}, std::pair{t, c + 1}}) {
                Entity& e = all[who];
                e.fine_col = static_cast<std::uint16_t>(col);
                e.fine_row = static_cast<std::uint16_t>(r);
                e.sub_x = e.sub_y = 48;
            }
            return true;
        }
    return false;
}

void free_hands(World& w, std::size_t i) {
    w.orders().leave_squads(i, w.entities_mutable());
    w.orders().clear(i);
    w.movement().cancel_goto(i);
    Entity& e = people(w)[i];
    e.weapon = 0;
    e.squad.clear();
}

Order job_for(const Entity& e) {
    Order job;
    job.kind = OrderKind::GoTo;
    job.flags |= kOrderReport | kOrderAggressive;
    job.dest_col = static_cast<std::uint16_t>(e.fine_col > 100 ? e.fine_col - 60 : e.fine_col + 60);
    job.dest_row = e.fine_row;
    job.serial = 7100;
    return job;
}

void assault(World& w, std::size_t a, std::size_t t) {
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = w.entities().all()[t].id;
    w.orders().set_order(a, o);
}

int last_outcome(const World& w, std::size_t i, int before) {
    for (const auto& b : w.orders().bouts())
        if (b.self == i) return bout_word::outcome(b.word);
    return before;
}
bool in_bout(const World& w, std::size_t i) {
    return std::any_of(w.orders().bouts().begin(), w.orders().bouts().end(), [&](const auto& b) { return b.self == i; });
}
const Order* order_of(const World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}
int from_home(const World& w, std::size_t i) {
    const Entity& e = w.entities().all()[i];
    const GangDef& g = w.gangs()[static_cast<std::size_t>(e.gang)];
    return std::max(std::abs(e.fine_col - g.hq_col), std::abs(e.fine_row - g.hq_row));
}

struct Tally {
    int fights = 0, beaten = 0, home = 0, kept = 0, attackers = 0, attackers_home = 0, knees = 0, both = 0;
};

// One fight after the other until `want` targets have lost theirs (24 fights at the most).
Tally fights(bool fixes, bool leaders, int want) {
    Tally n;
    auto w = fight_world(fixes);
    if (!w) return n;
    for (int k = 0; k < 24 && n.beaten < want; ++k) {
        const std::size_t a = pick(*w, 0, k % 5, false), t = pick(*w, 1 + k % 3, k / 6, leaders);
        const std::size_t size = w->entities().size();
        if (a >= size || t >= size) continue;
        auto& all = people(*w);
        for (const std::size_t i : {a, t}) {
            free_hands(*w, i);
            if (!leaders || i == a) all[i].head_index1 = 0;   // a leader keeps his gang: 0x663EF0 updates nobody
        }                                                     // who is on no list of it, beaten or not
        for (Entity& e : all)
            if (e.head_index1 == t + 1) e.head_index1 = 0;   // he is out alone
        if (!stage(*w, a, t)) continue;
        const Order job = job_for(all[t]);
        w->orders().set_order(t, job);
        assault(*w, a, t);
        int oa = 0, ot = 0;
        bool fought = false;
        for (int i = 0; i < 2500; ++i) {
            tick(*w);
            const bool in = in_bout(*w, a) || in_bout(*w, t);
            fought = fought || in;
            oa = last_outcome(*w, a, oa);
            ot = last_outcome(*w, t, ot);
            if (fought && !in) break;
        }
        if (!fought) continue;
        for (int i = 0; i < 12; ++i) tick(*w);
        ++n.fights;
        n.knees += (oa == 1) + (ot == 1);
        n.both += oa != 0 && ot != 0;
        const Order* o = order_of(*w, t);
        if (ot != 0) {
            ++n.beaten;
            n.home += o && o->kind == OrderKind::ReturnToBase;
            n.kept += o && o->kind == OrderKind::GoTo && o->dest_col == job.dest_col;
        }
        if (oa != 0) {
            ++n.attackers;
            o = order_of(*w, a);
            n.attackers_home += o && o->kind == OrderKind::ReturnToBase;
        }
        o = order_of(*w, t);
        std::printf("  #%d attacker %d, target %d (class %d / %d, man %zu): mark %d, order %d, stop %d\n", k, oa, ot, all[t].raw_tag,
                    all[t].type_index, t, all[t].beaten_week, o ? static_cast<int>(o->kind) : -1, w->orders().lead_stop(t));
        for (const std::size_t i : {a, t}) free_hands(*w, i);
    }
    std::printf("  option %s, %s: %d fights, target beaten %d (home %d, kept his job %d), attacker beaten %d (home %d); on his "
                "knees %d, both %d\n", fixes ? "on" : "off", leaders ? "leaders" : "hoods", n.fights, n.beaten, n.home, n.kept,
                n.attackers, n.attackers_home, n.knees, n.both);
    return n;
}

#define NEED_GAME() \
    do { \
        std::error_code ec; \
        if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec)) { std::printf("  (skipped: no install)\n"); return; } \
    } while (0)

}  // namespace

GOC_TEST(ob71_with_the_option_a_beaten_hood_goes_home) {
    NEED_GAME();
    const Tally n = fights(true, false, 3);
    EXPECT_EQ(n.beaten, 3);
    EXPECT_EQ(n.home, n.beaten);
    EXPECT_EQ(n.attackers_home, n.attackers);
}
GOC_TEST(ob71_with_the_option_a_beaten_leader_goes_home) {
    NEED_GAME();
    const Tally n = fights(true, true, 3);
    EXPECT_EQ(n.beaten, 3);
    EXPECT_EQ(n.home, n.beaten);
}
GOC_TEST(ob71_without_the_option_he_goes_on_as_in_1998) {
    NEED_GAME();
    const Tally n = fights(false, false, 3);
    EXPECT_EQ(n.beaten, 3);
    EXPECT_EQ(n.home, 0);
    EXPECT_EQ(n.kept, n.beaten);
    EXPECT_EQ(n.attackers_home, 0);
}

// The manual, p. 80: he ignores what his lieutenant asks of him, "they will still be able to perform Street Orders".
// The mark is in the save, and the new week takes it away.
GOC_TEST(ob71_out_for_the_week_but_not_for_the_street) {
    NEED_GAME();
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = pick(*w, 0, 0, false), t = pick(*w, 1, 0, false);
    EXPECT(a < w->entities().size() && t < w->entities().size());
    if (a >= w->entities().size() || t >= w->entities().size()) return;
    for (const std::size_t i : {a, t}) {
        free_hands(*w, i);
        people(*w)[i].head_index1 = 0;
    }
    EXPECT(stage(*w, a, t));
    const Order booked = job_for(people(*w)[t]);
    Order street = booked;
    street.flags |= kOrderCopy80;   // as SimCommands gives it from the street
    const auto doing = [&](World& x, const Order& o) {
        const Order* c = order_of(x, t);
        return c && c->kind == o.kind && c->dest_col == o.dest_col && c->dest_row == o.dest_row;
    };
    const auto give = [&](World& x, const Order& o) {
        x.orders().set_order(t, o);
        for (int i = 0; i < 20; ++i) tick(x);
        return doing(x, o);
    };
    EXPECT(give(*w, booked));
    w->orders().note_beaten(t);
    for (int i = 0; i < 20; ++i) tick(*w);
    EXPECT(!doing(*w, booked));
    EXPECT(order_of(*w, t) && order_of(*w, t)->kind == OrderKind::ReturnToBase);
    EXPECT_EQ(static_cast<int>(people(*w)[t].beaten_week), static_cast<int>(Entity::kBeatenOut));
    EXPECT(!give(*w, booked));
    EXPECT(give(*w, street));

    const auto path = (fs::temp_directory_path() / "goc_ob71_beaten.sav").string();
    EXPECT(save_world_state(*w, "Scene1", path));
    auto second = fight_world(true, false);
    EXPECT(second.has_value());
    if (!second) return;
    World& back = *second;
    EXPECT(load_world_state(back, "Scene1", path));
    EXPECT_EQ(back.entities().size(), w->entities().size());
    std::size_t marked = 0, same = 0;
    for (std::size_t i = 0; i < std::min(back.entities().size(), w->entities().size()); ++i) {
        const Entity &x = back.entities().all()[i], &y = w->entities().all()[i];
        marked += x.beaten_week != 0;
        same += x.beaten_week == y.beaten_week && x.beaten == y.beaten;
    }
    EXPECT_EQ(marked, std::size_t{1});
    EXPECT_EQ(same, w->entities().size());
    std::error_code ec;
    fs::remove(path, ec);

    const auto week = w->week();
    w->scheduler().set_speed_level(4);
    int steps = 0;
    for (; steps < 20000 && w->week() == week; ++steps) {
        if (w->planning()) w->begin_working_week();
        w->advance(0.25);
    }
    std::printf("  week %u -> %u after %d steps\n", week, w->week(), steps);
    EXPECT_EQ(w->week(), week + 1);
    EXPECT_EQ(static_cast<int>(people(*w)[t].beaten_week), 0);
}

// A crew on a job: one of its men is beaten and walks home alone, the others go on without him. Is its leader beaten,
// the crew goes home with him (0x4E0AB0 puts the guns of his whole +0x114 away with his).
GOC_TEST(ob71_a_crew_goes_on_without_its_beaten_man_and_home_with_its_leader) {
    NEED_GAME();
    for (const bool leader_falls : {false, true}) {
        auto w = fight_world(true);
        EXPECT(w.has_value());
        if (!w) return;
        const std::size_t n = w->entities().size();
        const std::size_t head = pick(*w, 1, 0, true), m = pick(*w, 1, 0, false), m2 = pick(*w, 1, 1, false);
        EXPECT(head < n && m < n && m2 < n);
        if (head >= n || m >= n || m2 >= n) return;
        for (const std::size_t i : {head, m, m2}) free_hands(*w, i);
        for (Entity& e : people(*w))
            if (e.head_index1 == head + 1) e.head_index1 = 0;
        EXPECT(stage(*w, m, head));
        auto& all = people(*w);
        for (const std::size_t i : {m, m2}) {
            all[i].fine_col = all[head].fine_col, all[i].fine_row = all[head].fine_row;
            all[i].weapon = 9;
            all[i].head_index1 = 0;
            link_head(all, i, static_cast<std::uint32_t>(head) + 1);
        }
        const Order job = job_for(all[head]);
        w->orders().set_order(head, job);
        w->orders().form_squad(head, {static_cast<std::uint32_t>(m) + 1, static_cast<std::uint32_t>(m2) + 1}, w->entities_mutable());
        EXPECT_EQ(all[head].squad.size(), std::size_t{2});
        for (int i = 0; i < 40; ++i) tick(*w);
        EXPECT_EQ(all[m].squad_leader1, static_cast<std::uint32_t>(head) + 1);

        const std::size_t down = leader_falls ? head : m;
        const int before = from_home(*w, down), before2 = from_home(*w, m2);
        w->orders().note_beaten(down);
        for (int i = 0; i < 20; ++i) tick(*w);
        const Order* dn = order_of(*w, down);
        const Order* hd = order_of(*w, head);
        EXPECT(dn && dn->kind == OrderKind::ReturnToBase);
        EXPECT_EQ(static_cast<int>(all[down].beaten_week), static_cast<int>(Entity::kBeatenOut));
        EXPECT_EQ(static_cast<int>(all[m2].beaten_week), 0);
        if (leader_falls) {
            EXPECT_EQ(static_cast<int>(all[m].weapon) + all[m2].weapon, 0);
        } else {
            EXPECT(hd && hd->kind == OrderKind::GoTo && hd->dest_col == job.dest_col);
            EXPECT_EQ(all[m].squad_leader1, 0u);
            EXPECT_EQ(all[m].head_index1, 0u);
            EXPECT(all[head].squad == std::vector<std::uint32_t>{static_cast<std::uint32_t>(m2) + 1});
            EXPECT_EQ(static_cast<int>(all[m2].weapon), 9);
        }
        for (int i = 0; i < 900; ++i) tick(*w);
        std::printf("  %s beaten: he is %d -> %d from home, the other man %d -> %d\n", leader_falls ? "leader" : "crew man", before,
                    from_home(*w, down), before2, from_home(*w, m2));
        EXPECT(from_home(*w, down) < before);
        if (leader_falls) EXPECT(from_home(*w, m2) < before2);
    }
}
