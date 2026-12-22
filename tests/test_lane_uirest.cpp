// Lane uirest (1.4): (the Rooftop / City Plan sound listener, 0x754E30,
// 0x4EC770 -> 0x6A6D60), (the armed-footprint press: hit 9, no drag,
// before the speed lock; 0x4EB9C0 / 0x754E30), (0x4A9DA0 on the
// class byte) and (0x5C2780).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/entity/entity.h"
#include "core/entity/person_class.h"
#include "core/map/city_grid.h"
#include "core/move/driving.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/sound_events.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/watch_windows.h"
#include "platform/vfs/vfs.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

// A flat w x h block grid (5 x 5 cells per block), every cell type 0.
goc::core::CityGrid uirest_grid(std::uint32_t w, std::uint32_t h) {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t by = 0; by < h; ++by)
        for (std::uint32_t bx = 0; bx < w; ++bx)
            for (std::uint32_t s = 0; s < 25; ++s) {
                goc::core::Cell c;
                c.fine_col = static_cast<std::uint16_t>(bx * 5 + s % 5);
                c.fine_row = static_cast<std::uint16_t>(by * 5 + s / 5);
                cells.push_back(std::move(c));
            }
    return goc::core::CityGrid::from_generated(w, h, std::move(cells), {0, 0, 0, 0},
                                               {0, 0, 0, 0});
}

std::unique_ptr<goc::core::World> uirest_scene1() {
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) return nullptr;
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

goc::core::Entity uirest_person(std::uint8_t tag, int gang = 0) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.alive = true;
    return e;
}

}  // namespace

// ---- ---------------------------------------------------------------------------

// 0x754E30: at speed byte < 5 with no drag the listener is the client-relative pointer
// (0x738280: less the window origin, the frame and the strip) plus the camera this[70] / [71],
// x 96 / 20; at speed byte >= 5 (or while dragged, this[35]) the view centre (vt+108 >> 1).
GOC_TEST(uirest_rooftop_listener_pointer_or_view_centre) {
    using goc::game::ui::RooftopWindow;
    const goc::core::CityGrid grid = uirest_grid(40, 32);
    goc::game::AppAssets assets;
    RooftopWindow rw(assets);
    rw.open(grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, false);
    EXPECT(rw.active());
    const int cw = 640 - RooftopWindow::kFrameW, ch = 480 - RooftopWindow::kFrameH;
    int wx = 0, wy = 0;
    const float mx = 300.0f, my = 200.0f;
    rw.listener_world(mx, my, 640, 480, 1, false, wx, wy);
    const int px = 300 - RooftopWindow::kOriginX;
    const int py = 200 - RooftopWindow::kOriginY - RooftopWindow::kStripH;
    EXPECT_EQ(wx, 96 * (rw.cam_x() + px) / 20);
    EXPECT_EQ(wy, 96 * (rw.cam_y() + py) / 20);
    // Fast: the view centre, the same point Space opens the street on.
    rw.listener_world(mx, my, 640, 480, 1, true, wx, wy);
    EXPECT_EQ(wx, 96 * (rw.cam_x() + (cw >> 1)) / 20);
    EXPECT_EQ(wy, 96 * (rw.cam_y() + ((ch - RooftopWindow::kStripH) >> 1)) / 20);
    int cx = 0, cy = 0;
    rw.centre_world(640, 480, 1, cx, cy);
    EXPECT_EQ(wx, cx);
    EXPECT_EQ(wy, cy);
    // At chrome scale 2 the pointer is read in design px.
    rw.open(grid, 96 * 100 + 48, 96 * 80 + 48, 1280, 960, 2, false);
    rw.listener_world(2.0f * mx, 2.0f * my, 1280, 960, 2, false, wx, wy);
    EXPECT_EQ(wx, 96 * (rw.cam_x() + px) / 20);
    EXPECT_EQ(wy, 96 * (rw.cam_y() + py) / 20);
}

