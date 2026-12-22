// L27 (people_ai-13 / people_ai-14): the AI task ports.
//   Task 54 Attack Robbery 0x73C200 (Patrol batches of 8 / 10, return 2)
//   task 60 Attack GL 0x740100 (the command, its HQ dest, life state -> 2)
//   task 37 Donate's site 0x4B3360
//   hire register 0x6D8D10 (known bit, vt+0x9C, releases nobody)
// (task 6 adopts any non-zero child 14) has no observable difference: 0x676690's first run
// returns 1 or 0 (people_ai-13 spec), so it carries no pin.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/constants.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<World> scene1() {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

auto& gangs_of(World& w) { return const_cast<std::vector<goc::core::GangDef>&>(w.gangs()); }
goc::core::CityGrid& grid_of(World& w) { return *const_cast<goc::core::CityGrid*>(w.grid()); }
auto& people_of(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

int popcount(const std::vector<std::uint8_t>& v) {
    int n = 0;
    for (const std::uint8_t b : v) n += b != 0;
    return n;
}

}  // namespace

// 0x73C200 f.61 / 0x675A30: the known territory in Patrol (14) orders of 8 blocks, crew 2, no cap.
GOC_TEST(w51l27_task54_patrols_known_territory_in_eights) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    for (std::uint32_t y = 0; y < 200; ++y)
        for (std::uint32_t x = 0; x < 200; ++x) {
            Cell* c = grid_of(*w).at_mutable(x, y);
            if (c && c->runner_gang == 0 && c->type >= 1 && c->type <= 10)
                c->known_mask |= static_cast<std::uint8_t>(1u << 2);
        }
    const auto notes = w->debug_plan_attack(2, 0, 54);
    const int known = popcount(w->intel(2, 0).blocks);
    EXPECT(known > 8);   // more than one batch
    int sum = 0;
    for (const auto& n : notes) {
        EXPECT(n.kind == OrderKind::Patrol);
        EXPECT_EQ(static_cast<int>(n.task), 54);
        EXPECT_EQ(static_cast<int>(n.crew), 2);
        EXPECT(n.area_blocks >= 1 && n.area_blocks <= 8);
        sum += n.area_blocks;
    }
    EXPECT_EQ(sum, known);
    EXPECT_EQ(static_cast<int>(notes.size()), (known + 7) / 8);
}

// 0x73C200 f.62 / f.74 / f.87: task 12's rob candidates (block (0, 0)) are batched in tens off a
// bitmap of their blocks, after the known-territory batch.
GOC_TEST(w51l27_task54_rob_candidate_block_is_patrolled) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    Cell* c = nullptr;
    for (std::uint32_t col = 1; col <= 3 && !c; ++col)
        for (std::uint32_t row = 1; row <= 3 && !c; ++row) {
            if (col == 2 && row == 2) continue;
            Cell* x = grid_of(*w).at_mutable(col, row);
            if (!x) continue;
            const Cell keep = *x;
            x->type = 3;
            x->master_col = x->master_row = 0xFFFF;
            x->runner_gang = -1;
            if (w->debug_site_has_door(static_cast<int>(col), static_cast<int>(row))) c = x;
            else *x = keep;
        }
    EXPECT(c != nullptr);
    if (!c) return;
    const auto notes = w->debug_plan_attack(2, 0, 54);
    int block0 = 0;
    for (const auto& n : notes)
        if (n.col == 2 && n.row == 2 && n.area_blocks == 1) ++block0;
    EXPECT(block0 >= 1);
}

