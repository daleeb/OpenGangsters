// L20: (retail has no scout-reveal toast) and (retail files no
// week-end / case / new-mayor telegram). Retail anchors: 0x4DD1B0 / 0x5256E0 / 0x4CE760 case 3 / 0x4C63E0
// only set known bits; Message_Enqueue 0x481C20 is reached only from the twelve Msg_* builders.
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/window_stack.h"
#include "test_framework.h"
#include "world_tables.h"

using goc::game::ui::WindowId;
namespace fs = std::filesystem;

namespace {
std::optional<goc::core::World> w20_load(const char* scene) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) return std::nullopt;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}
}  // namespace

GOC_TEST(w51l20_576_window_stack_has_no_reveal_toast) {
    EXPECT_EQ(static_cast<int>(goc::game::ui::kWindowCount), 11);
    // WindowId::Quit is now the last enumerator; the reveal-toast slot is gone from the z-order.
    EXPECT_EQ(static_cast<int>(WindowId::Quit), 10);
    for (const WindowId id : goc::game::ui::kInitialZ) EXPECT(static_cast<int>(id) <= 10);
}
// The 0x60C590 composer (reached by the twelve telegram builders through 0x401BEA).
GOC_TEST(w51l20_567_building_arm_alley_unknown_and_street_fallthrough) {
    auto w = w20_load("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGrid& g = const_cast<goc::core::CityGrid&>(*w->grid());
    const std::uint32_t W = g.width(), H = g.height();
    int alley = 0, road = 0;
    for (std::uint32_t r = 0; r < 5 * H && (!alley || !road); ++r)
        for (std::uint32_t c = 0; c < 5 * W && (!alley || !road); ++c) {
            const goc::core::Cell* k = g.at(c, r);
            if (!k) continue;
            if (k->type == 12 && !alley) {
                ++alley;
                EXPECT_EQ(w->telegram_location_60c590(static_cast<int>(c), static_cast<int>(r)),
                          std::string("Alley"));
            } else if (k->type == 0 && !road) {
                ++road;   // a road cell goes to the street arm (the 0x70A8A0-style grammar)
                EXPECT_EQ(w->telegram_location_60c590(static_cast<int>(c), static_cast<int>(r)),
                          w->location_text(static_cast<int>(c), static_cast<int>(r)));
            }
        }
    EXPECT(road == 1);
    // Off-map: the recode keeps "Unknown" (retail leaves the builder's buffer untouched).
    EXPECT_EQ(w->telegram_location_60c590(-1, 3), std::string("Unknown"));
    EXPECT_EQ(w->telegram_location_60c590(5 * static_cast<int>(W), 3), std::string("Unknown"));
}

GOC_TEST(w51l20_567_type1_centre_unknown_and_type2_unknown_until_known) {
    auto w = w20_load("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    wire_app_economics_table(*w);
    goc::core::CityGrid& g = const_cast<goc::core::CityGrid&>(*w->grid());
    bool t1 = false, t2 = false;
    for (std::uint32_t r = 0; r < 5 * g.height() && !(t1 && t2); ++r)
        for (std::uint32_t c = 0; c < 5 * g.width() && !(t1 && t2); ++c) {
            goc::core::Cell* k = g.at_mutable(c, r);
            if (!k || (k->master_col != 0xFFFF && k->master_row != 0xFFFF)) continue;
            if (k->type == 1 && c % 5 == 2 && r % 5 == 2 && !t1) {
                t1 = true;
                k->known_mask = 0;
                EXPECT_EQ(w->telegram_location_60c590(static_cast<int>(c), static_cast<int>(r)),
                          std::string("Unknown"));
            } else if (k->type == 2 && !t2) {
                t2 = true;
                k->known_mask = 0;
                EXPECT_EQ(w->telegram_location_60c590(static_cast<int>(c), static_cast<int>(r)),
                          std::string("Unknown"));
            }
        }
}

GOC_TEST(w51l20_567_street_arm_edge_band_writes_through_the_alias) {
    auto w = w20_load("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGrid& g = const_cast<goc::core::CityGrid&>(*w->grid());
    if (g.width() != 40 || g.height() != 32) { std::printf("  (skipped: not 40x32)\n"); return; }
    const auto& sv = g.street_names_vertical();
    const auto& sh = g.street_names_horizontal();
    const std::size_t blk = 39u + 3u * 40u;   // cq 39, rq 3
    const std::uint32_t saved = g.block_zone(blk);
    g.set_block_zone(blk, 0);
    // cr 3, rr 0: v13 = 40 -> "On the corner of C(40) & R(3)" (0x60C590 pL825-pL830).
    EXPECT_EQ(w->location_text(39 * 5 + 3, 3 * 5 + 0),
              "On the corner of " + sv[40] + " & " + sh[3]);
    g.set_block_zone(blk, saved);
    const std::size_t blk2 = 5u + 31u * 40u;   // cq 5, rq 31
    const std::uint32_t saved2 = g.block_zone(blk2);
    g.set_block_zone(blk2, 0);
    // cr 2, rr 3: v16 = 32; the R(33) gate read aliases C(0), non-null (pL818-pL823).
    EXPECT_EQ(w->location_text(5 * 5 + 2, 31 * 5 + 3),
              "On " + sh[32] + " between " + sv[5] + " & " + sv[6]);
    g.set_block_zone(blk2, saved2);
}
