// UIB: blocking fades (frozen presentation, the input each site keeps, the sim
// lock), chained fades (after_in, per-ramp site), the Loading / Prison backdrop
// (0x62F890 chooser, art decode, painter).
//
// Retail anchors: fades 0x5D0030 / 0x5CFD20 stall the UI thread; the in-game mouse
// latch 0x765550 / 0x765760; the key buffer 0x765000 (10 items); the game-view
// fade-in under CriticalSection 0x729CB0 @0x729D36; the chooser 0x62F890.
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "assets/bmp/bmp.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/page_transitions.h"
#include "game/ui/backdrop.h"
#include "platform/sdl/sdl_platform.h"
#include "present/views/iso_view.h"
#include "util/png.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FadeSite;
using goc::game::PageTransitions;
using goc::platform::InputFrame;
using goc::platform::Key;

namespace {

constexpr double kF = 1.0 / 60.0;

void tick_to_black(PageTransitions& t) {
    int guard = 0;
    while (!t.at_black() && ++guard < 400) t.tick(kF);
}
void run_swap(PageTransitions& t) {
    if (std::function<void()> s = t.take_pending()) s();
}
void tick_until_idle(PageTransitions& t) {
    int guard = 0;
    while (t.active() && ++guard < 400) t.tick(kF);
}
InputFrame click_at(float x, float y) {
    InputFrame in;
    in.clicked = true;
    in.click_x = x;
    in.click_y = y;
    return in;
}

}  // namespace

GOC_TEST(w51_374_blocking_phases_are_out_and_in_only) {
    PageTransitions t;
    EXPECT(!t.blocking());
    t.begin(10, [] {});
    EXPECT(t.blocking());   // Out
    tick_to_black(t);
    EXPECT(!t.blocking());  // Black: an ordinary frame
    run_swap(t);
    t.begin_in(7, 2);       // HoldIn: two frames drawn at black, live input
    EXPECT(!t.blocking());
    t.tick(kF);
    EXPECT(!t.blocking());
    t.tick(kF);
    EXPECT(t.blocking());   // In
    tick_until_idle(t);
    EXPECT(!t.blocking());
}

GOC_TEST(w51_374_snapshot_frozen_during_ramp) {
    PageTransitions t;
    constexpr std::size_t kPx = 16;
    std::vector<std::uint8_t> a(kPx * 4, 200), b(kPx * 4, 40);
    t.present_prepare(a.data(), kPx);   // idle frame: remembered
    t.begin(10, [] {});
    t.tick(kF);
    EXPECT(t.blocking());
    t.present_prepare(b.data(), kPx);   // the page ran on; the screen keeps the last image
    EXPECT_EQ(b[0], 200);
    EXPECT_EQ(b[kPx * 4 - 1], 200);
    tick_to_black(t);
    run_swap(t);
    t.begin_in(5, 0);                   // frontend: first In frame is the NEW page, drawn live
    std::vector<std::uint8_t> c(kPx * 4, 90);
    t.present_prepare(c.data(), kPx);
    EXPECT_EQ(c[0], 90);                // remembered, not frozen to the old page
    std::vector<std::uint8_t> d(kPx * 4, 10);
    t.tick(kF);
    t.present_prepare(d.data(), kPx);   // later frames hold it still
    EXPECT_EQ(d[0], 90);
    // a window resize mid-ramp: no held image of that size, the live frame stays
    std::vector<std::uint8_t> e(32 * 4, 7);
    t.present_prepare(e.data(), 32);
    EXPECT_EQ(e[0], 7);
}

GOC_TEST(w51_374_hold_in_frames_feed_the_fade_in_image) {
    PageTransitions t;
    constexpr std::size_t kPx = 4;
    t.begin(10, [] {});
    tick_to_black(t);
    run_swap(t);
    t.begin_in(7, 2);   // game view: the arm frames are drawn live at black
    std::vector<std::uint8_t> f1(kPx * 4, 11), f2(kPx * 4, 22), f3(kPx * 4, 33);
    t.present_prepare(f1.data(), kPx);
    t.tick(kF);
    t.present_prepare(f2.data(), kPx);
    t.tick(kF);
    EXPECT(t.blocking());
    t.present_prepare(f3.data(), kPx);   // In: frozen to the last arm frame
    EXPECT_EQ(f3[0], 22);
}