// 0x740100: the Kill's target is the rival command, its dest the command's HQ Pos6 (48 / 48),
// crew 4; the command is named aboard, and a dead one plants nothing.
GOC_TEST(w51l27_task60_kill_names_the_command_with_its_hq_dest) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int mode = 0; mode < 3; ++mode) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        auto& gangs = gangs_of(*w);
        const std::size_t a = 3, b = 1;
        const std::uint32_t boss1 = w->designated_boss_index1(b);
        EXPECT(boss1 != 0);
        if (boss1 == 0) return;
        gangs[a].stance[b] = goc::core::kStanceWar;
        Cell* hq = grid_of(*w).at_mutable(static_cast<std::uint32_t>(gangs[b].hq_col),
                                          static_cast<std::uint32_t>(gangs[b].hq_row));
        EXPECT(hq != nullptr);
        if (!hq) return;
        Cell* m = hq;
        if (hq->master_col != 0xFFFF || hq->master_row != 0xFFFF)
            m = grid_of(*w).at_mutable(hq->master_col, hq->master_row);
        m->known_mask |= static_cast<std::uint8_t>(1u << a);
        auto& boss = people_of(*w)[boss1 - 1];
        if (mode == 1) boss.aboard = true;
        if (mode == 2) boss.alive = false;
        const auto notes = w->debug_plan_attack(a, b, 60);
        if (mode == 2) {
            EXPECT(notes.empty());
            continue;
        }
        EXPECT_EQ(notes.size(), 1u);
        if (notes.empty()) continue;
        EXPECT_EQ(notes[0].target_index1, boss1);
        EXPECT_EQ(static_cast<int>(notes[0].col), gangs[b].hq_col);
        EXPECT_EQ(static_cast<int>(notes[0].row), gangs[b].hq_row);
        EXPECT_EQ(static_cast<int>(notes[0].sub_x), 48);
        EXPECT_EQ(static_cast<int>(notes[0].sub_y), 48);
        EXPECT_EQ(static_cast<int>(notes[0].crew), 4);
    }
}

// 0x4B3360: the type-7 cell whose 11 x 11 window holds the FEWEST of the gang's blocks (but
// some), mean land value under 192; ties go to the first in scan order.
GOC_TEST(w51l27_donate_site_picks_the_fewest_owned_blocks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& grid = grid_of(*w);
    const std::uint32_t W = grid.width(), H = grid.height();
    struct Site { std::uint32_t bx, by; Cell* c; };
    std::vector<Site> doors;
    for (std::uint32_t by = 0; by < H; ++by)
        for (std::uint32_t bx = 0; bx < W; ++bx)
            for (std::uint32_t x = 1; x <= 3; ++x)
                for (std::uint32_t y = 1; y <= 3; ++y) {
                    Cell* c = grid.at_mutable(bx * 5 + x, by * 5 + y);
                    // 0x4B3360 asks 0x6071E0 (via 0x4065F0) on the cell itself: that is
                    // CivilianDirector::has_door, not the 0x609CF0 site gate. A block-centre cell
                    // (2, 2) would step west and resolve through 0x5C4610 to its compound's
                    // anchor (0x6071E0), so the staged sites stay off the centre.
                    if (x == 2 && y == 2) continue;
                    if (c && c->type == 7 &&
                        w->civilians().has_door(static_cast<int>(bx * 5 + x),
                                                static_cast<int>(by * 5 + y), w->movement()))
                        doors.push_back({bx, by, c});
                }
    // Two sites whose windows do not meet (more than 10 blocks apart).
    const Site* A = nullptr;
    const Site* B = nullptr;
    for (const Site& s : doors) {
        if (!A) { A = &s; continue; }
        const int dx = std::abs(static_cast<int>(s.bx) - static_cast<int>(A->bx));
        const int dy = std::abs(static_cast<int>(s.by) - static_cast<int>(A->by));
        if (std::max(dx, dy) > 10) { B = &s; break; }
    }
    EXPECT(A != nullptr && B != nullptr);
    if (!A || !B) return;
    const Site a = *A, b = *B;
    // Isolate the two: every other type-7 cell becomes a Lot (a cell that fails the door scan
    // never competes, a centre cell would resolve to an anchor).
    for (std::uint32_t y = 0; y < H * 5; ++y)
        for (std::uint32_t x = 0; x < W * 5; ++x) {
            Cell* c = grid.at_mutable(x, y);
            if (c && c->type == 7 && c != a.c && c != b.c) c->type = 1;
        }
    for (std::uint32_t by = 0; by < H; ++by)
        for (std::uint32_t bx = 0; bx < W; ++bx) {
            for (std::uint32_t k = 0; k < 25; ++k)
                if (Cell* c = grid.at_mutable(bx * 5 + k % 5, by * 5 + k / 5)) c->land_value = 50;
            if (auto* cl = grid.block_claims_mutable(bx, by)) (*cl)[1] = 0;
        }
    // A: three owned blocks (distinct), B: one.
    const auto set_claim = [&](std::uint32_t bx, std::uint32_t by) {
        if (auto* cl = grid.block_claims_mutable(bx, by)) (*cl)[1] = 1;
    };
    set_claim(a.bx, a.by);
    set_claim(a.bx == 0 ? 1 : a.bx - 1, a.by);
    set_claim(a.bx, a.by == 0 ? 1 : a.by - 1);
    set_claim(b.bx, b.by);
    const Cell* pick = w->debug_donate_site(1);
    EXPECT(pick == b.c);   // the fewest (1 < 3)
    // No owned block in a window: not a site.
    grid.block_claims_mutable(b.bx, b.by)->at(1) = 0;
    pick = w->debug_donate_site(1);
    EXPECT(pick == a.c);
    // A rich window (mean land value 192 or more) is refused.
    for (std::uint32_t by = 0; by < H; ++by)
        for (std::uint32_t bx = 0; bx < W; ++bx)
            if (std::abs(static_cast<int>(bx) - static_cast<int>(a.bx)) <= 5 &&
                std::abs(static_cast<int>(by) - static_cast<int>(a.by)) <= 5)
                for (std::uint32_t k = 0; k < 25; ++k)
                    if (Cell* c = grid.at_mutable(bx * 5 + k % 5, by * 5 + k / 5))
                        c->land_value = 255;
    EXPECT(w->debug_donate_site(1) == nullptr);
}

