// (render_audio): pins.
//
// (render_audio-11): the el-train carriages step vt+0x38 = 0x725DB0
// (frame advance + the +0x54 bit-7 / bit-0 flicker on their own draws), the
// head's frame from its position (0x52B940), the art rows (head 15,
// carriages 6), the flipped-view bob sign (0x5C8F80), and the GOCS v134
// flicker bytes.
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/rail.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::RailSystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

inline int s16(std::uint16_t v) { return static_cast<int>(static_cast<std::int16_t>(v)); }

void rail_ticks(goc::core::World& w, int n) {
    for (int i = 0; i < n; ++i)
        w.rail_mutable().tick(w.entities_mutable(), *w.grid(), 1);
}

const goc::core::Entity* head_of(const goc::core::World& w) {
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 9) return &e;
    return nullptr;
}

std::vector<const goc::core::Entity*> cars_of(const goc::core::World& w) {
    std::vector<const goc::core::Entity*> v;
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 10) v.push_back(&e);
    return v;
}

}  // namespace

// 0x52B940 0x725DB0: the part-count byte.
GOC_TEST(w51_c16_frame_counts) {
    EXPECT_EQ(RailSystem::frame_count(15, 0, 0), 8);
    EXPECT_EQ(RailSystem::frame_count(15, 0, 7), 8);
    EXPECT_EQ(RailSystem::frame_count(6, 0, 0), 1);
    EXPECT_EQ(RailSystem::frame_count(6, 0, 5), 1);
    EXPECT_EQ(RailSystem::frame_count(99, 0, 0), 1);
}

// 0x52B8C0 / 0x725DB0: a set bit 7 clears with no draw; else bit 7 := d1 & 1,
// bit 0 := (d2 & 7) == 0.
GOC_TEST(w51_c16_flicker_step_latch) {
    int draws = 0;
    std::vector<std::uint32_t> seq;
    const auto d = [&]() { ++draws; const auto v = seq.front(); seq.erase(seq.begin()); return v; };
    std::uint8_t f = 0x81;   // bit 7 and bit 0 set
    RailSystem::flicker_step(f, d);
    EXPECT_EQ(static_cast<int>(f), 0x01);   // bit 7 cleared, bit 0 kept
    EXPECT_EQ(draws, 0);
    seq = {3u, 16u};        // bit 7 := 1, bit 0 := (16 & 7) == 0 -> 1
    RailSystem::flicker_step(f, d);
    EXPECT_EQ(static_cast<int>(f), 0x81);
    EXPECT_EQ(draws, 2);
    f = 0x00;
    seq = {2u, 17u};        // bit 7 := 0, bit 0 := 0
    RailSystem::flicker_step(f, d);
    EXPECT_EQ(static_cast<int>(f), 0x00);
    EXPECT_EQ(draws, 4);
}

// 0x5C8F80 @0x5C91A1-@0x5C922A: unflipped adds the bob, flipped subtracts it.
GOC_TEST(w51_c16_vehicle_y_bias_bob_sign) {
    using goc::present::IsoView;
    EXPECT_EQ(IsoView::vehicle_y_bias(9, false, 1), IsoView::vehicle_y_bias(9, false, 0) + 1);
    EXPECT_EQ(IsoView::vehicle_y_bias(9, true, 1), IsoView::vehicle_y_bias(9, true, 0) - 1);
    EXPECT_EQ(IsoView::vehicle_y_bias(10, false, 1), IsoView::vehicle_y_bias(10, false, 0) + 1);
    EXPECT_EQ(IsoView::vehicle_y_bias(10, true, 1), IsoView::vehicle_y_bias(10, true, 0) - 1);
    EXPECT_EQ(IsoView::vehicle_y_bias(10, false, 0), 0x38 - 0x7B);
    EXPECT_EQ(IsoView::vehicle_y_bias(10, true, 0), 56 - 0x7B);
    EXPECT_EQ(IsoView::vehicle_y_bias(9, false, 0), 0x32 - 0x7B);
    EXPECT_EQ(IsoView::vehicle_y_bias(8, false, 1), 0x34);   // other kinds ignore bob
}

