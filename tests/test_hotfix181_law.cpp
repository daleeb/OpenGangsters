// The players' reports of 1.8 about the law: the mayor's and the police chief's feelings on the map, bribes, trials.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/block_overlays.h"
#include "core/sim/world.h"
#include "data/xtx/combat_tables.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
using goc::core::Cell;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

// A scenario with every table of the real game: a bare World has no police squads, and its mayor holds no opinion.
struct Scene {
    rev3::BookRig rig{"h181_law"};
    bool ok = false;
    explicit Scene(const std::string& name) : ok(rig.assets_ok && rig.session->load_scene(name)) { if (ok) play(); }
    explicit operator bool() const { return ok; }
    World* operator->() { return &rig.world; }
    World& operator*() { return rig.world; }
    void play() {
        if (rig.world.planning()) rig.world.begin_working_week();
        rig.world.scheduler().set_speed_level(4);
        rig.world.advance(0.25);
    }
};

std::size_t human_of(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

int res(int h, int f) { return (h - f + 256) >> 1; }

const Cell& master(const World& w, int col, int row) {
    const Cell* c = w.grid()->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c->master_col != 0xFFFF ? *w.grid()->at(c->master_col, c->master_row) : *c;
}
}  // namespace

// The hostility view of City Hall and the police headquarters (see block_overlays.h). Off: as in 1998.
GOC_TEST(ob72_city_hall_and_the_police_headquarters_show_what_they_think) {
    Scene w("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = static_cast<int>(human_of(*w));
    const auto gi = static_cast<std::size_t>(g);
    const auto& ents = w->entities().all();
    const auto hall = w->official_post(World::kOfficialMayor), hq = w->official_post(World::kOfficialPoliceChief);
    EXPECT(hall.col >= 0 && hq.col >= 0);
    if (hall.col < 0 || hq.col < 0) return;
    const Cell& a = master(*w, hall.col, hall.row);
    const Cell& b = master(*w, hq.col, hq.row);
    std::printf("  city hall type %d kind %d occupied %d known %d, police type %d kind %d occupied %d known %d\n", a.type, a.civic_kind,
                a.occupied, a.known_to(g), b.type, b.civic_kind, b.occupied, b.known_to(g));
    std::printf("  mayor %d/%d chief %d/%d\n", w->mayor_sentiment().hostility[gi], w->mayor_sentiment().counter[gi],
                w->police_chief().a[gi], w->police_chief().b[gi]);
    using goc::present::RooftopView;
    const auto shown = [&](const Cell& c) {
        const goc::core::CivicMoods m = w->civic_moods();
        return RooftopView::hostility(c, g, &ents, &w->gangs(), &m);
    };
    w->set_fix_original_bugs(false);
    const int a0 = shown(a), b0 = shown(b);
    w->mayor_sentiment().hostility[gi] = 250;
    w->mayor_sentiment().counter[gi] = 20;
    w->police_chief().a[gi] = 200;
    w->police_chief().b[gi] = 60;
    std::printf("  off: %d %d, then %d %d\n", a0, b0, shown(a), shown(b));
    EXPECT_EQ(shown(a), a0);
    EXPECT_EQ(shown(b), b0);
    w->set_fix_original_bugs(true);
    EXPECT_EQ(shown(a), res(250, 20));
    EXPECT_EQ(shown(b), res(200, 60));
    w->police_chief().a[gi] = 10;
    EXPECT_EQ(shown(b), res(10, 60));
    // The plan view's block value takes the same.
    const std::size_t blk = static_cast<std::size_t>(b.fine_row / 5u) * w->grid()->width() + b.fine_col / 5u;
    const goc::core::CivicMoods m = w->civic_moods();
    const int with = goc::core::block_hostility_value(*w->grid(), blk, g, &ents, &w->gangs(), &m);
    w->police_chief().a[gi] = 255;
    const goc::core::CivicMoods m2 = w->civic_moods();
    const int more = goc::core::block_hostility_value(*w->grid(), blk, g, &ents, &w->gangs(), &m2);
    std::printf("  block %d -> %d\n", with, more);
    if (b.known_to(g)) EXPECT(more > with);
}

// What it takes to bribe them, city by city (0x75F940: resistance <= the lawyer's intelligence + 48).
GOC_TEST(h181_how_hard_the_mayor_and_the_chief_are_to_bribe) {
    for (int n = 1; n <= 10; ++n) {
        Scene w("Scene" + std::to_string(n));
        if (!w) continue;
        const std::size_t g = human_of(*w);
        const std::uint32_t l1 = g < w->gangs().size() ? w->gangs()[g].attorney_index1 : 0;
        const auto& all = w->entities().all();
        std::map<int, int> lawyers;
        int lo = 999, hi = -1, cnt = 0;
        for (const Entity& e : all)
            if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 27) {
                lo = std::min<int>(lo, e.intelligence);
                hi = std::max<int>(hi, e.intelligence);
                ++cnt;
            }
        std::printf("  Scene%d: mayor %d chief %d, our lawyer %d, all %d lawyers %d..%d\n", n,
                    res(w->mayor_sentiment().hostility[g], w->mayor_sentiment().counter[g]), w->police_chief().res(static_cast<int>(g)),
                    l1 ? static_cast<int>(all[l1 - 1].intelligence) : -1, cnt, lo, hi);
    }
}

