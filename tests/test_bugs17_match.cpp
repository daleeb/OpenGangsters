// Matches, B20, B39, B42, B67, B70, B81, B115 (B64: tests/test_bugs17_setup.cpp).
#include <cmath>
#include <string>

#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "game/world_queries.h"
#include "mp_rig.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

using namespace mprig;

// B39: a beaten player who watched to the end is no reason to wait: the saved match has him out.
GOC_TEST(b39_the_last_player_opens_a_match_whose_loser_watched) {
    NEED_GAME();
    const fs::path dh = fresh_dir("goc_b39");
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add();
        h.save_to(dh);
        EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
        a.game.match()->surrender();
        EXPECT(lan.run(3000, [&] { return h.world.seat_out(1); }));
        EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, h, {&h, &a}));
        lan.pass(300);
    }
    const auto saved = list_match_saves(dh);
    EXPECT(saved.size() == 1);
    if (saved.empty()) return;
    EXPECT_EQ(static_cast<int>(saved[0].head.out), 2);
    Lan lan;
    Pc& h = lan.add();
    h.save_to(dh);
    std::string why;
    EXPECT(h.game.host_saved({}, *read_match_save(saved[0].file), why));
    EXPECT(h.game.start_problem().empty());
    EXPECT(start_playing(lan, h, {}));
    EXPECT(h.world.seat_out(1) && !h.world.seat_out(0));
    EXPECT(begin_all(lan, {&h}) && to_next_book(lan, h, {&h}));
}

// B42: the match does not stand still for one who was only watching.
GOC_TEST(b42_a_watcher_who_drops_out_holds_nobody_up) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    b.game.match()->surrender();
    EXPECT(lan.run(3000, [&] { return h.world.seat_out(2) && a.world.seat_out(2); }));
    b.wire->set_cut(true);
    lan.pass(20000);
    EXPECT(h.game.missing().lost == 0 && a.game.missing().lost == 0);
    EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, h, {&h, &a}));
    lan.pass(300);
    EXPECT(same_city(h, a) && h.game.match()->stopped().empty());
}

// B67, and the city a player gets back in the first planning, before anybody has moved (v161's list of stamps).
GOC_TEST(b67_a_copy_of_a_new_city_reads_the_same) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    EXPECT(cut(lan, h, a) && plug_in(lan, h, a));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b));
    const std::vector<Pc*> all{&h, &a, &b};
    EXPECT(begin_all(lan, all) && to_next_book(lan, h, all));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b) && h.game.match()->stopped().empty());
}

// B70: 0x46B7C0 clears the computer byte (+0x5FC) of every slot that has a player, and 0x6CBE10 asks for it slot by slot:
// a guest's gang begins as the host's does, toward itself (188, a cease-fire) and in the computer gangs' eyes.
GOC_TEST(b70_a_guest_is_a_player_to_the_computer) {
    NEED_GAME();
    int host_side[2]{}, worse = 0;   // cities in which a computer gang begins at worse than peace with him
    for (std::uint32_t city = 11; city <= 14; ++city) {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add();
        auto r = rules("new:" + std::to_string(city));
        r.ai = 1;
        const bool open = open_lobby(lan, h, {&a}, r) && start_playing(lan, h, {&a});
        EXPECT(open);
        if (!open) return;
        const auto& g = h.world.gangs();
        const auto x = static_cast<std::size_t>(h.game.seat()), y = static_cast<std::size_t>(a.game.seat());
        EXPECT_EQ(static_cast<int>(g[x].stance[x]), static_cast<int>(g[y].stance[y]));
        for (std::size_t c = 0; c < g.size(); ++c) {
            if (g[c].human || !g[c].active) continue;
            std::printf("  city %u gang %zu: hostility %d / %d, stance %d / %d\n", city, c, static_cast<int>(g[c].hostility[x]),
                        static_cast<int>(g[c].hostility[y]), static_cast<int>(g[c].stance[x]), static_cast<int>(g[c].stance[y]));
            host_side[0] += g[c].stance[x] > goc::core::kStancePeace;
            host_side[1] += g[c].stance[y] > goc::core::kStancePeace;
            worse += g[c].stance[y] != goc::core::kStancePeace;
        }
        EXPECT(same_city(h, a));
    }
    std::printf("  at worse than peace: with the host %d, with the guest %d\n", host_side[0], host_side[1]);
    EXPECT(worse > 0);
}

// B115: a German Windows opens another people file (0x5C2780), whose movements have other lengths. In a match everybody
// uses the one of the host's PC, whoever hosts.
GOC_TEST(b115_a_german_windows_plays_with_any_other) {
    NEED_GAME();
    static AppAssets german;
    german.host_german = true;
    EXPECT(german.load(vfs()));
    EXPECT(german.people_file.addr != assets()->people_file.addr);
    for (const bool german_hosts : {false, true}) {
        Lan lan;
        const auto pc = [&](bool is_german) -> Pc& {
            if (!is_german) return lan.add();
            lan.pcs.push_back(std::make_unique<Pc>(lan.net, compat(), german));
            return *lan.pcs.back();
        };
        Pc &h = pc(german_hosts), &a = pc(!german_hosts);
        auto r = rules();
        r.host_german = german_hosts;
        const bool open = open_lobby(lan, h, {&a}, r) && start_playing(lan, h, {&a});
        EXPECT(open);
        if (!open) return;
        EXPECT(h.world.host_german() == german_hosts && a.world.host_german() == german_hosts);
        EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, h, {&h, &a}));
        lan.pass(300);
        EXPECT(same_city(h, a) && h.game.match()->stopped().empty());
    }
}