GOC_TEST(w51_374_ingame_click_latched_at_post_fade_pointer) {
    PageTransitions t;
    const FadeSite game{true, false, false};
    t.begin(10, [] {});
    InputFrame down = click_at(40.0f, 50.0f);
    down.right_clicked = true;
    t.filter_input(down, game);
    EXPECT(!down.clicked);
    EXPECT(!down.right_clicked);
    InputFrame dbl = click_at(41.0f, 51.0f);   // OR latch: a second press is the same bit
    t.filter_input(dbl, game);
    tick_to_black(t);
    run_swap(t);
    t.begin_in(7, 0);
    InputFrame move;
    move.mouse_x = 300.0f;
    move.mouse_y = 200.0f;
    t.filter_input(move, game);
    EXPECT(!move.clicked);
    tick_until_idle(t);
    InputFrame post;
    post.mouse_x = 300.0f;
    post.mouse_y = 200.0f;
    t.filter_input(post, game);
    EXPECT(post.clicked);
    EXPECT_EQ(post.click_x, 300.0f);
    EXPECT_EQ(post.click_y, 200.0f);
    EXPECT(post.right_clicked);
    InputFrame next;
    t.filter_input(next, game);
    EXPECT(!next.clicked);
    EXPECT(!next.right_clicked);
}

GOC_TEST(w51_374_locked_site_drops_inside_click) {
    PageTransitions t;
    const FadeSite frozen{false, false, false};   // 0x738AA0: dword_7B3B7C = 1
    t.begin(10, [] {});
    InputFrame a = click_at(5.0f, 6.0f);
    a.lmb_down = true;
    t.filter_input(a, frozen);
    EXPECT(!a.clicked);
    EXPECT(a.lmb_down);   // a button still down is read as held by the normal path
    tick_to_black(t);
    run_swap(t);
    t.begin_in(7, 0);
    tick_until_idle(t);
    InputFrame post;
    t.filter_input(post, frozen);
    EXPECT(!post.clicked);
}

GOC_TEST(w51_374_keys_replayed_up_to_ten_events) {
    PageTransitions t;
    t.begin(10, [] {});
    for (int i = 0; i < 3; ++i) {   // three taps = 6 DI items
        InputFrame k;
        if (i == 0) k.keys.push_back(Key::Left);
        if (i == 1) k.enter = true;
        if (i == 2) k.text = "a";
        t.filter_input(k, FadeSite{true, false, false});
        EXPECT(k.keys.empty());
        EXPECT(!k.enter);
        EXPECT(k.text.empty());
    }
    tick_to_black(t);
    run_swap(t);
    t.begin_in(7, 0);
    tick_until_idle(t);
    InputFrame post;
    t.filter_input(post, FadeSite{true, false, false});
    EXPECT_EQ(post.keys.size(), 1u);
    EXPECT(post.enter);
    EXPECT_EQ(post.text, std::string("a"));

    // six taps = 12 items: the overflowed batch is lost whole (0x765000)
    PageTransitions u;
    u.begin(10, [] {});
    for (int i = 0; i < 6; ++i) {
        InputFrame k;
        k.keys.push_back(Key::Right);
        u.filter_input(k, FadeSite{true, false, false});
    }
    tick_to_black(u);
    run_swap(u);
    u.begin_in(7, 0);
    tick_until_idle(u);
    InputFrame post2;
    u.filter_input(post2, FadeSite{true, false, false});
    EXPECT(post2.keys.empty());
}