// ctor 0x52B230 L28 (head row 15) / 0x725C50 L25 (carriage row 6): the stock
// scenes and the generated fleet.
GOC_TEST(w51_c16_train_art_rows) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* h = head_of(*w);
    EXPECT(h != nullptr);
    if (h) EXPECT_EQ(static_cast<int>(h->sprite_row), 15);
    const auto cars = cars_of(*w);
    EXPECT_EQ(cars.size(), 4u);
    for (const auto* c : cars) EXPECT_EQ(static_cast<int>(c->sprite_row), 6);
    EXPECT_EQ(w->rail().train_flags54(), 0);   // stock s14: all flicker bits 0
    for (std::size_t k = 0; k < 4; ++k) EXPECT_EQ(w->rail().train_car_flags54(k), 0);
    // generated path (spawn_stock's synth arm on a fresh store)
    goc::core::EntityStore store;
    RailSystem::spawn_stock(store, *w->grid(), /*synth_fleet=*/true);
    int heads = 0, cs = 0;
    for (const auto& e : store.all()) {
        if (e.raw_tag == 9) { ++heads; EXPECT_EQ(static_cast<int>(e.sprite_row), 15); }
        if (e.raw_tag == 10) { ++cs; EXPECT_EQ(static_cast<int>(e.sprite_row), 6); }
    }
    EXPECT_EQ(heads, 1);
    EXPECT_EQ(cs, 4);
}

// The head's frame follows its position (0x52B940) and each
// carriage's flicker latch runs on its own draws; a carriage on row 6 never
// leaves frame 0; the bob mirrors bit 0.
GOC_TEST(w51_c16_head_frame_and_carriage_latch) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int frame_ok = 0, frame_bad = 0, moving = 0, nonzero_car_frame = 0;
    int b7_twice[4] = {0, 0, 0, 0}, b7[4] = {0, 0, 0, 0}, bob[4] = {0, 0, 0, 0};
    int prev[4] = {0, 0, 0, 0};
    int rest_changes = 0;
    for (int t = 0; t < 5000; ++t) {
        rail_ticks(*w, 1);
        const auto* h = head_of(*w);
        const int v = 96 * s16(h->fine_row) + h->sub_y;
        const int n = 8;
        const int r = (v / 6) % n;
        const bool south = w->rail().train_dir() > 0;
        const int want = south ? r : n - r - 1;
        if (static_cast<int>(h->frame) == want) ++frame_ok; else ++frame_bad;
        const bool mv = w->rail().train_state() != 0 && w->rail().train_speed() != 0;
        if (mv) ++moving;
        const auto cars = cars_of(*w);
        for (std::size_t k = 0; k < 4 && k < cars.size(); ++k) {
            if (cars[k]->frame != 0) ++nonzero_car_frame;
            const int f = w->rail().train_car_flags54(k);
            EXPECT_EQ(static_cast<int>(cars[k]->bob), f & 1);
            if (mv && static_cast<int>(k) < w->rail().train_carriages()) {
                if (f & 0x80) ++b7[k];
                if ((f & 0x80) && (prev[k] & 0x80)) ++b7_twice[k];
                if (f & 1) ++bob[k];
            } else if (!mv && f != prev[k]) {
                ++rest_changes;
            }
            prev[k] = f;
        }
    }
    std::printf("  head frame %d ok / %d bad; carriage 0 bit7 %d bob %d (%d moving ticks)\n",
                frame_ok, frame_bad, b7[0], bob[0], moving);
    EXPECT_EQ(frame_bad, 0);
    EXPECT(moving > 1000);
    EXPECT_EQ(nonzero_car_frame, 0);
    EXPECT_EQ(rest_changes, 0);
    for (int k = 0; k < 2; ++k) {   // slots 0 and 1 are in every consist (2..4)
        EXPECT_EQ(b7_twice[k], 0);
        EXPECT(b7[k] > 0 && b7[k] < moving / 2);
        EXPECT(bob[k] > 0 && bob[k] < moving / 2);
    }
}

// GOCS v134: the flicker bytes round-trip; the timeline continues exactly.
GOC_TEST(w51_c16_gocs_flicker_round_trip) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(goc::core::current_save_version(), 301u);   // merge 55: W51L41 v163, W51L29 v165, W51L46 v166, W51L30 v167, W51L47 v169, W51L51 v175, W51POLICE v181, W51L21B v184, W51L504 v186, W51SNITCH v187, W51L368 v189 (header), W51L28B v190, PR5CHIEF v191, PR4LASTWEEK v192, v193, GENCITYFBI v196, W51L500+GAPTRAFFIC v202; gapcity v204; people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    rail_ticks(*w, 1500);
    const std::string path = goctest::temp_fixture("w51_c16_flicker");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    std::array<int, 5> saved{};
    saved[0] = w->rail().train_flags54();
    for (std::size_t k = 0; k < 4; ++k) saved[k + 1] = w->rail().train_car_flags54(k);
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->rail().train_flags54(), saved[0]);
    for (std::size_t k = 0; k < 4; ++k) EXPECT_EQ(w2->rail().train_car_flags54(k), saved[k + 1]);
    std::error_code ec;
    fs::remove(path, ec);
}