// 0x4EC770: the City Plan's listener is the city centre, 480 * ((32 W) >> 1) / 32 by
// 480 * ((32 H) >> 1) / 32 (W / H = city +0x2C8 / +0x2CC, the block grid), at every speed.
GOC_TEST(uirest_city_plan_listener_is_the_city_centre) {
    using goc::game::ui::CityPlanWindow;
    int wx = 0, wy = 0;
    const goc::core::CityGrid a = uirest_grid(40, 32);
    CityPlanWindow::listener_world(a, wx, wy);
    EXPECT_EQ(wx, 240 * 40);
    EXPECT_EQ(wy, 240 * 32);
    const goc::core::CityGrid b = uirest_grid(3, 5);
    CityPlanWindow::listener_world(b, wx, wy);
    EXPECT_EQ(wx, 720);
    EXPECT_EQ(wy, 1200);
}

// 0x6A6D60 lists the window through 0x6A7B50 with a7 = 1 only: on the Rooftop / City Plan no owner
// (person / vehicle) node is listed, so the running car's drive voice the street plays is dropped.
// Its pause / week-latch arm is the stop-all 0x40474B (the street's latch arm calls nothing).
GOC_TEST(uirest_map_view_lists_no_owner_nodes_and_latch_stops_all) {
    auto w = uirest_scene1();
    if (!w) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 &&
            goc::core::DrivingSystem::ambient_traffic(all[i], *w->grid()))
            car = i;
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    goc::game::SoundEventService svc;
    svc.set_pan_curve(goc::game::PanCurve::synthetic());
    goc::game::SoundListener lis;
    int ex = 0, ey = 0;
    goc::game::SoundEventService::entity_iso_pos(all[car], ex, ey);
    lis.x = static_cast<float>(ex);
    lis.y = static_cast<float>(ey);
    (void)svc.update(*w, lis, 0.25);   // prime
    // gaps1to1 r4 re-stage: 0x6A89D0 case 0xD gives the car its loop voice (def 2) on the mover's
    // state byte +79 = +0x4F != 0 (0x6121F0: 1 moving), not on a nudge of its position (the old
    // stand-in "moved within 0.35 s", retired, b5154c79): put the car's
    // mover in the moving state.
    bool on_mover = false;
    {
        auto& tr = w->traffic_mutable();
        for (std::size_t k = 0; k < tr.vehicle_count(); ++k)
            if (tr.car_entity(k) == car) {
                tr.car_mover_mutable(k).state = 1;
                on_mover = true;
            }
    }
    EXPECT(on_mover);
    const auto car_voices = [&] {
        int n = 0;
        for (const goc::game::LoopWant& lw : svc.loops())
            if (lw.entity == static_cast<std::uint32_t>(car)) ++n;
        return n;
    };
    int street = 0;
    for (int t = 0; t < 4; ++t) {
        (void)svc.update(*w, lis, 0.25);
        street += car_voices();
    }
    EXPECT(street > 0);
    // The street's week latch holds: the loops stay as they were (0x709380 calls neither).
    lis.hold = true;
    (void)svc.update(*w, lis, 0.25);
    EXPECT(car_voices() > 0);
    // The map's latch arm: the stop-all.
    lis.map_view = true;
    (void)svc.update(*w, lis, 0.25);
    EXPECT(svc.loops().empty());
    // Running on the map: still no owner voice, at the same listener point.
    lis.hold = false;
    int map = 0;
    for (int t = 0; t < 4; ++t) {
        (void)svc.update(*w, lis, 0.25);
        map += car_voices();
        for (const goc::game::LoopWant& lw : svc.loops())
            EXPECT((lw.entity & 0x80000000u) != 0u);   // cell / site nodes only
    }
    EXPECT_EQ(map, 0);
    // Back on the street the owner pass lists the car again.
    lis.map_view = false;
    int again = 0;
    for (int t = 0; t < 4; ++t) {
        (void)svc.update(*w, lis, 0.25);
        again += car_voices();
    }
    EXPECT(again > 0);
}

