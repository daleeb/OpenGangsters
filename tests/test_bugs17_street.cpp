// People in the street, B51, B68, B69.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/police/police_squad.h"
#include "core/rules/custom_rules.h"
#include "custom_rig.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace {
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Rule;
using goc::core::World;
using goctest::CustomRig;

constexpr const char* kSkip = "  (skipped: no install)\n";

void place(Entity& e, int c, int r) {
    e.fine_col = static_cast<std::uint16_t>(c);
    e.fine_row = static_cast<std::uint16_t>(r);
    e.sub_x = e.sub_y = 48;
}

// The first cell behind `from` others that has n street cells to its east.
bool run_of(const World& w, int n, int from, int& c0, int& r0) {
    int seen = 0;
    for (int r = 20; r < 140; ++r)
        for (int c = 20; c < 150; ++c) {
            bool ok = true;
            for (int k = 0; k < n && ok; ++k) {
                const auto* cell = w.grid()->at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                ok = cell && cell->type == 0;
            }
            if (ok && ++seen > from) {
                c0 = c;
                r0 = r;
                return true;
            }
        }
    return false;
}

bool working_city(CustomRig& rig, std::uint32_t seed, const goc::core::CustomRules* rules = nullptr) {
    if (!rig.city(seed, rules)) return false;
    rig.world.set_planning_enabled(true);
    rig.world.scheduler().set_paused(false);
    if (rig.world.planning()) rig.world.begin_working_week();
    rig.world.debug_run_ticks(40);
    return true;
}
}  // namespace

// B49: a squad whose man gets away has its order parked, not dropped (as the two other endings do), and hunts on.
GOC_TEST(b49_a_squad_goes_on_when_its_man_gets_away) {
    CustomRig rig("b49");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(working_city(rig, 1234));
    World& w = rig.world;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t h = SIZE_MAX, g = SIZE_MAX;
    std::vector<std::size_t> men;
    const auto on_foot = [&](std::size_t i) { return all[i].on_map() && !w.driving().riding(i); };
    for (int wait = 0; wait < 60 && h == SIZE_MAX; ++wait) {
        for (const auto& s : w.police_squads().squads(goc::core::SquadList::Backup)) {
            if (s.members.size() != 3 || !on_foot(s.head_index1 - 1)) continue;
            if (!std::all_of(s.members.begin(), s.members.end(), [&](std::uint32_t m) { return on_foot(m - 1); })) continue;
            h = s.head_index1 - 1;
            men.clear();
            for (const std::uint32_t m : s.members) men.push_back(m - 1);
            break;
        }
        if (h == SIZE_MAX) w.debug_run_ticks(50);
    }
    for (std::size_t i = 0; i < all.size() && g == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 && all[i].gang == 0 && all[i].on_map()) g = i;
    int c0 = 0, r0 = 0;
    EXPECT(h != SIZE_MAX && g != SIZE_MAX && run_of(w, 30, 0, c0, r0));
    if (h == SIZE_MAX || g == SIZE_MAX) return;
    w.movement().cancel_goto(h);
    place(all[h], c0, r0);
    for (const std::size_t m : men) {
        w.movement().cancel_goto(m);
        place(all[m], c0 + 1, r0);
    }
    w.orders().clear(g);
    w.movement().cancel_goto(g);
    place(all[g], c0 + 4, r0);
    w.debug_police_broadcast(g, 10, 3, 0, true);   // he fires his gun (0x5DD630 code 0)
    bool gone = false;
    int still = 0, longest = 0;
    Entity before = all[h];
    for (int t = 0; t < 1200; ++t) {
        w.debug_run_ticks(1);
        for (const std::size_t m : men) gone = gone || (all[m].action >= 6 && all[m].action <= 8 && all[g].alive);
        if (gone && all[g].fine_col < c0 + 25) place(all[g], c0 + 28, r0);
        const Entity& e = all[h];
        const bool moved = e.fine_col != before.fine_col || e.fine_row != before.fine_row || e.sub_x != before.sub_x || e.sub_y != before.sub_y;
        still = moved || !e.on_map() ? 0 : still + 1;
        longest = std::max(longest, still);
        before = e;
    }
    std::printf("  he got away %d; the leader's longest stand: %d of 1200 ticks\n", gone, longest);
    EXPECT(gone);
    EXPECT(longest < 600);
}