// 0x6D8D10 L31 / L35: the register sets the known bit (it outlives a release) and re-bases the
// +0x20 channel to the class baseline; release nobody (the old gang's slot stays).
GOC_TEST(w51l27_hire_register_known_bit_and_baseline) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (w->gangs()[g].human) human = g;
    EXPECT(human != SIZE_MAX);
    if (human == SIZE_MAX) return;
    const std::size_t i = goctest::hire_test_man(*w, 29);
    EXPECT(i != SIZE_MAX);
    if (i == SIZE_MAX) return;
    const auto& e = w->entities().all()[i];
    EXPECT((e.identity_known_mask & (1u << human)) != 0);
    const int c69 = goc::data::constant_or(w->constants(), 69, 100);
    for (int k = 0; k < 4; ++k) {
        bool turf = false;
        if (w->gangs()[static_cast<std::size_t>(k)].active)
            if (const auto* cl = w->grid()->block_claims(e.fine_col / 5u, e.fine_row / 5u))
                turf = (*cl)[static_cast<std::size_t>(k)] > 0;
        const int want = c69 + e.attitude_hostility[static_cast<std::size_t>(k)] -
                         e.attitude_fear[static_cast<std::size_t>(k)] + (turf ? 0 : 20);
        EXPECT_EQ(static_cast<int>(e.attitude_crime[static_cast<std::size_t>(k)]), want & 0xFF);
    }
}

GOC_TEST(w51l27_hire_register_releases_nobody) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (w->gangs()[g].human) human = g;
    if (human == SIZE_MAX) return;
    std::size_t other = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].accountant_index1 != 0) other = g;
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    const std::uint32_t acct1 = w->gangs()[other].accountant_index1;
    w->debug_list_recruit(human, acct1);
    EXPECT(w->hire_listed(acct1 - 1, World::ListedHire::Pool));
    EXPECT_EQ(w->entities().all()[acct1 - 1].gang, static_cast<int>(human));
    // Retail's register unlinks him from nothing of the old gang.
    EXPECT_EQ(w->gangs()[other].accountant_index1, acct1);
}