// ---- ----------------------------------------------------------------------

// 0x4EB9C0: the armed press reaches 0x4EB730 only with the pointer on the client (this[37] == 9)
// and no drag (this[35]); the footprint follows only there too.
GOC_TEST(uirest_city_plan_armed_press_needs_the_client_and_no_drag) {
    using goc::game::ui::CityPlanWindow;
    const goc::core::CityGrid grid = uirest_grid(40, 32);
    goc::game::AppAssets assets;
    CityPlanWindow w(assets);
    w.open(grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, 4);
    w.toggle_footprint(false);
    EXPECT(w.footprint_armed());
    int wx = 0, wy = 0;
    // Before any tick: the client is the open's (hit 9 exists from the ctor).
    EXPECT(w.click(grid, 300.0f, 200.0f, 1, wx, wy) == CityPlanWindow::Press::OpenStreet);
    // Past the client's right edge (the frame) and below its bottom: nothing.
    EXPECT(w.click(grid, 637.0f, 200.0f, 1, wx, wy) == CityPlanWindow::Press::None);
    EXPECT(w.click(grid, 300.0f, 478.0f, 1, wx, wy) == CityPlanWindow::Press::None);
    // An RMB drag in progress: nothing.
    w.tick(grid, 0.016, 300.0f, 200.0f, true, 640, 480, 1);
    EXPECT(w.drag_active());
    EXPECT(w.click(grid, 300.0f, 200.0f, 1, wx, wy) == CityPlanWindow::Press::None);
    w.tick(grid, 0.016, 300.0f, 200.0f, false, 640, 480, 1);
    EXPECT(!w.drag_active());
    EXPECT(w.click(grid, 300.0f, 200.0f, 1, wx, wy) == CityPlanWindow::Press::OpenStreet);
}

// 0x754E30: the same gates on the Rooftop's armed press 0x753FD0.
GOC_TEST(uirest_rooftop_armed_press_needs_the_client_and_no_drag) {
    using goc::game::ui::RooftopWindow;
    const goc::core::CityGrid grid = uirest_grid(40, 32);
    goc::game::AppAssets assets;
    RooftopWindow w(assets);
    w.open(grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, false);
    w.toggle_footprint();
    int wx = 0, wy = 0;
    EXPECT(w.click(300.0f, 200.0f, 1, wx, wy));
    EXPECT(!w.click(637.0f, 200.0f, 1, wx, wy));
    EXPECT(!w.click(300.0f, 478.0f, 1, wx, wy));
    w.tick(grid, 0.016, 300.0f, 200.0f, true, 640, 480, 1);
    EXPECT(w.drag_active());
    EXPECT(!w.click(300.0f, 200.0f, 1, wx, wy));
    w.tick(grid, 0.016, 300.0f, 200.0f, false, 640, 480, 1);
    EXPECT(w.click(300.0f, 200.0f, 1, wx, wy));
}

// ---- --------------------------------------------------------------------

