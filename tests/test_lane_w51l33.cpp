// L33 (render_audio): pins (bit 14), (the 640 percents, no
// 600 px floor), (single-level kept cells draw no cap, signed byte +6), (the van
// is an aux vehicle), (the churned Lot's slab), (stand rows / facing 0 at the
// resets) and (the facing arm follows the row).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/move/vehicle_aux.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::present::Camera;
using goc::present::IsoView;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

Cell* tall_master(goc::core::World& w) {
    for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.levels.size() < 3 || c.levels.size() > 5 || c.works_weeks > 0) continue;
        if (c.fine_col % 5 < 1 || c.fine_col % 5 > 3 || c.fine_row % 5 < 1 || c.fine_row % 5 > 3)
            continue;
        return &c;
    }
    return nullptr;
}

}  // namespace

// ---- 0x72BA90 (35 / 35 at a 640-wide screen), no 600 px floor ----------

GOC_TEST(w51_529_percents_640) {
    Camera cam;
    cam.set_focus(10000.0f, 500.0f);   // map point X = 10000, Y = 549
    Camera::ComposeWindow win;
    win.view_w = 640;
    win.view_h = 480;
    win.client_w = 632;
    win.client_h = 431;
    cam.set_compose_window(win);
    // fNear = 480 * 35 / 100 = 168, fFar = 168 + 480 = 648; scrollX = 10000 - 316 = 9684,
    // scrollY = 549 - 215 - 48 = 286; nY = 502, fY = 982, c = (9684 + 320) / 2 = 5002.
    const IsoView::CutWedge w = IsoView::cut_wedge(cam, 640, 480);
    EXPECT_EQ(w.u_near, 5002 - 502);
    EXPECT_EQ(w.v_near, 5002 + 502);
    EXPECT_EQ(w.u_far, 5002 - 982);
    EXPECT_EQ(w.v_far, 5002 + 982);
    // 1024 wide stays 45 / 10 (u5_cut_wedge_integers_match_retail).
}

GOC_TEST(w51_529_no_600_floor) {
    Camera bare;   // unset window: the frame is the street window
    bare.set_focus(10000.0f, 500.0f);
    const IsoView::CutWedge w = IsoView::cut_wedge(bare, 640, 480);
    EXPECT_EQ(w.u_near, 5002 - 502);
    EXPECT_EQ(w.v_far, 5002 + 982);
}

// ---- 0x5C7430 L448 -------------------------------------------------

GOC_TEST(w51_532_byte6_signed_and_keep_predicate) {
    Cell c;
    c.type = 1;
    c.fine_col = 2;
    c.fine_row = 2;   // a core sub-cell of its block
    c.ground_overlay = 0x00;   // byte +6 >= 0: special, keeps its own level 0
    EXPECT_EQ(IsoView::cut_single(c, 1, false, false), IsoView::kCutKeepOwn);
    c.ground_overlay = 0x80;   // signed negative: not special, the stub swap
    EXPECT_EQ(IsoView::cut_single(c, 1, false, false), 1);
    c.ground_overlay = 0xFF;
    EXPECT_EQ(IsoView::cut_single(c, 1, false, false), 1);
    c.fine_col = 0;
    c.fine_row = 0;   // a non-core sub-cell keeps its own record: v114 == 1, no cap
    EXPECT_EQ(IsoView::cut_single(c, 1, false, false), IsoView::kCutKeepOwn);
    EXPECT(IsoView::cut_single_keep(1));
    EXPECT(IsoView::cut_single_keep(IsoView::kCutKeepOwn));
    EXPECT(!IsoView::cut_single_keep(-1));
    EXPECT(!IsoView::cut_single_keep(2));
}

// ---- the van (raw tag 12, subtype 0xC) steps its door parts like a car ---------

GOC_TEST(w51_533_van_is_an_aux_vehicle) {
    Entity e;
    e.kind = goc::core::EntityKind::Vehicle;
    for (const int tag : {12, 13, 14}) {
        e.raw_tag = static_cast<std::uint8_t>(tag);
        EXPECT(goc::core::aux_vehicle(e));
    }
    for (const int tag : {8, 9, 10, 11, 15}) {
        e.raw_tag = static_cast<std::uint8_t>(tag);
        EXPECT(!goc::core::aux_vehicle(e));
    }
}

// ---- 0x5D7FA0 @0x5D7FE2 reads the anim row's facing count ----------------------