// A bribe from the order to the answer: a clever lawyer gets through to the mayor and the chief, a dull one does not.
GOC_TEST(h181_the_mayor_and_the_chief_can_be_bribed) {
    for (const auto who : {World::BribeTarget::Mayor, World::BribeTarget::Chief})
        for (const bool clever : {true, false}) {
            Scene w("Scene1");
            if (!w) { std::printf("  (skipped: no install)\n"); return; }
            const std::size_t g = human_of(*w);
            const std::uint32_t l1 = w->gangs()[g].attorney_index1;
            EXPECT(l1 != 0);
            if (l1 == 0) return;
            w->debug_set_gang_cash(g, 1000000);
            auto& all = w->entities_mutable().all_mutable();
            const bool mayor = who == World::BribeTarget::Mayor;
            auto& h = mayor ? w->mayor_sentiment().hostility[g] : w->police_chief().a[g];
            const int f = mayor ? w->mayor_sentiment().counter[g] : w->police_chief().b[g];
            const int need = res(h, f) - 48;
            EXPECT(need > 0 && need <= 255);
            all[l1 - 1].intelligence = static_cast<std::uint8_t>(clever ? need : need - 1);
            const int h0 = h;
            const auto cash0 = w->gangs()[g].cash;
            const int quote = w->bribe_official_quote(g, who);
            EXPECT(w->bribe_official(g, who));
            const auto busy = [&] {
                const auto* q = w->orders().queue(l1 - 1);
                return q && q->current() && q->current()->kind == goc::core::OrderKind::BribeOfficial;
            };
            EXPECT(busy());
            int t = 0, at = -1;
            const std::uint32_t wk = w->week();
            const auto bribed = [&] {
                return (w->official_person(mayor ? World::kOfficialMayor : World::kOfficialPoliceChief).bribed & (1u << g)) != 0;
            };
            for (; t < 30000 && w->week() == wk && busy() && at < 0; ++t) {
                w.play();
                if (bribed() || h != h0) at = t;
            }
            std::printf("  %s, lawyer %d of %d: answer at step %d of %d; bribed %d, hostility %d -> %d, paid %lld (quote %d), week %u\n",
                        mayor ? "mayor" : "chief", all[l1 - 1].intelligence, need, at, t, bribed(), h0, h,
                        static_cast<long long>(cash0 - w->gangs()[g].cash), quote, w->week());
            EXPECT_EQ(bribed(), clever);
            EXPECT(at >= 0);
        }
}