// 0x4A9DA0 @0x4A9DCB reads the class byte +0xA: the gang's command (class 30, the recode's raw-31
// boss) follows nobody, so his window keeps his own position while he rides; a lieutenant (raw 28,
// type 31 = class 31) with his own +0xC0 follows himself; a hood (29) follows his +0xBC
// (head_index1), not the live squad link.
GOC_TEST(uirest_watch_follow_reads_the_class_byte) {
    using goc::game::ui::WatchWindows;
    std::vector<goc::core::Entity> all;
    all.push_back(uirest_person(31));   // 0 the gang's command, rides car 4
    all.push_back(uirest_person(28));   // 1 lieutenant (class 31), own team, rides car 5
    all[1].type_index = 31;
    all.push_back(uirest_person(29));   // 2 hood: +0xBC = 1, no squad link
    all.push_back(uirest_person(29));   // 3 hood: squad link 1, +0xBC = 0
    goc::core::Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    all.push_back(car);   // 4
    all.push_back(car);   // 5
    all[0].aboard = true;
    all[0].vehicle_index1 = 5;
    all[1].aboard = true;
    all[1].vehicle_index1 = 6;
    all[2].head_index1 = 2;
    all[3].squad_leader1 = 2;
    goc::core::GangCommands cmd{1, 0, 0, 0};
    EXPECT_EQ(WatchWindows::commanded_index1(all, 0, &cmd), 0u);
    EXPECT_EQ(WatchWindows::follow_target(all, 0, &cmd), std::size_t{0});   // not the car
    EXPECT_EQ(WatchWindows::commanded_index1(all, 1, &cmd), 2u);
    EXPECT_EQ(WatchWindows::follow_target(all, 1, &cmd), std::size_t{5});
    EXPECT_EQ(WatchWindows::follow_target(all, 2, &cmd), std::size_t{5});   // +0xBC's car
    EXPECT_EQ(WatchWindows::commanded_index1(all, 3, &cmd), 0u);           // no +0xBC
    EXPECT_EQ(WatchWindows::follow_target(all, 3, &cmd), std::size_t{3});
    // A lieutenant listed under another team (+0xC0 not himself) takes his +0xBC.
    all[1].crew_leader_index1 = 3;
    all[1].head_index1 = 3;
    EXPECT_EQ(WatchWindows::commanded_index1(all, 1, &cmd), 3u);
}

// ---- -----------------------------------------------------------------------

// 0x5C2780: German (dword_902860 == 7) PeopleSprites2.dat / PeopleSprites4.dat (< 24 MiB), else
// PeopleSprites.dat / PeopleSprites3.dat (< 24 MiB); the name strings at 0x7A4B68 / 0x7A4B38 /
// 0x7A4BC8 / 0x7A4B98. The German bank parses with the same loader and the same table shape.
GOC_TEST(uirest_people_bank_by_host_language) {
    using goc::game::people_bank_file;
    EXPECT_EQ(people_bank_file(true, true).addr, 0x7A4B68u);
    EXPECT(std::string(people_bank_file(true, true).name) == "graphics\\PeopleSprites2.dat");
    EXPECT_EQ(people_bank_file(true, false).addr, 0x7A4B38u);
    EXPECT(std::string(people_bank_file(true, false).name) == "graphics\\PeopleSprites4.dat");
    EXPECT_EQ(people_bank_file(false, true).addr, 0x7A4BC8u);
    EXPECT(std::string(people_bank_file(false, true).name) == "graphics\\PeopleSprites.dat");
    EXPECT_EQ(people_bank_file(false, false).addr, 0x7A4B98u);
    EXPECT(std::string(people_bank_file(false, false).name) == "graphics\\PeopleSprites3.dat");
    // A fresh AppAssets is the non-German host (tests and tools never read the host).
    goc::game::AppAssets assets;
    EXPECT(!assets.host_german);
    EXPECT_EQ(assets.people_file.addr, 0x7A4BC8u);
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    auto pp = vfs.resolve("Graphics/game.pal");
    auto de = vfs.resolve("Graphics/PeopleSprites2.dat");
    auto en = vfs.resolve("Graphics/PeopleSprites.dat");
    if (!pp || !de || !en) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc(pp->string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto a = goc::assets::PeopleBank::load(de->string(), *pal);
    auto b = goc::assets::PeopleBank::load(en->string(), *pal);
    EXPECT(a.has_value() && b.has_value());
    if (!a || !b) return;
    EXPECT_EQ(a->type_count(), b->type_count());
    EXPECT_EQ(a->anim_count(), b->anim_count());
    std::printf("  PeopleSprites2: %zu types, %zu anims, %zu sprites (PeopleSprites %zu)\n",
                a->type_count(), a->anim_count(), a->sprite_count(), b->sprite_count());
}