namespace {
bool demote_one(Pc& p) {
    p.world.set_planning_enabled(true);
    p.world.enter_planning();
    std::size_t lt = own_man(p.world, 0, 28);
    if (lt == SIZE_MAX) {
        lt = own_man(p.world, 0, 29);
        if (lt == SIZE_MAX || !p.cmd.promote({static_cast<std::uint32_t>(lt), 100}).ok) return false;
    }
    return p.cmd.demote_lieutenant({static_cast<std::uint32_t>(lt)}).ok && !p.world.demote_grudge()[0].empty();
}
void watch_weeks(World& w, int n) {
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    w.set_ticks_per_week(3000);
    const unsigned stop = w.week() + static_cast<unsigned>(n);
    for (int g = 0; w.week() < stop && g < 400000; ++g) w.advance(0.03);
    w.debug_run_ticks(1500);
}
}  // namespace

// B06: nothing of an earlier game goes into the next one, so a match can start after it.
GOC_TEST(b06_a_match_after_a_game_of_ones_own) {
    NEED_GAME();
    for (const bool demotion : {true, false}) {
        Lan lan;
        Pc &host = lan.add(), &guest = lan.add();
        EXPECT(guest.session.start_pick("Scene1", 1, 2, "Own").started);
        if (demotion) EXPECT(demote_one(guest));
        else watch_weeks(guest.world, 4);
        EXPECT(open_lobby(lan, host, {&guest}, rules()));
        EXPECT(start_playing(lan, host, {&guest}));
        EXPECT(same_city(host, guest));
    }
}

// B06, B20: the same in single player, on a ready-made map and in a new city.
GOC_TEST(b06_a_second_game_is_like_a_first_one) {
    NEED_GAME();
    Lan lan;
    Pc &used = lan.add(), &fresh = lan.add();
    EXPECT(used.session.start_pick("Scene1", 1, 1, "Own").started);
    EXPECT(demote_one(used));
    EXPECT(used.cmd.toggle_gen_mute({1u}).ok);
    for (Pc* p : {&used, &fresh}) EXPECT(p->session.start_pick("Scene1", 1, 1, "Own").started);
    EXPECT(used.world.demote_grudge()[0].empty());
    EXPECT(!used.world.telegram_feed().gen_mute()[1]);   // B20
    for (Pc* p : {&used, &fresh}) {
        p->world.set_planning_enabled(true);
        p->world.enter_planning();
        p->world.begin_working_week();
    }
    EXPECT(same_city(used, fresh));
    watch_weeks(used.world, 2);
    for (Pc* p : {&used, &fresh}) {
        EXPECT(p->session.start_pick("new:4712", 1, 2, "Own").started);
        p->world.scheduler().set_paused(false);
        watch_weeks(p->world, 1);
    }
    EXPECT(same_city(used, fresh));
}

// B81: the street's rings are those of the player in front of the screen, not the host's (map+0x5C by the local gang).
GOC_TEST(b81_the_rings_are_the_players_own) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &g = lan.add();
    EXPECT(open_lobby(lan, h, {&g}, rules()) && start_playing(lan, h, {&g}));
    h.cmd.issue_order(patrol(h));
    g.cmd.issue_order(patrol(g));
    lan.pass(200);
    EXPECT(begin_all(lan, {&h, &g}));
    lan.pass(6000);
    for (Pc* p : {&h, &g}) {
        const int seat = p->game.seat();
        goc::game::WorldQueries wq(p->world, p->files.names_dat ? &*p->files.names_dat : nullptr,
                                   p->files.econ ? &*p->files.econ : nullptr);
        goc::game::ui::RooftopWindow roof{p->files};
        goc::game::ui::CityPlanWindow plan{p->files};
        goc::game::ui::StreetScreen street{p->world, wq, p->files, roof, plan};
        EXPECT(p->session.view != nullptr);
        if (!p->session.view) return;
        auto& view = *p->session.view;
        street.view = &view;
        const auto picture = [&](const goc::core::Entity& e) {
            goc::present::Camera cam;
            float x = 0, y = 0;
            goc::present::IsoView::cell_centre_view(e.fine_col, e.fine_row, x, y);
            cam.set_focus(std::floor(x), std::floor(y));
            goc::present::Framebuffer fb;
            fb.w = 640;
            fb.h = 480;
            fb.px.assign(640u * 480u, goc::assets::Rgba{0, 0, 0, 255});
            view.render(fb, cam);
            return fb.px;
        };
        const auto same = [](const auto& a, const auto& b) {
            for (std::size_t i = 0; i < a.size(); ++i)
                if (a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b) return false;
            return true;
        };
        int men = 0, wrong = 0, others = 0;
        for (const auto& e : p->world.entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang < 0 || !e.on_map() || e.aboard) continue;
            const auto* cell = p->world.grid()->at(e.fine_col, e.fine_row);
            if (!cell || cell->type != 0) continue;
            view.set_local_gang(1 - seat);
            street.feed_markers({}, 0);      // the program's own way
            const auto shown = picture(e);
            view.set_local_gang(seat);
            const auto right = picture(e);
            view.set_local_gang(1 - seat);   // as if the other player sat here
            wrong += !same(shown, right);
            others += !same(picture(e), right);
            if (++men == 12) break;
        }
        std::printf("  seat %d: %d men looked at, %d would look different to the other player, %d wrong\n", seat, men, others, wrong);
        EXPECT(others > 0);
        EXPECT_EQ(wrong, 0);
    }
}
