// Lane gaps1to1 round 14: retail-rule pins (" round 14").
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/rng/draw_trace.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// (0x663EF0): the reserve +0x124 is its own list, walked after the free hoods
// +0x64 and before the +0x1C4 members, the +0x2EC4 walk and the commands: every reserve man updates after
// every city person of the +0x4 group and before every gang command, in the reserve list's order.
GOC_TEST(gaps1to1_r14_reserve_men_update_after_the_city_people_in_list_order) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    const auto& all = w->entities().all();
    const std::vector<std::uint32_t>& res = w->reserve_list();
    std::printf("  %zu reserve men\n", res.size());
    EXPECT(res.size() > 1);
    const std::vector<std::size_t> ord = w->debug_person_update_order();
    std::vector<std::size_t> pos(all.size(), SIZE_MAX);
    for (std::size_t k = 0; k < ord.size(); ++k) pos[ord[k]] = k;
    std::size_t first_cmd = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 30 && pos[i] != SIZE_MAX)
            first_cmd = std::min(first_cmd, pos[i]);
    std::size_t last_city = 0, prev = 0;
    bool first = true;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || pos[i] == SIZE_MAX) continue;
        if (std::find(res.begin(), res.end(), static_cast<std::uint32_t>(i) + 1) != res.end()) continue;
        if (all[i].gang >= 0 && all[i].raw_tag >= 26) continue;   // gang men run later
        if (all[i].raw_tag == 22 || all[i].raw_tag == 21) continue;
        last_city = std::max(last_city, pos[i]);
    }
    for (const std::uint32_t r1 : res) {
        if (r1 == 0 || r1 > all.size() || pos[r1 - 1] == SIZE_MAX) continue;
        EXPECT(pos[r1 - 1] > last_city);
        EXPECT(pos[r1 - 1] < first_cmd);
        if (!first) EXPECT(pos[r1 - 1] > prev);   // the list's order
        prev = pos[r1 - 1];
        first = false;
    }
}

// 0x4D7B90 (vt+0xC8, run by 0x4C5810's walk arm) ends each +0x114 man's copy with his
// vt+0x80 (@0x4D7C28; 0x6F65C0 -> 0x5D7110 L86: rand(0x296), he holds the order now). A head with three men
// on his squad draws three more times in his own update than the same head with none.
GOC_TEST(gaps1to1_r14_the_squad_copy_draws_each_mans_vt80) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t exec_draws[2] = {0, 0};
    for (int variant = 0; variant < 2; ++variant) {
        auto w = world_of("Scene1");
        if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
        auto& all = w->entities_mutable().all_mutable();
        std::size_t head = SIZE_MAX;
        std::vector<std::size_t> men;
        for (std::size_t i = 0; i < all.size() && head == SIZE_MAX; ++i) {
            const Entity& p = all[i];
            if (p.kind == EntityKind::Person && p.alive && p.raw_tag == 28 && p.gang >= 0 && p.gang < 4 &&
                p.squad.empty() && p.squad_leader1 == 0 && w->designated_boss_index1(static_cast<std::size_t>(p.gang)) != i + 1)
                head = i;
        }
        EXPECT(head != SIZE_MAX);
        if (head == SIZE_MAX) return;
        EXPECT(goctest::link_test_man(*w, head));
        const int g = all[head].gang;
        for (std::size_t i = 0; i < all.size() && men.size() < 3; ++i) {
            const Entity& p = all[i];
            if (i != head && p.kind == EntityKind::Person && p.alive && p.gang == g && p.raw_tag == 29 &&
                p.squad.empty() && p.squad_leader1 == 0)
                men.push_back(i);
        }
        EXPECT_EQ(men.size(), 3u);
        if (men.size() != 3) return;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        std::uint16_t dc = 0, dr = 0;
        for (int d = 12; d < 40 && dc == 0; ++d)
            for (int s : {1, -1}) {
                const int c = static_cast<int>(all[head].fine_col) + s * d;
                if (c >= 0 && w->movement().walkable(c, all[head].fine_row)) {
                    dc = static_cast<std::uint16_t>(c);
                    dr = all[head].fine_row;
                    break;
                }
            }
        EXPECT(dc != 0);
        o.dest_col = dc;
        o.dest_row = dr;
        w->orders().clear(head);   // clear() takes him out of any squad: link the men after it
        w->orders().assign(head, o);
        if (variant == 0)
            for (const std::size_t m : men) {
                all[head].squad.push_back(static_cast<std::uint32_t>(m) + 1);
                all[m].squad_leader1 = static_cast<std::uint32_t>(head) + 1;
                all[m].head_index1 = static_cast<std::uint32_t>(head) + 1;
            }
        w->enable_draw_trace(true);
        for (int t = 0; t < 40; ++t) {
            w->clear_draw_trace();
            w->debug_run_ticks(1);
            if (const auto* tr = w->draw_trace())
                for (const auto& d : *tr)
                    if (d.sys == goc::core::DrawSys::Exec && d.actor == head + 1) ++exec_draws[variant];
        }
    }
    std::printf("  head exec draws: squad of 3 = %zu, none = %zu\n", exec_draws[0], exec_draws[1]);
    EXPECT(exec_draws[0] >= exec_draws[1] + 3);
}
