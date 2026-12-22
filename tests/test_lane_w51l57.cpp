// L57 (ui_menu_modes): pins (the map windows' drag: press edge on
// the client, Mouse Reversal on Y only, the 0x7367A0 edge warp, the 0x736850 restore, the
// armed-footprint press outside the L151 speed gate), (the 0x63AC90 settings summary) and
// (the one 0x68E120 order line, tab included, no queued suffix).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/msg_reader.h"
#include "game/ui/ui_cues.h"
#include "core/sim/world.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/map_drag.h"
#include "game/ui/menu_screen.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace ui = goc::game::ui;
namespace fs = std::filesystem;

namespace {

std::optional<goc::core::CityGrid> w57_scene1() {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) return std::nullopt;
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    auto dat = vfs.read("Scenarios/Scene1.dat");
    if (!dat) return std::nullopt;
    const auto dec = goc::data::decompress(*dat);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

}  // namespace

// ---- -----------------------------------------------------------------------------

// 0x7367A0: the fixed edge numbers, each warp moves the anchor with the pointer.
GOC_TEST(w51_390_cursor_warp_edges) {
    auto a = ui::drag_anchor_after(300, 200);
    EXPECT(!a.warped);
    EXPECT_EQ(a.ax, 300);
    EXPECT_EQ(a.ay, 200);
    a = ui::drag_anchor_after(640, 200);   // x > 630 -> x - 630 = 10 (not < 10)
    EXPECT(a.warped);
    EXPECT_EQ(a.wx, 10);
    EXPECT_EQ(a.ax, 10);
    a = ui::drag_anchor_after(5, 200);     // x < 10 -> x + 100
    EXPECT(a.warped);
    EXPECT_EQ(a.wx, 105);
    EXPECT_EQ(a.ax, 105);
    a = ui::drag_anchor_after(300, 480);   // y > 470 -> y - 470 = 10
    EXPECT(a.warped);
    EXPECT_EQ(a.wy, 10);
    EXPECT_EQ(a.ay, 10);
    a = ui::drag_anchor_after(300, 3);     // y < 10 -> y + 100
    EXPECT(a.warped);
    EXPECT_EQ(a.wy, 103);
    EXPECT_EQ(a.ay, 103);
}

GOC_TEST(w51_390_drag_reverses_y_only) {
    for (const bool rev : {false, true}) {
        ui::MapDrag d;
        int dx = 0, dy = 0;
        d.step(true, 300, 200, true, rev, nullptr, dx, dy);   // press edge: anchor only
        EXPECT(d.active);
        EXPECT_EQ(dx, 0);
        EXPECT_EQ(dy, 0);
        d.step(true, 310, 220, true, rev, nullptr, dx, dy);   // x as is, y flips with the option
        EXPECT_EQ(dx, 10);
        EXPECT_EQ(dy, rev ? -20 : 20);
        d.step(true, 310, 220, true, rev, nullptr, dx, dy);   // anchor = mouse each frame
        EXPECT_EQ(dx, 0);
        EXPECT_EQ(dy, 0);
    }
}

GOC_TEST(w51_390_drag_starts_on_client_press_only) {
    int dx = 0, dy = 0;
    ui::MapDrag held_in;   // button already down when the pointer arrives: no edge, no drag
    held_in.prev_rmb = true;
    held_in.step(true, 300, 200, true, false, nullptr, dx, dy);
    EXPECT(!held_in.active);
    ui::MapDrag off_client;   // press edge off the client (strip / a window): no drag
    off_client.step(true, 300, 10, false, false, nullptr, dx, dy);
    EXPECT(!off_client.active);
    off_client.step(true, 300, 200, true, false, nullptr, dx, dy);   // moving on later: still none
    EXPECT(!off_client.active);
}

GOC_TEST(w51_390_release_restores_press_point) {
    int wx = -1, wy = -1, dx = 0, dy = 0;
    const auto warp = [&](int x, int y) { wx = x; wy = y; };
    ui::MapDrag d;
    d.step(true, 300, 200, true, false, warp, dx, dy);
    d.step(true, 350, 250, true, false, warp, dx, dy);
    d.step(false, 350, 250, true, false, warp, dx, dy);
    EXPECT(!d.active);
    EXPECT_EQ(wx, 300);
    EXPECT_EQ(wy, 200);
}