// B51: 0x481000 prints the seen person's name, so two sightings are two messages.
GOC_TEST(b51_a_sighting_names_the_person) {
    CustomRig rig("b51");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(working_city(rig, 1234));
    World& w = rig.world;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const int me = static_cast<int>(w.local_gang());
    std::size_t looker = SIZE_MAX;
    std::vector<std::size_t> rivals;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang == me && looker == SIZE_MAX) looker = i;
        else if (e.gang >= 0 && e.gang != me && std::none_of(rivals.begin(), rivals.end(), [&](std::size_t k) { return all[k].gang == e.gang; }))
            rivals.push_back(i);
    }
    EXPECT(looker != SIZE_MAX && rivals.size() >= 2);
    if (looker == SIZE_MAX || rivals.size() < 2) return;
    all[looker].intelligence = 255;
    for (int k = 0; k < 2; ++k) {
        int c = 0, r = 0;
        EXPECT(run_of(w, 6, k * 900, c, r));   // two places far apart
        Entity& x = all[rivals[static_cast<std::size_t>(k)]];
        x.stealth = 0;
        x.identity_known_mask = 0xFF;
        x.seen_cooldown.fill(0);
        place(all[looker], c, r);
        place(x, c + 2, r);
        w.debug_street_look_ring(looker);
        w.debug_run_ticks(2);
    }
    for (int k = 0; k < 2; ++k) {
        const std::string name = w.lawyer_person_name(static_cast<std::uint32_t>(rivals[static_cast<std::size_t>(k)]) + 1, false);
        const std::string last = name.substr(name.rfind(' ') + 1);
        int told = 0;
        for (const auto& list : w.telegram_feed().live())
            for (const auto& t : list) told += t.type == 7 && t.message.find(last) != std::string::npos;
        std::printf("  %s: %d messages\n", name.c_str(), told);
        EXPECT(!last.empty() && told > 0);
    }
}

// B68: whoever runs from a gunfight, or was in a fist fight, walks on afterwards.
GOC_TEST(b68_the_frightened_walk_on) {
    CustomRig rig("b68");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(working_city(rig, 77));
    World& w = rig.world;
    w.debug_run_ticks(900);
    const auto& all = w.entities().all();
    struct Man { std::size_t i; int group; long last; Entity at; };
    std::vector<std::size_t> walkers;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const auto* cell = e.kind == EntityKind::Person && e.raw_tag == 16 && e.on_map() ? w.grid()->at(e.fine_col, e.fine_row) : nullptr;
        if (cell && cell->type == 0 && w.movement().walk_probe(i).directed && !(w.orders().queue(i) && w.orders().queue(i)->has_current()))
            walkers.push_back(i);
    }
    const auto near = [&](std::size_t a, std::size_t b) {
        return std::abs(static_cast<int>(all[a].fine_col) - all[b].fine_col) <= 10 && std::abs(static_cast<int>(all[a].fine_row) - all[b].fine_row) <= 10;
    };
    std::vector<Man> men;
    std::vector<char> used(all.size(), 0);
    int shooters = 0, fights = 0;
    for (const std::size_t s : walkers) {   // the busiest places
        if (shooters >= 6 || used[s]) continue;
        if (std::count_if(walkers.begin(), walkers.end(), [&](std::size_t k) { return k != s && !used[k] && near(k, s); }) < 8) continue;
        ++shooters;
        used[s] = 1;
        for (const std::size_t k : walkers)
            if (!used[k] && near(k, s)) {
                used[k] = 1;
                men.push_back({k, 0, 0, all[k]});
            }
        w.debug_police_broadcast(s, 10, 3, 0, false);   // what a man in a shooting pose sends
    }
    for (const std::size_t k : walkers)
        if (!used[k] && fights < 40) {
            ++fights;
            w.debug_stage_lone_fight(k, 0);
            w.debug_fight_notify19(k);
            men.push_back({k, 1, 0, all[k]});
        }
    EXPECT(shooters > 0 && fights > 0);
    long t = 0;
    for (; t < 6000 && !w.planning(); t += 8) {
        w.debug_run_ticks(8);
        for (Man& m : men) {
            const Entity& e = all[m.i];
            if (e.fine_col != m.at.fine_col || e.fine_row != m.at.fine_row || e.sub_x != m.at.sub_x || e.sub_y != m.at.sub_y) {
                m.last = t;
                m.at = e;
            }
        }
    }
    int count[2]{}, stuck[2]{};
    for (const Man& m : men) {
        const Entity& e = all[m.i];
        const auto* cell = w.grid()->at(e.fine_col, e.fine_row);
        if (!e.alive || !e.on_map() || !cell) continue;
        ++count[m.group];
        const bool stands = cell->type == 0 && t - m.last > 1500;
        stuck[m.group] += stands;
        if (stands) {
            const auto p = w.movement().walk_probe(m.i);
            const auto* q = w.orders().queue(m.i);
            std::printf("  man %zu stands at %d,%d since tick %ld of %ld: walk %d %d %d, held %d, pinned %d, flees %u, beaten %d, action %d, order %d\n", m.i, e.fine_col,
                        e.fine_row, m.last, t, p.has_agent, p.directed, p.done, p.held, w.movement().pinned(m.i), e.flee_from1, e.beaten, e.action,
                        q && q->has_current() ? static_cast<int>(q->current()->kind) : -1);
            for (std::size_t k = 0; k < all.size(); ++k) {
                const auto c = w.civilians().probe(k);
                if (c.entity != m.i) continue;
                std::printf("    errand: code %d, stop %d, walking %d, act %d stage %d (%d %d), detour %zu %zu, onlook %d, frame %d, set %d, kind of stop %d\n", c.code, c.stop,
                            c.walking, c.act_kind, c.act_stage, c.act_t9, c.act_t10, c.act_out, c.act_back, c.onlook, e.frame, e.anim_set, c.stop12);
                break;
            }
        }
    }
    std::printf("  near a gunfight %d, still standing %d; from a fist fight %d, still standing %d\n", count[0], stuck[0], count[1], stuck[1]);
    EXPECT(stuck[0] * 20 <= count[0]);   // an act in the street may take one of them a while
    EXPECT(stuck[1] * 20 <= count[1]);
}