// Experiment: what becomes of the arrested, over some weeks of ordinary play by the computer's gangs.
GOC_TEST(h181_trials_over_a_season) {
    const auto env = [](const char* name) -> std::string {
#ifdef _MSC_VER
        char buf[64] = {};
        std::size_t n = 0;
        return getenv_s(&n, buf, sizeof(buf), name) == 0 && n != 0 ? std::string(buf) : std::string();
#else
        const char* v = std::getenv(name);
        return v ? v : "";
#endif
    };
    const std::string weeks_s = env("GOC_H181_WEEKS"), scene_s = env("GOC_H181_SCENE");
    if (weeks_s.empty()) { goctest::skip("  (a long run: set GOC_H181_WEEKS)"); return; }
    Scene w(scene_s.empty() ? std::string("Scene1") : scene_s);
    if (!w) return;
    w->set_fix_original_bugs(!env("GOC_H181_FIX").empty());
    const int weeks = std::atoi(weeks_s.c_str());
    std::map<std::uint32_t, int> best;
    std::map<std::size_t, int> held_since, marks;
    std::map<std::string, int> ends;
    int arrests = 0, seated = 0;
    // GOC_H181_MURDERS: that many of the gangs' hoods each kill in front of somebody who dislikes them.
    const std::string murders_s = env("GOC_H181_MURDERS");
    int staged = 0, seen = 0;
    if (!murders_s.empty()) {
        goc::core::DefaultRng rng(181);
        auto& all = w->entities_mutable().all_mutable();
        for (Entity& e : all)   // a city that dislikes them, as later in a game: at its start hardly a soul would speak
            if (e.kind == EntityKind::Person && e.raw_tag == 16)
                for (std::size_t g = 0; g < 4; ++g) e.attitude_hostility[g] = 180, e.attitude_fear[g] = 60;
        std::size_t by = 0, corner = 0;   // whoever stands in the street lends his place
        for (; corner < all.size(); ++corner) {
            const Entity& z = all[corner];
            const Cell* x = z.kind == EntityKind::Person && z.on_map() ? w->grid()->at(z.fine_col, z.fine_row) : nullptr;
            if (x && x->type == 0) break;
        }
        for (std::size_t i = 0; i < all.size() && staged < std::atoi(murders_s.c_str()); ++i) {
            Entity& m = all[i];
            if (m.kind != EntityKind::Person || !m.alive || m.raw_tag != 29 || m.gang < 0 || m.gang > 3 || !m.on_map()) continue;
            const auto g = static_cast<std::size_t>(m.gang);
            // Three citizens who would speak, on the street with him for the moment of the deed.
            std::vector<std::pair<std::size_t, Entity>> by3;
            for (; by < all.size() && by3.size() < 3; ++by) {
                const Entity& z = all[by];
                if (z.kind != EntityKind::Person || !z.alive || z.raw_tag != 16 || !z.on_map() ||
                    z.attitude_hostility[g] <= z.attitude_fear[g] + 64) continue;
                by3.emplace_back(by, z);
            }
            if (by3.size() < 3 || corner == all.size()) break;
            const Entity at = all[corner];
            const Entity was = m;
            const auto put = [](Entity& who, const Entity& where) {
                who.fine_col = where.fine_col, who.fine_row = where.fine_row, who.sub_x = where.sub_x, who.sub_y = where.sub_y;
            };
            put(m, at);
            for (const auto& [k, z] : by3) put(all[k], at);
            const std::uint32_t serial = w->justice().file_crime(26, w->entities_mutable(), i, 0, m.fine_col, m.fine_row, w->grid(), rng);
            put(m, was);
            for (const auto& [k, z] : by3) put(all[k], z);
            for (const CrimeEvent& c : w->justice().crimes())
                if (c.serial == serial) seen += static_cast<int>(c.witnesses.size());
            ++staged;
        }
        std::printf("  %d murders filed, %d witnesses\n", staged, seen);
    }
    std::map<std::uint32_t, int> solved;
    const auto tell = [&](const char* what, std::size_t i, int step) {
        const Entity& e = w->entities().all()[i];
        std::printf("  week %u step %d: #%zu (class %d, gang %d) %s, wanted %d arrested %d custody %d at (%d,%d), cases", w->week(), step,
                    i + 1, e.raw_tag, e.gang, what, e.wanted, e.arrested, e.custody, e.fine_col, e.fine_row);
        for (const CrimeEvent& c : w->justice().crimes())
            if (std::find(c.suspects.begin(), c.suspects.end(), static_cast<std::uint32_t>(i + 1)) != c.suspects.end())
                std::printf(" %u(kind %d, state %d)", c.serial, c.order_type, static_cast<int>(c.state));
        std::printf("\n");
    };
    for (int k = 0; k < weeks; ++k) {
        const std::uint32_t wk = w->week();
        for (int t = 0; t < 30000 && w->week() == wk; ++t) {
            w.play();
            const auto& all = w->entities().all();
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (e.kind != EntityKind::Person || e.raw_tag < 26) continue;
                const bool in = e.custody || e.arrested;
                const auto it = held_since.find(i);
                const int now = (e.wanted ? 1 : 0) | (e.arrested ? 2 : 0) | (e.custody ? 4 : 0);
                if (it != held_since.end() && marks[i] != now) tell("has other marks", i, t);
                if (in || it != held_since.end()) marks[i] = now;
                if (in && e.alive && !e.convicted && it == held_since.end()) {
                    held_since[i] = k, ++arrests;
                    tell("is held", i, t);
                }
                if (it != held_since.end() && (!in || !e.alive || e.convicted)) {
                    ++ends[e.convicted ? "convicted" : !e.alive ? "dead or gone" : "free again"];
                    tell(e.convicted ? "is convicted" : !e.alive ? "is dead or gone" : "is free", i, t);
                    held_since.erase(it);
                }
            }
        }
        std::map<int, int> states;
        int inv = 0;
        for (const CrimeEvent& c : w->justice().crimes()) {
            ++states[static_cast<int>(c.state)];
            inv += c.investigator_index1 != 0;
            auto& b = best[c.serial];
            if (c.state == CrimeState::InCourt && b != 5) { ++seated; b = 5; }
            if (c.state == CrimeState::Solved || c.state == CrimeState::InCourt) solved[c.serial] = 1;
        }
        std::printf("  week %u: arrests so far %d, held now %zu, crimes P%d I%d D%d S%d C%d, with investigator %d, solved so far %zu, to court so far %d, mayor", w->week(),
                    arrests, held_since.size(), states[1], states[2], states[3], states[4], states[5], inv, solved.size(), seated);
        for (std::size_t g = 0; g < 4; ++g) std::printf(" %d", w->mayor_sentiment().hostility[g]);
        std::printf(" chief");
        for (std::size_t g = 0; g < 4; ++g) std::printf(" %d", w->police_chief().a[g]);
        std::printf("\n");
    }
    for (const auto& [k, n] : ends) std::printf("  %s: %d\n", k.c_str(), n);
    if (staged >= 30 && weeks >= 5) {   // 1998: no case is ever solved, so nobody stands trial for these
        const bool fixed = !env("GOC_H181_FIX").empty();
        EXPECT_EQ(!solved.empty(), fixed);
        EXPECT_EQ(seated > 0, fixed);
    }
}