GOC_TEST(w51_390_window_drag_uses_reversal) {
    const auto grid = w57_scene1();
    if (!grid) {
        std::printf("  [skip] no install\n");
        return;
    }
    for (const bool rev : {false, true}) {
        goc::game::AppAssets assets;
        ui::CityPlanWindow w(assets);
        w.open(*grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, 1);
        w.mouse_rev = rev;
        w.tick(*grid, 0.016, 300.0f, 200.0f, true, 640, 480, 1);   // press edge on the client
        EXPECT(w.drag_active());
        const int cx = w.cam_x(), cy = w.cam_y();
        w.tick(*grid, 0.016, 290.0f, 190.0f, true, 640, 480, 1);
        EXPECT_EQ(w.cam_x(), cx - 10);
        EXPECT_EQ(w.cam_y(), cy + (rev ? 10 : -10));
    }
}

// 0x4EB9C0 runs before the L151 gate: the armed-footprint press is live at 8X / 10X; the block
// label press (past L151) is not.
GOC_TEST(w51_390_footprint_press_ignores_ff_lock) {
    const auto grid = w57_scene1();
    if (!grid) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::game::AppAssets assets;
    ui::CityPlanWindow w(assets);
    w.open(*grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, 1);
    int wx = 0, wy = 0;
    EXPECT(w.click(*grid, 300.0f, 200.0f, 1, wx, wy, true) == ui::CityPlanWindow::Press::None);
    w.toggle_footprint(true);
    EXPECT(w.click(*grid, 300.0f, 200.0f, 1, wx, wy, true) ==
           ui::CityPlanWindow::Press::OpenRooftop);
}

// ---- -----------------------------------------------------------------------------

GOC_TEST(w51_c08_summary_text) {
    ui::MenuState ms;
    EXPECT(ui::settings_summary_text(ms, 640, 480) ==
           "You are about to play a normal length game.\n\nScreen Resolution=640x480\n"
           "Economy=Normal\nOpponents=Normal");
    ms.gametype = 1;
    ms.sg_territory = 250;
    ms.economy = 0;
    ms.opponents = 0;
    EXPECT(ui::settings_summary_text(ms, 800, 600) ==
           "You are about to play a short game. The winner will be the first Gang Leader to "
           "control 250 blocks.\n\nScreen Resolution=800x600\nEconomy=Weak\nOpponents=Passive");
    ms.gametype = 2;
    ms.sg_wealth = 500000;
    EXPECT(ui::settings_summary_text(ms, 1024, 768)
               .find("possess $500,000 of assets.") != std::string::npos);
    ms.gametype = 3;
    ms.sg_power = 20;
    ms.economy = 2;
    ms.opponents = 2;
    const std::string t3 = ui::settings_summary_text(ms, 1280, 720);
    EXPECT(t3.find("after 20 game weeks.") != std::string::npos);
    EXPECT(t3.find("Screen Resolution=1280x720\n") != std::string::npos);
    EXPECT(t3.find("Economy=Strong\nOpponents=Aggressive") != std::string::npos);
    EXPECT(t3.find('(') == std::string::npos);
    // The else-arms: any other economy "Strong", any other opponents "Random", gametype 4 no sentence.
    ms.gametype = 4;
    ms.economy = -1;
    ms.opponents = 9;
    const std::string t4 = ui::settings_summary_text(ms, 640, 480);
    EXPECT(t4.rfind("\n\nScreen Resolution=", 0) == 0);
    EXPECT(t4.find("Economy=Strong") != std::string::npos);
    EXPECT(t4.find("Opponents=Random") != std::string::npos);
}

GOC_TEST(w51_c08_static_wrap) {
    const auto measure = [](const std::string& s) { return static_cast<int>(s.size()) * 10; };
    const auto lines = ui::wrap_static_lines(measure, "aaa bbb ccc\n\nd", 70);
    EXPECT_EQ(lines.size(), std::size_t{4});
    EXPECT(lines[0] == "aaa bbb");
    EXPECT(lines[1] == "ccc");
    EXPECT(lines[2].empty());
    EXPECT(lines[3] == "d");
}

// ---- -----------------------------------------------------------------------------

namespace {

struct W57Cast {
    std::size_t lt = SIZE_MAX, hood = SIZE_MAX, victim = SIZE_MAX;
};

W57Cast w57_cast(rev3::BookRig& r) {
    W57Cast c;
    const int hg = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang == hg && e.raw_tag == 28 && c.lt == SIZE_MAX) c.lt = i;
        else if (e.gang == hg && e.raw_tag == 29 && c.hood == SIZE_MAX) c.hood = i;
        else if (e.gang >= 0 && e.gang != hg && e.raw_tag >= 28 && c.victim == SIZE_MAX)
            c.victim = i;
    }
    return c;
}

}  // namespace