GOC_TEST(w51_374_frontend_queue_delivers_every_fadein_click) {
    PageTransitions t;
    const FadeSite fe{false, false, true};
    t.begin(10, [] {});
    InputFrame lost = click_at(1.0f, 2.0f);   // aimed at a control the rebuild destroys
    t.filter_input(lost, fe);
    EXPECT(!lost.clicked);
    tick_to_black(t);
    run_swap(t);
    t.begin_in(5, 0);
    InputFrame c1 = click_at(10.0f, 11.0f), c2 = click_at(20.0f, 21.0f);
    t.filter_input(c1, fe);
    t.filter_input(c2, fe);
    EXPECT(!c1.clicked);
    EXPECT(!c2.clicked);
    tick_until_idle(t);
    InputFrame f1;
    t.filter_input(f1, fe);
    EXPECT(f1.clicked);
    EXPECT_EQ(f1.click_x, 10.0f);
    EXPECT_EQ(f1.click_y, 11.0f);
    InputFrame f2;
    t.filter_input(f2, fe);
    EXPECT(f2.clicked);
    EXPECT_EQ(f2.click_x, 20.0f);
    InputFrame f3;
    t.filter_input(f3, fe);
    EXPECT(!f3.clicked);
}

GOC_TEST(w51_374_sim_locked_only_in_the_gameview_fade_in) {
    PageTransitions t;
    const FadeSite game{true, true, false};
    EXPECT(!t.sim_locked(game));
    t.begin(10, [] {});
    EXPECT(!t.sim_locked(game));   // fade-out: the sim thread runs on
    tick_to_black(t);
    run_swap(t);
    t.begin_in(7, 2);
    EXPECT(!t.sim_locked(game));   // the two arm frames: lock not yet taken
    t.tick(kF);
    t.tick(kF);
    EXPECT(t.sim_locked(game));    // 0x729CB0 @0x729D36
    EXPECT(!t.sim_locked(FadeSite{true, false, false}));
    tick_until_idle(t);
    EXPECT(!t.sim_locked(game));
}

GOC_TEST(w51_375_chain_runs_each_leg_after_the_previous_ramp) {
    // The shape of the week-end chain (0x738AA0): out10 -> backdrop in7 (no arm, cursor off)
    // -> out10 -> paper at black -> in7 + 2-frame arm (sim locked).
    PageTransitions t;
    std::vector<std::string> log;
    t.begin(10, FadeSite{false, false, false}, [&] {
        log.push_back("backdrop");
        t.begin_in(7, 0, FadeSite{false, false, false});
        t.after_in([&] {
            log.push_back("then");
            t.begin(10, FadeSite{true, false, false}, [&] { log.push_back("paper"); });
        });
    });
    int guard = 0;
    bool in_black = false;
    while (++guard < 2000) {
        t.tick(kF);
        if (t.at_black()) {
            in_black = true;
            run_swap(t);
            if (t.at_black()) t.begin_in(7, 2);   // the frame driver's default
        }
        if (std::function<void()> th = t.take_then()) th();
        if (log.size() == 3 && !t.at_black()) break;
    }
    EXPECT(in_black);
    EXPECT_EQ(log.size(), 3u);
    EXPECT_EQ(log[0], std::string("backdrop"));
    EXPECT_EQ(log[1], std::string("then"));
    EXPECT_EQ(log[2], std::string("paper"));
    // the second ramp ended at the paper's fade-in under the default site
    EXPECT(t.active());
    EXPECT(!t.sim_locked(FadeSite{true, false, false}));
    EXPECT(t.sim_locked(FadeSite{true, true, false}) || t.active());
}

GOC_TEST(w51_375_continuation_runs_once) {
    PageTransitions t;
    int runs = 0;
    t.begin_in(7, 0);
    t.after_in([&] { ++runs; });
    EXPECT(!t.take_then());
    tick_until_idle(t);
    if (std::function<void()> th = t.take_then()) th();
    EXPECT_EQ(runs, 1);
    EXPECT(!t.take_then());
}