// Only who dislikes the gang (hostility - fear > 64, 0x4DBD10) becomes a witness, and the same dislike has the
// squad strike him off a week later (0x7430D0). With the option it strikes off the one who is afraid instead.
GOC_TEST(ob74_a_witness_who_will_talk_keeps_the_case) {
    std::error_code ec;
    const auto data = std::filesystem::path(GOC_GAME_ROOT) / "Data";
    if (!std::filesystem::is_directory(data, ec)) { std::printf("  (skipped: no install)\n"); return; }
    const auto table = goc::data::CrimeTable::load_from_dir(data.string());
    EXPECT(table.has_value());
    if (!table) return;
    for (const bool fix : {false, true})
        for (const bool afraid : {false, true}) {
            goc::core::EntityStore ents;
            const auto person = [&](int tag, int gang) {
                Entity e;
                e.id = 0x4900u + static_cast<std::uint32_t>(ents.size());
                e.kind = EntityKind::Person;
                e.raw_tag = static_cast<std::uint8_t>(tag);
                e.gang = gang;
                e.alive = true;
                e.loyalty = 250;
                e.fine_col = e.fine_row = 40;
                ents.add(e);
                return static_cast<std::uint32_t>(ents.size());   // index + 1
            };
            const std::uint32_t crook = person(29, 0), squad = person(18, -1);
            ents.all_mutable()[squad - 1].police_stats[0] = 100;
            goc::core::JusticeSystem js;
            js.set_fix_original_bugs(fix);
            js.rig_juror_pool(12);
            js.set_crime_table(&*table);
            CrimeEvent c;
            c.serial = 7;
            c.order_type = 26;
            c.gang = 0;
            c.col = c.row = 40;
            c.grace = 5;
            c.suspects.push_back(crook);
            for (int k = 0; k < 4; ++k) {
                const std::uint32_t w1 = person(16, -1);
                ents.all_mutable()[w1 - 1].attitude_hostility[0] = afraid ? 50 : 200;
                ents.all_mutable()[w1 - 1].attitude_fear[0] = afraid ? 200 : 50;
                c.witnesses.push_back(w1);
            }
            c.suspicion = 244;   // a murder's 100, and a quarter more for each of the four
            js.crimes_mutable().push_back(c);
            EXPECT(js.assign_investigator(7, 100));
            js.crimes_mutable()[0].investigator_index1 = squad;
            js.set_investigation_squads({{squad, 7}});
            goc::core::DefaultRng rng(3);
            js.weekly_tick(ents, nullptr, rng);
            const CrimeEvent& got = js.crimes()[0];
            std::printf("  option %s, witnesses %s: %zu left, value %d, state %d\n", fix ? "on" : "off", afraid ? "afraid" : "willing",
                        got.witnesses.size(), got.suspicion, static_cast<int>(got.state));
            const bool kept = fix != afraid;
            // The program passes over the man behind each one it strikes off; the correction does not.
            EXPECT_EQ(got.witnesses.size(), kept ? std::size_t{4} : std::size_t{fix ? 0u : 2u});
            EXPECT_EQ(got.state == CrimeState::Solved, kept);
            EXPECT_EQ(ents.all()[crook - 1].wanted, kept);
        }
}