GOC_TEST(w51_c10_one_line_tab_band_and_no_queue_suffix) {
    rev3::BookRig r("w57_c10");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const W57Cast c = w57_cast(r);
    if (c.lt == SIZE_MAX || c.hood == SIZE_MAX || c.victim == SIZE_MAX) {
        std::printf("  SKIP: no cast\n");
        return;
    }
    using goc::core::Order;
    using goc::core::OrderKind;
    Order stand;
    stand.kind = OrderKind::Stand;
    r.world.orders().assign(c.lt, stand);
    const std::string one = r.wq->order_status_text(c.lt);
    EXPECT(one == "\tWaiting");
    // Two queued orders: no "(+N queued)", the line is the first order's.
    r.world.orders().assign(c.lt, stand);
    EXPECT(r.wq->order_status_text(c.lt) == one);
    EXPECT(r.wq->order_band_text(c.lt) == "Waiting");
    // Kinds 5, 0xD, 0x20 are not in 0x68E120's table: the default "Waiting".
    for (const int k : {5, 0xD, 0x20}) {
        Order o;
        o.kind = static_cast<OrderKind>(k);
        r.world.orders().clear(c.lt);
        r.world.orders().assign(c.lt, o);
        EXPECT(r.wq->order_status_text(c.lt) == "\tWaiting");
    }
    // Kidnapping takes no suffix even with a target.
    Order kid;
    kid.kind = static_cast<OrderKind>(0x14);
    kid.target_index1 = static_cast<std::uint32_t>(c.victim) + 1;
    r.world.orders().clear(c.lt);
    r.world.orders().assign(c.lt, kid);
    EXPECT(r.wq->order_status_text(c.lt) == "\tKidnapping");
    // No order: no tab.
    r.world.orders().clear(c.lt);
    EXPECT(r.wq->order_status_text(c.lt) == "No current orders.");
}

// 0x68E1FA-@0x68E20B: the redirect reads +0xBC (head_index1), not the squad leader.
GOC_TEST(w51_c10_head_redirect_is_head_index1) {
    rev3::BookRig r("w57_c10h");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const W57Cast c = w57_cast(r);
    if (c.lt == SIZE_MAX || c.hood == SIZE_MAX) {
        std::printf("  SKIP: no cast\n");
        return;
    }
    goc::core::Order stand;
    stand.kind = goc::core::OrderKind::Stand;
    r.world.orders().clear(c.hood);
    r.world.orders().clear(c.lt);
    r.world.orders().assign(c.lt, stand);
    r.ent(c.hood).squad_leader1 = static_cast<std::uint32_t>(c.lt) + 1;
    r.ent(c.hood).head_index1 = 0;
    EXPECT(r.wq->order_status_text(c.hood) == "No current orders.");
    r.ent(c.hood).squad_leader1 = 0;
    r.ent(c.hood).head_index1 = static_cast<std::uint32_t>(c.lt) + 1;
    EXPECT(r.wq->order_status_text(c.hood) == "\tWaiting");
}

// "Dead" is life state 2 only: a burning man reads his order line.
GOC_TEST(w51_c10_burning_is_not_dead) {
    rev3::BookRig r("w57_c10b");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const W57Cast c = w57_cast(r);
    if (c.lt == SIZE_MAX) {
        std::printf("  SKIP: no cast\n");
        return;
    }
    r.ent(c.lt).alive = false;
    r.ent(c.lt).burning = true;
    EXPECT(r.wq->order_status_text(c.lt) != "Dead");
    r.ent(c.lt).burning = false;
    EXPECT(r.wq->order_status_text(c.lt) == "Dead");
}

// ---- -----------------------------------------------------------------------------

namespace {
struct W57Cues final : goc::game::ui::UiCues {
    void play(goc::game::ui::UiCue) override {}
};
}  // namespace

// 0x482960: the category's NEWEST record (no skipping to an older anchored one), its Pos6
// 96 * cell + sub (L82 / L86).
GOC_TEST(w51_391_newest_point_pos6_no_skip) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    goc::game::Settings settings(
        fs::path(goctest::temp_fixture_dir("goc_w57_391").string() + ".ini"));
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    goc::game::AppContext ctx{cfg, vfs, assets, settings, world, world, cmd};
    W57Cues cues;
    goc::game::ui::MsgReader reader(ctx, cues);
    reader.inbox.mute_all = true;
    int wx = 0, wy = 0;
    EXPECT(!reader.newest_point(0, wx, wy));   // empty category
    reader.enqueue(0, "old", "b", 3, 4);
    reader.enqueue(0, "newest", "b", -1, -1, true, 0, 10, 20, -5, 7);
    EXPECT(reader.newest_point(0, wx, wy));
    EXPECT_EQ(wx, 96 * 10 - 5);
    EXPECT_EQ(wy, 96 * 20 + 7);
    reader.enqueue(0, "no position", "b");   // newest carries none: retail has no such record
    EXPECT(!reader.newest_point(0, wx, wy));   // never an older one
}