// GitHub issue 12: who has a ring under his feet (0x5C8F80, the arm of the kinds 26 to 31). A man of another gang has one
// in its colour while one of the player's men sees him, however well he is known; a hood without a gang has the white one.
GOC_TEST(g12_a_ring_is_for_a_man_somebody_sees) {
    CustomRig rig("g12ring");
    if (!rig.ok || !rig.city(1234)) { std::printf(kSkip); return; }
    World& w = rig.world;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const auto me = static_cast<std::size_t>(w.local_gang());
    EXPECT(rig.session->view != nullptr);
    if (!rig.session->view) return;
    auto& view = *rig.session->view;
    view.set_local_gang(static_cast<int>(me));
    view.set_gang_rows(goc::game::gang_rows(w));
    int c = 0, r = 0;
    EXPECT(run_of(w, 6, 0, c, r));
    const auto picture = [&] {
        goc::present::Camera cam;
        float x = 0, y = 0;
        goc::present::IsoView::cell_centre_view(c + 2, r, x, y);
        cam.set_focus(std::floor(x), std::floor(y));
        goc::present::Framebuffer fb;
        fb.w = fb.h = 256;
        fb.px.assign(256u * 256u, goc::assets::Rgba{0, 0, 0, 255});
        view.render(fb, cam);
        return fb.px;
    };
    for (const bool gangless : {false, true}) {
        const auto it = std::find_if(all.begin(), all.end(), [&](const Entity& e) {
            return e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 &&
                   (gangless ? e.gang < 0 : e.gang >= 0 && e.gang != static_cast<int>(me));
        });
        EXPECT(it != all.end());
        if (it == all.end()) return;
        Entity& man = *it;
        const Entity before = man;
        place(man, c + 2, r);
        man.detached = man.aboard = man.custody = false;
        man.identity_known_mask = 0xFF;
        man.seen_cooldown.fill(0);
        const auto unseen = picture();
        man.seen_cooldown[me] = 100;
        const auto seen = picture();
        int ring = 0, white = 0;
        for (std::size_t i = 0; i < seen.size(); ++i) {
            if (seen[i].r == unseen[i].r && seen[i].g == unseen[i].g && seen[i].b == unseen[i].b) continue;
            ++ring;
            white += seen[i].r == 255 && seen[i].g == 255 && seen[i].b == 255;
        }
        std::printf("  %s: %d points of a ring, %d white\n", gangless ? "without a gang" : "a rival", ring, white);
        EXPECT(ring >= 10 && ring <= 22);
        EXPECT_EQ(white, gangless ? ring : 0);
        man = before;
    }
}