// 0x4DE030 looks for a case that lists the man who threatens, not the witness, so a threatened witness still
// speaks. With the option he drops out of a case against the gang that threatens him, and of no other gang's.
GOC_TEST(ob75_a_threatened_witness_drops_out) {
    struct Try { bool fix, own; };
    for (const Try t : {Try{false, true}, Try{true, true}, Try{true, false}}) {
        Scene w("Scene1");
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->set_fix_original_bugs(t.fix);
        const int g = static_cast<int>(human_of(*w));
        auto& all = w->entities_mutable().all_mutable();
        std::size_t thug = SIZE_MAX, other = SIZE_MAX, civ = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard) continue;
            if (e.raw_tag == 29 && e.gang == g && thug == SIZE_MAX) thug = i;
            if (e.raw_tag == 29 && e.gang >= 0 && e.gang != g && other == SIZE_MAX) other = i;
            if (e.raw_tag == 16 && civ == SIZE_MAX) civ = i;
        }
        EXPECT(thug != SIZE_MAX && other != SIZE_MAX && civ != SIZE_MAX);
        if (thug == SIZE_MAX || other == SIZE_MAX || civ == SIZE_MAX) return;
        const auto one = [](std::size_t i) { return static_cast<std::uint32_t>(i) + 1; };
        all[thug].intimidation = 200;
        all[civ].attitude_hostility[static_cast<std::size_t>(g)] = 200;
        all[civ].attitude_fear[static_cast<std::size_t>(g)] = 100;
        for (int r = 1, done = 0; r <= 4 && !done; ++r)
            for (int dy = -r; dy <= r && !done; ++dy)
                for (int dx = -r; dx <= r && !done; ++dx)
                    if (w->movement().walkable(all[thug].fine_col + dx, all[thug].fine_row + dy)) {
                        all[civ].fine_col = static_cast<std::uint16_t>(all[thug].fine_col + dx);
                        all[civ].fine_row = static_cast<std::uint16_t>(all[thug].fine_row + dy);
                        done = 1;
                    }
        CrimeEvent c;
        c.serial = 9001;
        c.order_type = 26;
        c.gang = t.own ? g : all[other].gang;
        c.col = all[thug].fine_col;
        c.row = all[thug].fine_row;
        c.grace = 5;
        c.suspicion = 100;
        c.suspects.push_back(one(t.own ? thug : other));
        c.witnesses.push_back(one(civ));
        w->justice().crimes_mutable().push_back(c);
        goc::core::Order o;
        o.kind = goc::core::OrderKind::IntimidatePerson;
        o.target_index1 = one(civ);
        o.target_id = all[civ].id;
        w->orders().clear(thug);
        w->orders().assign(thug, o);
        int steps = 0;
        for (; steps < 4000 && w->orders().queue(thug)->has_current(); ++steps) w.play();
        const CrimeEvent* got = nullptr;
        for (const CrimeEvent& x : w->justice().crimes())
            if (x.serial == 9001) got = &x;
        EXPECT(got != nullptr);
        if (!got) return;
        std::printf("  option %s, %s case: %zu witnesses left, value %d, after %d steps\n", t.fix ? "on" : "off",
                    t.own ? "our" : "another gang's", got->witnesses.size(), got->suspicion, steps);
        EXPECT(steps < 4000);
        const bool gone = t.fix && t.own;
        EXPECT_EQ(got->witnesses.size(), gone ? std::size_t{0} : std::size_t{1});
        EXPECT_EQ(got->suspicion, gone ? 80 : 100);   // 0x723BB0: a fifth less
    }
}

