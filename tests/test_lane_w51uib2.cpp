// UIB2: held image (the page's tick / update / draw do not run inside a blocking
// ramp, 0x5D0030 / 0x5CFD20), (the 0x5954E0 type-2 redirect in the area name lookup).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include <optional>
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "game/page_transitions.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::World;
using goc::game::PageTransitions;

namespace {
constexpr double kF = 1.0 / 60.0;
constexpr std::size_t kPx = 16;
}  // namespace

GOC_TEST(w51_374_held_image_frozen_only_inside_a_blocking_ramp) {
    PageTransitions t;
    std::vector<std::uint8_t> img(kPx * 4, 200);
    EXPECT(!t.frozen(kPx));   // idle: the page runs
    t.present_prepare(img.data(), kPx);   // remembered on a free frame
    t.begin(10, [] {});
    EXPECT(t.frozen(kPx));    // fade-out: the held image, no page logic (0x5D0030)
    EXPECT(!t.frozen(kPx + 1));   // a window resize left no image of this size: live frame
    int guard = 0;
    while (!t.at_black() && ++guard < 400) t.tick(kF);
    EXPECT(!t.frozen(kPx));   // Black: an ordinary frame at black
    t.take_pending();
    t.begin_in(7, 2);
    EXPECT(!t.frozen(kPx));   // HoldIn: ordinary frames (0x729CB0 arm counters)
    guard = 0;
    while (t.active() && !t.blocking() && ++guard < 10) t.tick(kF);
    EXPECT(t.blocking());
    EXPECT(t.frozen(kPx));    // the In phase holds the image drawn at the last arm frame
}

GOC_TEST(w51_374_first_in_frame_of_a_page_is_drawn_live) {
    PageTransitions t;
    std::vector<std::uint8_t> img(kPx * 4, 90);
    t.present_prepare(img.data(), kPx);   // the old page's frame
    t.begin_in(5, 0);                     // a front-end page fade-in: no arm frames
    t.tick(kF);
    EXPECT(t.blocking());
    EXPECT(!t.frozen(kPx));               // the new page is drawn once ...
    t.present_prepare(img.data(), kPx);
    EXPECT(t.frozen(kPx));                // ... and that frame is what the ramp holds
}

GOC_TEST(w51_c11_type2_cell_unknown_to_the_player_reads_its_front_tile) {
    World w;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    if (!w.load(secs) || !w.grid()) return;
    std::ifstream ef(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
    if (!ef) return;
    std::vector<std::uint8_t> eraw{std::istreambuf_iterator<char>(ef), std::istreambuf_iterator<char>()};
    const auto edec = goc::data::xtx_decode(eraw);
    auto table = goc::data::EconomicsTable::parse(std::string(edec.begin(), edec.end()));
    if (!table) return;
    w.set_economics_table(&*table);
    int human = -1;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) human = static_cast<int>(g);
    const goc::core::CityGrid& grid = *w.grid();
    int checked = 0;
    for (const goc::core::Cell& c : grid.cells()) {
        if (static_cast<std::int8_t>(c.type) != 2 || !c.premises ||
            c.premises->tile_col == 0xFFFF || c.premises->tile_row == 0xFFFF)
            continue;
        const std::string front = w.news_context_line(c.premises->tile_col, c.premises->tile_row, 1);
        if (front.empty()) continue;
        auto& mc = const_cast<goc::core::Cell&>(c);
        const std::uint8_t old = mc.known_mask;
        mc.known_mask &= static_cast<std::uint8_t>(~(1u << human));
        EXPECT_EQ(w.news_context_line(c.fine_col, c.fine_row, 1), front);   // 0x5954E0
        mc.known_mask = old | static_cast<std::uint8_t>(1u << human);
        EXPECT(w.news_context_line(c.fine_col, c.fine_row, 1) != front || front.empty());
        mc.known_mask = old;
        if (++checked >= 3) break;
    }
    if (!checked) std::printf("  (no type-2 cell with a front link and a named front - skip)\n");
}