GOC_TEST(w51_539_row_facings_reads_the_row) {
    goc::core::MovementSystem m;
    Entity e;
    e.anim_id = 3;
    EXPECT_EQ(m.row_facings(e), 8);   // no bank: shoot_row_shape's fallback
    goc::core::AnimBankShape bank(6);
    bank[3].resize(16);
    bank[5].resize(8);
    m.set_anim_shapes(bank);
    EXPECT_EQ(m.row_facings(e), 16);
    e.anim_id = 5;
    EXPECT_EQ(m.row_facings(e), 8);
    e.anim_id = 200;   // out of the bank
    EXPECT_EQ(m.row_facings(e), 8);
    // 96 px east: the 16 arm lands on t16[+16] = 10, the 8 arm on t8 east = 5.
    std::uint8_t f16 = 0, f8 = 0, flip = 0;
    goc::core::MovementSystem::face_toward(96, 0, 16, f16, flip);
    goc::core::MovementSystem::face_toward(96, 0, 8, f8, flip);
    EXPECT_EQ(static_cast<int>(f16), 10);
    EXPECT_EQ(static_cast<int>(f8), 5);
}

// ---- the stand block -------------------------------------------------------

GOC_TEST(w51_538_stand_block_remaps_and_zeroes) {
    goc::core::MovementSystem m;
    Entity e;
    e.action = 1;
    e.anim_id = 7;
    e.facing = 5;
    e.frame = 9;
    m.stand_block(e, false, false);   // no table loaded: the action alone
    EXPECT_EQ(static_cast<int>(e.action), 2);
    EXPECT_EQ(static_cast<int>(e.facing), 5);
    EXPECT_EQ(static_cast<int>(e.frame), 9);
    m.stand_block(e, true, true);
    EXPECT_EQ(static_cast<int>(e.facing), 0);
    EXPECT_EQ(static_cast<int>(e.frame), 0);
}

// ---- bit 14 ---------------------------------------------------------------------

GOC_TEST(w51_528_redress_sets_bit14_states_1_2_and_clears_at_count_end) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* c = tall_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w->grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w->entities());
    fc.econ = const_cast<goc::data::EconState*>(w->econ_state());
    fc.economy = w->economy();
    fc.justice = &w->justice();
    goc::core::DefaultRng rng(7);
    EXPECT(!c->works_bit14);
    for (const int st : {0, 4}) {   // no setter outside states 1 / 2 (3 is the ruin re-skin)
        c->works_state = static_cast<std::uint8_t>(st);
        w->fire().redress_block(fc, c->fine_col, c->fine_row, rng);
        EXPECT(!c->works_bit14);
    }
    for (const int st : {1, 2}) {
        c->works_bit14 = false;
        c->works_state = static_cast<std::uint8_t>(st);
        const std::uint32_t before = rng.next_u32();
        goc::core::DefaultRng a(11), b(11);
        w->fire().redress_block(fc, c->fine_col, c->fine_row, a);
        EXPECT(c->works_bit14);
        EXPECT_EQ(a.next_u32(), b.next_u32());   // the 1-2 arm draws no random numbers
        (void)before;
    }
    // The works count reaching 0 clears the bit (0x527640 L81).
    c->works_weeks = 1;
    std::vector<goc::core::GangDef> gangs;
    goc::core::works_tick_cell(*c, gangs, nullptr);
    EXPECT_EQ(static_cast<int>(c->works_weeks), 0);
    EXPECT(!c->works_bit14);
}

GOC_TEST(w51_528_bit14_gocs_round_trip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* c = tall_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const std::size_t idx = static_cast<std::size_t>(c - w->grid()->cells().data());
    c->works_bit14 = true;
    const std::string tmp = std::string(GOC_GAME_ROOT).empty() ? "w51l33_b14.sav" : "w51l33_b14.sav";
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp, nullptr));
    c->works_bit14 = false;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp, nullptr));
    EXPECT(w->grid()->cells()[idx].works_bit14);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- the churned Lot's slab lasts until the Lot is replaced ---------------------

GOC_TEST(w51_537_slab_clears_only_at_a_count_end) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    std::size_t a = cells.size(), b = cells.size();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        if (c.type != 1 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (a == cells.size()) a = i;
        else { b = i; break; }
    }
    EXPECT(a < cells.size() && b < cells.size());
    if (a >= cells.size() || b >= cells.size()) return;
    // a: a churned Lot (count 0, mask 1); b: a Lot whose count steps 1 -> 0 this week.
    cells[a].tile_skip_mask = 1;
    cells[a].works_weeks = 0;
    cells[b].tile_skip_mask = 1;
    cells[b].works_weeks = 1;
    cells[b].works_state = 4;
    w->debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(cells[a].tile_skip_mask), 1);   // no reveal point reached it
    EXPECT_EQ(static_cast<int>(cells[b].works_weeks), 0);
    EXPECT_EQ(static_cast<int>(cells[b].tile_skip_mask), 0);   // 0x558EC0 -> 0x726670 L39
    w->debug_run_fire_week();
    w->debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(cells[a].tile_skip_mask), 1);   // and it stays
}