// The end of a trial. Without a jury nobody can be tried (the roll says 3), and the program then locks up
// the lot; and of those it locks up it takes only every other one away (0x4849C0 walks a list that it shortens).
GOC_TEST(ob76_ob77_how_a_trial_ends) {
    std::error_code ec;
    const auto data = std::filesystem::path(GOC_GAME_ROOT) / "Data";
    if (!std::filesystem::is_directory(data, ec)) { std::printf("  (skipped: no install)\n"); return; }
    const auto table = goc::data::CrimeTable::load_from_dir(data.string());
    EXPECT(table.has_value());
    if (!table) return;
    for (const bool fix : {false, true})
        for (const bool jury : {false, true}) {
            goc::core::EntityStore ents;
            const auto person = [&](int tag, int gang) {
                Entity e;
                e.id = 0x4a00u + static_cast<std::uint32_t>(ents.size());
                e.kind = EntityKind::Person;
                e.raw_tag = static_cast<std::uint8_t>(tag);
                e.gang = gang;
                e.alive = true;
                e.no_employer = false;
                e.loyalty = 250;
                e.fine_col = e.fine_row = 40;
                ents.add(e);
                return static_cast<std::uint32_t>(ents.size());   // index + 1
            };
            const std::array<std::uint32_t, 3> crooks{person(29, 0), person(29, 0), person(29, 0)};
            const std::uint32_t da = person(22, -1), judge = person(21, -1);
            auto& all = ents.all_mutable();
            all[da - 1].attitude_hostility[0] = 255;
            all[da - 1].stealth = 255;
            all[crooks[0] - 1].custody = all[crooks[0] - 1].arrested = all[crooks[0] - 1].wanted = true;
            goc::core::JusticeSystem js;
            js.set_fix_original_bugs(fix);
            js.set_crime_table(&*table);
            CrimeEvent c;
            c.serial = 1;
            c.order_type = 26;
            c.state = CrimeState::InCourt;
            c.gang = 0;
            c.suspicion = 0;
            c.grace = 9;
            c.suspects.assign(crooks.begin(), crooks.end());
            c.judge_index1 = judge;
            c.attorney_index1 = da;
            // Twelve keepers who hate the gang, or twelve who are dead: a seat without its man is struck off.
            js.rig_juror_pool(jury ? 12 : 1);
            for (std::uint32_t k = 1; k <= 12; ++k) {
                const std::uint32_t seat = goc::core::JusticeSystem::kJurorRigBase + k + (jury ? 0u : 1u);
                if (jury) js.rig_juror_hostility(seat, 0, 255);
                c.jurors.push_back(seat);
            }
            js.crimes_mutable().push_back(c);
            goc::core::CourtCase cc;
            cc.state = 1;
            cc.timer = 1;
            cc.crime_serial = 1;
            js.court_cases_mutable().push_back(cc);
            std::vector<goc::core::GangDef> gangs(1);
            goc::core::DefaultRng rng(7);
            const auto first = js.weekly_tick(ents, &gangs, rng);
            EXPECT_EQ(js.court_cases().size(), std::size_t{1});
            if (js.court_cases().empty()) return;
            const int verdict = js.court_cases().front().verdict;
            int removed = 0;
            for (int k = 0; k < 4; ++k) removed += js.weekly_tick(ents, &gangs, rng).removed;
            int alive = 0, locked = 0;
            for (const std::uint32_t m : crooks) {
                alive += ents.all()[m - 1].alive;
                locked += ents.all()[m - 1].convicted || ents.all()[m - 1].custody || ents.all()[m - 1].wanted;
            }
            std::printf("  option %s, %s: verdict %d, convicted %d, acquitted %d; taken away %d, left %d, of them still held or wanted %d\n",
                        fix ? "on" : "off", jury ? "a hostile jury" : "no juror left", verdict, first.convictions,
                        first.acquittals, removed, alive, locked);
            EXPECT_EQ(verdict, jury ? 2 : 3);
            const bool free = fix && !jury;
            EXPECT_EQ(first.convictions, free ? 0 : 3);
            EXPECT_EQ(removed, free ? 0 : fix ? 3 : 2);
            EXPECT_EQ(alive, free ? 3 : fix ? 0 : 1);
            EXPECT_EQ(locked, free || fix ? 0 : 1);
        }
}

