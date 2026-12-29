// The faults players reported on 1.6, and what a gang's people leave behind.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/police/fbi_pool.h"
#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/rooftop_window.h"
#include "game/world_queries.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
using goc::core::Cell;
using rev3::BookRig;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;
namespace ui = goc::game::ui;

constexpr const char* kSkip = "  (skipped: install or Scene1 absent)\n";

goc::game::Selection picked(BookRig& r, const Cell& c) {
    goc::game::Selection s;
    s.active = true;
    s.fc = c.fine_col;
    s.fr = c.fine_row;
    if (const auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, c.fine_col, c.fine_row, r.world.economy()))
        s.info = *info;
    return s;
}

const Cell* place(const BookRig& r, int type) {
    for (const Cell& c : r.world.grid()->cells())
        if (c.type == type && c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return nullptr;
}
}  // namespace

// B02: 0x6B4BC0: whoever runs the place is shown, the shopkeeper of a place nobody knows too.
GOC_TEST(b02_the_window_shows_the_shopkeeper) {
    BookRig r("b02");
    if (!r.load() || !r.assets.pal) { std::printf(kSkip); return; }
    std::vector<goc::core::Entity> asked;
    const std::vector<std::size_t> roster;
    ui::BizPopupWindow w(*r.ctx, *r.wq, r.cues, [&](const goc::core::Entity& e) {
        asked.push_back(e);
        return ui::book::popup_portrait(r.st, r.assets, e, ui::book::face_seed_bias(r.world), &r.world);
    }, roster);
    int shops = 0, faces = 0, named = 0, unknown = 0;
    for (const Cell& c : r.world.grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.occupied || c.runner_gang >= 0) continue;
        ++shops;
        const goc::game::Selection s = picked(r, c);
        const auto o = w.occupier_of(s, &c);
        if (!o.shown) continue;
        ++faces;
        unknown += !c.known_to(r.human());
        int ink = 0;
        const std::string line = w.header_text(s, ink);
        named += !line.empty() && line == o.keeper_name;
        EXPECT(o.keeper.has_value());
        const auto again = w.occupier_of(s, &c);   // the same man every time
        EXPECT(again.keeper && o.keeper && again.keeper->id == o.keeper->id && again.keeper->face_bits == o.keeper->face_bits);
        if (faces == 1) {
            goc::present::Framebuffer fb;
            fb.w = 640;
            fb.h = 480;
            fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{});
            goc::present::Camera cam;
            goc::game::Selection sel = s;
            goc::game::FrameContext fc{fb, cam, 1, sel};
            w.layout(fc);
            w.draw(fc);
            EXPECT(!asked.empty() && asked.back().id == o.keeper->id);
            EXPECT(ui::book::popup_portrait(r.st, r.assets, *o.keeper, ui::book::face_seed_bias(r.world), &r.world) != nullptr);
        }
    }
    std::printf("  %d shops of nobody's gang, %d with a face, %d named, %d of them unknown to the player\n", shops, faces, named, unknown);
    EXPECT(shops > 100 && faces == shops && named == faces && unknown > 0);
}

// B05: 0x6B1840 calls 0x6B4BC0 for shops, offices and lots alone: nobody "runs" a public building, a home or an alley.
GOC_TEST(b05_no_owner_line_where_nobody_owns) {
    BookRig r("b05");
    if (!r.load()) { std::printf(kSkip); return; }
    const std::vector<std::size_t> roster;
    ui::BizPopupWindow w(*r.ctx, *r.wq, r.cues,
                         [](const goc::core::Entity&) { return static_cast<const goc::assets::Sprite*>(nullptr); }, roster);
    int seen = 0;
    for (const int type : {6, 8, 10, 12}) {
        const Cell* c = place(r, type);
        if (!c) continue;
        ++seen;
        const goc::game::Selection s = picked(r, *c);
        EXPECT(!w.occupier_of(s, c).line);
        for (const auto& l : w.body_rows_for(s, c)) EXPECT(l.text.find("running this place") == std::string::npos);
    }
    const Cell* shop = place(r, 3);
    EXPECT(shop && w.occupier_of(picked(r, *shop), shop).line);
    std::printf("  %d kinds of place\n", seen);
    EXPECT(seen >= 2);
}

// B03: 0x4FE990: under the head, every agent of the details and of the pool.
GOC_TEST(b03_the_fbi_list_names_the_agents) {
    BookRig r("b03");
    if (!r.load()) { std::printf(kSkip); return; }
    const goc::core::FbiState& fbi = r.world.justice().fbi();
    std::size_t agents = fbi.pool.size();
    for (const auto& d : fbi.details) agents += 1 + d.men.size();
    const auto rows = ui::book::clipboard_people(r.bx(), 10);
    std::printf("  %zu agents, %zu rows\n", agents, rows.size());
    EXPECT(agents > 0);
    EXPECT_EQ(rows.size(), agents + 1);
    for (const auto& row : rows) EXPECT(!row.text.empty());
}