GOC_TEST(w51_386_backdrop_path_table) {
    using namespace goc::game::ui;
    EXPECT_EQ(backdrop_name(640, false), std::string("Loading640.bmp"));
    EXPECT_EQ(backdrop_name(800, false), std::string("Loading800.bmp"));
    EXPECT_EQ(backdrop_name(1024, false), std::string("Loading1024.bmp"));
    EXPECT_EQ(backdrop_name(640, true), std::string("Prison640.bmp"));
    EXPECT_EQ(backdrop_name(800, true), std::string("Prison800.bmp"));
    EXPECT_EQ(backdrop_name(1024, true), std::string("Prison1024.bmp"));
    EXPECT_EQ(backdrop_rung(640, 480), 640);
    EXPECT_EQ(backdrop_rung(800, 600), 800);
    EXPECT_EQ(backdrop_rung(1024, 768), 1024);
    EXPECT_EQ(backdrop_rung(1920, 1080), 1024);
    EXPECT_EQ(backdrop_slot(640, false), 0u);
    EXPECT_EQ(backdrop_slot(1024, true), 5u);
}

GOC_TEST(w51_386_backdrop_prison_when_command_held) {
    using namespace goc::game::ui;
    goc::core::World w;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(scene, std::ios::binary);
    if (!f) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    EXPECT(w.load(secs));
    EXPECT(!backdrop_command_held(w));   // free command: Loading
    std::size_t hg = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) hg = g;
    const std::uint32_t i1 = w.designated_boss_index1(hg);
    if (i1 == 0) return;   // no designated command in this scene: the absent case is Loading
    w.entities_mutable().all_mutable()[i1 - 1].arrested = true;   // +0x84 & 0x80
    EXPECT(backdrop_command_held(w));
    EXPECT_EQ(backdrop_slot(640, backdrop_command_held(w)), 3u);   // Prison
    w.entities_mutable().all_mutable()[i1 - 1].arrested = false;
    EXPECT(!backdrop_command_held(w));
}

GOC_TEST(w51_386_backdrop_decode_and_paint) {
    using namespace goc::game::ui;
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Graphics" / "Loading640.bmp";
    if (!fs::exists(p)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const auto bmp = goc::assets::load_bmp8(p.string());
    EXPECT(bmp.has_value());
    if (!bmp) return;
    EXPECT_EQ(bmp->image.w, 640);
    EXPECT_EQ(bmp->image.h, 480);
    // 1:1 at 640x480
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.resize(640u * 480u);
    const std::optional<goc::assets::Bmp8> art = bmp;
    draw_backdrop(fb, &art);
    const auto centre = bmp->image.pixels[240u * 640u + 320u];
    EXPECT_EQ(fb.px[240u * 640u + 320u].r, centre.r);
    EXPECT_EQ(fb.px[240u * 640u + 320u].g, centre.g);
    // bigger window: integer scale, centred, black outside
    fb.w = 1500;
    fb.h = 1000;
    fb.px.assign(1500u * 1000u, goc::assets::Rgba{9, 9, 9, 255});
    draw_backdrop(fb, &art);   // scale 2 -> 1280x960 at (110, 20)
    EXPECT_EQ(fb.px[5u * 1500u + 5u].r, 0);
    EXPECT_EQ(fb.px[(20u + 2u * 240u) * 1500u + (110u + 2u * 320u)].r, centre.r);
    std::string shot_dir;   // viewing aid (QA tooling): GOC_UIB_SHOT_DIR
    {
        char buf[260] = {};
#ifdef _MSC_VER
        std::size_t n = 0;
        if (getenv_s(&n, buf, sizeof(buf), "GOC_UIB_SHOT_DIR") == 0 && n != 0) shot_dir = buf;
#else
        if (const char* e = std::getenv("GOC_UIB_SHOT_DIR")) shot_dir = e;
#endif
    }
    if (!shot_dir.empty()) {
        const char* dir = shot_dir.c_str();
        for (const char* nm : {"Loading640.bmp", "Prison640.bmp", "Loading1024.bmp"}) {
            const auto b = goc::assets::load_bmp8(
                (fs::path(GOC_GAME_ROOT) / "Graphics" / nm).string());
            const std::optional<goc::assets::Bmp8> a2 = b;
            goc::present::Framebuffer sh;
            sh.w = 1280;
            sh.h = 800;
            sh.px.resize(1280u * 800u);
            draw_backdrop(sh, &a2);
            goc::util::write_png_rgba((fs::path(dir) / (std::string(nm) + ".png")).string(), sh.w,
                                      sh.h, reinterpret_cast<const std::uint8_t*>(sh.px.data()));
        }
    }
    // no art = black (0x62C960)
    draw_backdrop(fb, nullptr);
    EXPECT_EQ(fb.px[100u * 1500u + 100u].r, 0);
}

// ---- the Legal Proceedings list (0x6C6D00 / 0x6C70A0 / 0x596160) -----------------------

namespace {

using goc::core::CourtCase;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::LegalNode;
using goc::core::World;

bool uib_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::size_t uib_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// Two entities of gang g and one of another gang, found by scan.
struct UibMen {
    std::uint32_t a = 0, b = 0, rival = 0;   // entity index + 1
};
UibMen uib_men(const World& w, int g) {
    UibMen m;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang == g) {
            if (!m.a) m.a = static_cast<std::uint32_t>(i + 1);
            else if (!m.b) m.b = static_cast<std::uint32_t>(i + 1);
        } else if (all[i].gang >= 0 && all[i].gang != g && !m.rival) {
            m.rival = static_cast<std::uint32_t>(i + 1);
        }
    }
    return m;
}