// 0x724DD0 @0x724F9A-@0x724FB3 (a dropped case is deleted) and 0x485030 @0x485202-@0x485227 (an acquittal) take
// "wanted" and "held" from every suspect, although another case may name him. His trial then ends: nobody is held.
GOC_TEST(ob78_a_man_held_for_another_case_stays_held) {
    for (const bool fix : {false, true})
        for (const bool dropped : {false, true})   // the other case is dropped, or it ends in an acquittal
            for (const CrimeState held_for : {CrimeState::InCourt, CrimeState::Investigating}) {
                goc::core::EntityStore ents;
                const auto person = [&](int tag, int gang) {
                    Entity e;
                    e.id = 0x4b00u + static_cast<std::uint32_t>(ents.size());
                    e.kind = EntityKind::Person;
                    e.raw_tag = static_cast<std::uint8_t>(tag);
                    e.gang = gang;
                    e.alive = true;
                    e.no_employer = false;
                    e.loyalty = 250;
                    e.fine_col = e.fine_row = 40;
                    ents.add(e);
                    return static_cast<std::uint32_t>(ents.size());   // index + 1
                };
                const std::uint32_t man = person(29, 0), da = person(22, -1), judge = person(21, -1);
                {
                    auto& held = ents.all_mutable()[man - 1];
                    held.custody = held.arrested = held.wanted = true;
                    ents.all_mutable()[da - 1].stealth = 0;   // a D.A. and a jury that can't convict (0x484670)
                }
                goc::core::JusticeSystem js;
                js.set_fix_original_bugs(fix);
                js.rig_juror_pool(24);
                for (std::uint32_t k = 1; k <= 24; ++k)
                    js.rig_juror_hostility(goc::core::JusticeSystem::kJurorRigBase + k, 0, 0);
                const auto add = [&](std::uint32_t serial, CrimeState state, std::uint8_t weeks) {
                    CrimeEvent c;
                    c.serial = serial;
                    c.order_type = 26;
                    c.state = state;
                    c.gang = 0;
                    c.grace = state == CrimeState::Dropped ? 0 : 9;
                    c.suspects.push_back(man);
                    c.judge_index1 = judge;
                    c.attorney_index1 = da;
                    for (std::uint32_t k = 1; k <= 12; ++k)
                        c.jurors.push_back(goc::core::JusticeSystem::kJurorRigBase + (serial - 1) * 12 + k);
                    js.crimes_mutable().push_back(c);
                    if (state != CrimeState::InCourt) return;
                    goc::core::CourtCase cc;
                    cc.state = 1;
                    cc.timer = weeks;
                    cc.crime_serial = serial;
                    js.court_cases_mutable().push_back(cc);
                };
                add(1, held_for, 3);
                add(2, dropped ? CrimeState::Dropped : CrimeState::InCourt, 1);
                std::vector<goc::core::GangDef> gangs(1);
                goc::core::DefaultRng rng(7);
                const auto out = js.weekly_tick(ents, &gangs, rng);
                if (!dropped) EXPECT_EQ(out.acquittals, 1);
                const bool keeps = fix && held_for == CrimeState::InCourt;   // a case still open does not hold him
                const Entity m = ents.all()[man - 1];
                std::printf("  option %s, %s, the other case %s: held %d, wanted %d\n", fix ? "on" : "off",
                            dropped ? "one dropped" : "acquitted of one", held_for == CrimeState::InCourt ? "in court" : "open",
                            m.custody, m.wanted);
                EXPECT_EQ(m.custody && m.arrested && m.wanted, keeps);
                EXPECT_EQ(m.custody || m.arrested, keeps);
                if (held_for != CrimeState::InCourt) continue;
                bool tried = false;   // does the other trial come to a verdict of its own?
                for (int k = 0; k < 2; ++k) {
                    js.weekly_tick(ents, &gangs, rng);
                    for (const auto& cc : js.court_cases())
                        if (cc.crime_serial == 1 && (cc.verdict == 1 || cc.verdict == 2)) tried = true;
                }
                EXPECT_EQ(tried, keeps);
            }
}