// B04: 0x754420 / 0x754570: a press on a roof names the place, a press on the plate or a double click opens its window.
GOC_TEST(b04_a_roof_can_be_clicked) {
    BookRig r("b04");
    if (!r.load()) { std::printf(kSkip); return; }
    const goc::core::CityGrid& g = *r.world.grid();
    const Cell* shop = place(r, 3);
    EXPECT(shop != nullptr);
    if (!shop) return;
    ui::RooftopWindow roof{r.assets};
    roof.open(g, shop->fine_col * 96 + 48, shop->fine_row * 96 + 48, 1024, 768, 1, false);
    const auto name = [&](int fc, int fr) {
        const Cell* c = g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
        const Cell* m = c ? goc::game::resolve_master(g, *c) : nullptr;
        return m && static_cast<std::int8_t>(m->kind_code) > 0 ? r.wq->rooftop_chip_text(*m) : std::string();
    };
    // The window's own picture of the cell: the map starts below the strip.
    const int cell = goc::present::RooftopView::kCell;
    const float x = static_cast<float>(shop->fine_col * cell + cell / 2 - roof.cam_x() + ui::RooftopWindow::kOriginX);
    const float y = static_cast<float>(shop->fine_row * cell + cell / 2 - 2 - roof.cam_y() + ui::RooftopWindow::kOriginY +
                                       ui::RooftopWindow::kStripH);
    int fc = -1, fr = -1;
    EXPECT(roof.plate().empty());
    EXPECT(!roof.plate_input(g, x, y, 1, true, true, false, name, fc, fr));
    EXPECT(roof.plate() == name(shop->fine_col, shop->fine_row));
    roof.plate_input(g, x, y, 1, false, false, false, name, fc, fr);
    EXPECT(roof.plate_input(g, x, y, 1, true, true, true, name, fc, fr));   // the double click
    EXPECT(fc == shop->fine_col && fr == shop->fine_row);
    EXPECT(roof.plate().empty());
    roof.plate_input(g, x, y, 1, false, false, false, name, fc, fr);
    EXPECT(!roof.plate_input(g, x, y, 1, true, true, false, name, fc, fr));
    roof.plate_input(g, x, y, 1, false, false, false, name, fc, fr);
    fc = fr = -1;
    EXPECT(roof.plate_input(g, x, y - 8.0f, 1, true, true, false, name, fc, fr));   // the plate, above the pointer
    EXPECT(fc == shop->fine_col && fr == shop->fine_row);
}

namespace {
int stock(const World& w) {
    int n = 0;
    for (int s = 0; s < World::kArmorySlots; ++s) n += w.armory(0)[s];
    return n;
}
std::size_t booked(const World& w, std::size_t unit) {
    std::size_t n = 0;
    for (const auto& c : w.week_plan(0).entries) n += c.unit_index1 == unit + 1;
    return n;
}
void book(World& w, std::size_t unit) {
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = o.dest_row = 40;
    w.plan_append(0, unit, o);
}
}  // namespace

// B10, B29: 0x48D8F0 gives a killed or demoted lieutenant's arms and cars back to the gang (0x48D170, 0x4A4610), and his
// booked orders (+0x200) go with him.
GOC_TEST(b10_a_lieutenants_stock_goes_back_to_the_gang) {
    for (const bool killed : {true, false}) {
        BookRig r(killed ? "b10k" : "b10d");
        if (!r.load()) { std::printf(kSkip); return; }
        World& w = r.world;
        w.enter_planning();
        const auto tabs = goc::core::command_tabs(w, 0);
        EXPECT(!tabs.empty());
        if (tabs.empty()) return;
        const std::size_t lt = tabs[0];
        const auto l1 = static_cast<std::uint32_t>(lt) + 1;
        for (int k = 0; k < 6; ++k) w.res_apply(29, l1, k, 0);
        for (int k = 0; k < 3; ++k) w.res_apply(33, l1, k, 0);
        int guns = 0;
        for (const auto n : w.entities().all()[lt].lt_armory) guns += n;
        const auto cars = static_cast<int>(w.car_list(0, l1).size());
        const int had = stock(w), garage = w.garage_car_count(0);
        EXPECT(guns > 0);
        book(w, lt);
        EXPECT_EQ(booked(w, lt), std::size_t{1});
        if (killed) EXPECT(w.card_kill(lt));
        else EXPECT(w.demote_lieutenant(lt) >= 0);
        std::printf("  %s: %d guns and %d cars of his; stock %d -> %d, garage %d -> %d\n", killed ? "killed" : "demoted", guns,
                    cars, had, stock(w), garage, w.garage_car_count(0));
        EXPECT_EQ(stock(w), had + guns);
        EXPECT_EQ(w.garage_car_count(0), garage + cars);
        EXPECT_EQ(booked(w, lt), std::size_t{0});
    }
}

// B11: 0x6D8360 @0x6D8382: the command's accountant / lawyer is nobody once he is dead.
GOC_TEST(b11_a_killed_accountant_leaves_the_post) {
    BookRig r("b11");
    if (!r.load()) { std::printf(kSkip); return; }
    World& w = r.world;
    w.enter_planning();
    int posts = 0;
    for (const bool lawyer : {false, true}) {
        const auto held = [&] { return lawyer ? w.gangs()[0].attorney_index1 : w.gangs()[0].accountant_index1; };
        const std::uint32_t one = held();
        if (one == 0) continue;
        ++posts;
        EXPECT(w.card_kill(one - 1));
        EXPECT_EQ(held(), 0u);
        EXPECT(!w.entities().all()[one - 1].alive);
    }
    std::printf("  %d posts\n", posts);
    EXPECT(posts > 0);
}