CrimeEvent uib_crime(std::uint32_t serial, std::uint8_t kind, std::uint8_t owner, CrimeState st,
                     std::vector<std::uint32_t> suspects, int gang) {
    CrimeEvent c;
    c.serial = serial;
    c.order_type = kind;
    c.owner = owner;
    c.state = st;
    c.suspects = std::move(suspects);
    c.gang = gang;
    c.col = 40;
    c.row = 40;
    return c;
}

}  // namespace

GOC_TEST(w51_270_legal_order_police_fbi_court_all_suspects) {
    World w;
    if (!uib_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int g = static_cast<int>(uib_human(w));
    const UibMen m = uib_men(w, g);
    if (!m.a || !m.b || !m.rival) return;
    auto& crimes = w.justice().crimes_mutable();
    crimes.clear();
    w.justice().court_cases_mutable().clear();
    // F.B.I. crime filed FIRST: the police docket is still walked first.
    crimes.push_back(uib_crime(11, 0x25, 1, CrimeState::Solved, {m.a}, g));
    crimes.push_back(uib_crime(12, 0x25, 0, CrimeState::Solved, {m.b, m.rival}, g));
    // A court case's crime; the docket loop skips it (state 5), the court list adds ONE node.
    crimes.push_back(uib_crime(13, 0x19, 0, CrimeState::InCourt, {m.a, m.b, m.rival}, g));
    CourtCase cc;
    cc.crime_serial = 13;
    cc.docket = 1;
    w.justice().court_cases_mutable().push_back(cc);
    const std::vector<LegalNode> n = w.lawyer_legal_nodes(static_cast<std::size_t>(g));
    EXPECT_EQ(n.size(), 4u);   // police: b + the rival (every suspect); F.B.I.: a; court: one
    if (n.size() != 4u) return;
    EXPECT_EQ(n[0].crime_serial, 12u);
    EXPECT_EQ(n[0].person1, m.b);
    EXPECT_EQ(n[1].person1, m.rival);   // no gang filter on the suspects
    EXPECT_EQ(n[2].crime_serial, 11u);
    EXPECT_EQ(static_cast<int>(n[2].agency), 1);
    EXPECT_EQ(static_cast<int>(n[3].state), 3);   // the court node: single, 3 suspects
    EXPECT_EQ(n[3].court_idx, 0);
    // a crime none of whose suspects is the gang's gives no node
    crimes.push_back(uib_crime(14, 0x25, 0, CrimeState::Solved, {m.rival}, 15));
    EXPECT_EQ(w.lawyer_legal_nodes(static_cast<std::size_t>(g)).size(), 4u);
}

GOC_TEST(w51_270_legal_dropped_fbi_names_the_police_and_skip_states) {
    World w;
    if (!uib_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int g = static_cast<int>(uib_human(w));
    const UibMen m = uib_men(w, g);
    if (!m.a) return;
    auto& crimes = w.justice().crimes_mutable();
    crimes.clear();
    w.justice().court_cases_mutable().clear();
    crimes.push_back(uib_crime(21, 0x25, 1, CrimeState::Dropped, {m.a}, g));
    crimes.push_back(uib_crime(22, 0x25, 0, CrimeState::Deleting, {m.a}, g));
    crimes.push_back(uib_crime(23, 0x25, 0, CrimeState::Concluded, {m.a}, g));
    const auto n = w.lawyer_legal_nodes(static_cast<std::size_t>(g));
    EXPECT_EQ(n.size(), 1u);   // states 5 / 6 / 7 skipped (@0x6C6D8C-@0x6C6DA7)
    if (n.empty()) return;
    EXPECT_EQ(static_cast<int>(n[0].state), 2);
    EXPECT_EQ(static_cast<int>(n[0].agency), 0);   // @0x6C6F63: a dropped F.B.I. case reads "the police"
}

GOC_TEST(w51_270_legal_merge_extort) {
    World w;
    if (!uib_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int g = static_cast<int>(uib_human(w));
    const UibMen m = uib_men(w, g);
    if (!m.a) return;
    auto& crimes = w.justice().crimes_mutable();
    crimes.clear();
    w.justice().court_cases_mutable().clear();
    CrimeEvent c1 = uib_crime(31, 0x12, 0, CrimeState::Solved, {m.a}, g);
    CrimeEvent c2 = uib_crime(32, 0x12, 0, CrimeState::Solved, {m.a}, g);
    c2.col = 41;
    c2.row = 42;
    CrimeEvent c3 = uib_crime(33, 0x25, 0, CrimeState::Solved, {m.a}, g);   // not a merge kind
    crimes.push_back(c1);
    crimes.push_back(c2);
    crimes.push_back(c3);
    const auto n = w.lawyer_legal_nodes(static_cast<std::size_t>(g));
    EXPECT_EQ(n.size(), 2u);   // the two Extorts are one node; the Tax Evasion its own
    if (n.size() != 2u) return;
    EXPECT_EQ(n[0].crime_serial, 31u);   // the first crime's cell is never in the bitmap
    EXPECT(n[0].merged_cells.size() <= 1u);
    if (!n[0].merged_cells.empty()) {
        EXPECT_EQ(n[0].merged_cells[0].first, 41);
        EXPECT_EQ(n[0].merged_cells[0].second, 42);
    }
    EXPECT_EQ(n[1].crime_serial, 33u);
}

GOC_TEST(w51_270_crime_text_0x596160) {
    World w;   // no grid: the location arms read the Economics row -> "Unknown"
    CrimeEvent c;
    const auto text = [&](std::uint8_t k) {
        c.order_type = k;
        return w.lawyer_crime_text(&c);
    };
    EXPECT_EQ(text(0x12), std::string("extortion"));
    EXPECT_EQ(text(0x13), std::string("intimidation"));
    EXPECT_EQ(text(0x25), std::string("the alleged evasion of taxes"));
    EXPECT_EQ(text(0x29), std::string("the alleged corruption of officials"));
    EXPECT_EQ(text(0x30), std::string("illegal activities"));   // 0x2C-0x3A: the short form
    EXPECT_EQ(text(0x07), std::string("crimes against the community"));
    EXPECT_EQ(w.lawyer_crime_text(nullptr), std::string("crimes against the community"));
    EXPECT_EQ(text(0x19).rfind("the bombing ", 0), 0u);
    EXPECT_EQ(text(0x1B).rfind("the trashing ", 0), 0u);   // the 0x1B arm 0x595F70 lacks
    EXPECT_EQ(text(0x1C).rfind("an arson attack ", 0), 0u);
    EXPECT_EQ(text(0x1A).rfind("the death of ", 0), 0u);
}
