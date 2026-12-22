// Lane TEAMSCHED round 18 (2026-12-12): Donate's 0x4C56E0(10) men loop and its vt+0x8C stimulus
// (0x4CE040 case 1), and the closing pins of (round 18).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/entity/entity.h"
#include "core/move/movement.h"
#include "core/police/witness.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

std::unique_ptr<World> ts18_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

struct Ts18CountRng final : goc::core::IRng {
    std::uint32_t next_u32() override {
        ++draws;
        return 0;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

// A head and two men of one gang on his +0x114 (head_index1), nobody else linked to him.
bool ts18_crew(World& w, std::size_t& head, std::size_t& m1, std::size_t& m2) {
    auto& all = w.entities_mutable().all_mutable();
    std::vector<std::size_t> ps;
    for (std::size_t i = 0; i < all.size() && ps.size() < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 29 && !all[i].aboard)
            ps.push_back(i);
    if (ps.size() < 3) return false;
    head = ps[0];
    m1 = ps[1];
    m2 = ps[2];
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.head_index1 == head + 1) e.head_index1 = 0;
    all[m1].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[m2].head_index1 = static_cast<std::uint32_t>(head) + 1;
    return true;
}

}  // namespace

// 0x4C56E0 (Donate case 1 passes a2 = 10, @0x4CE186): after the head's walk (his vt+0x80, one
// rand(0x296)), each +0x114 man while a2 > 0 only turns (0x402D2E = 0x5D7E30 with the head's order
// +0x14: facing from the signs of man - dest) and the HEAD's vt+0x80 runs again (one draw each,
// @0x4C5760 -> @0x4C579D); no man is sent walking. Was: the head alone (one draw, no turn).
GOC_TEST(teamsched18_donate_walk_in_turns_the_first_ten_men_and_draws_per_man) {
    auto w = ts18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->reanchor_systems();
    std::size_t head = 0, m1 = 0, m2 = 0;
    EXPECT(ts18_crew(*w, head, m1, m2));
    if (!m2) return;
    auto& all = w->entities_mutable().all_mutable();
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = all[head].fine_col;
    go.dest_row = all[head].fine_row;
    w->orders().clear(head);
    w->orders().assign(head, go);
    Order dest = go;
    dest.dest_col = static_cast<std::uint16_t>(all[head].fine_col + 3);
    dest.dest_row = all[head].fine_row;
    all[m1].fine_col = static_cast<std::uint16_t>(dest.dest_col + 4);   // east of the dest: sign +1
    all[m1].fine_row = dest.dest_row;
    all[m2].fine_col = static_cast<std::uint16_t>(dest.dest_col - 4);   // west: sign -1
    all[m2].fine_row = static_cast<std::uint16_t>(dest.dest_row + 2);   // south: sign +1
    all[m1].facing = 3;
    all[m2].facing = 3;
    w->orders().clear(m1);
    w->orders().clear(m2);
    Ts18CountRng rng;
    EXPECT(w->orders().walk_in_crew_for_pin(head, dest, w->movement(), w->entities_mutable(), rng,
                                            10));
    EXPECT_EQ(rng.draws, 3);   // the head, then once per man
    const auto want = [&](const Entity& m) {
        std::uint8_t f = 0, flip = 0;
        goc::core::MovementSystem::face_toward(
            (m.fine_col > dest.dest_col) - (m.fine_col < dest.dest_col),
            (m.fine_row > dest.dest_row) - (m.fine_row < dest.dest_row),
            w->movement().row_facings(m), f, flip);
        return f;
    };
    EXPECT_EQ(static_cast<int>(all[m1].facing), static_cast<int>(want(all[m1])));
    EXPECT_EQ(static_cast<int>(all[m2].facing), static_cast<int>(want(all[m2])));
    EXPECT(!w->movement().goto_active(m1));
    EXPECT(!w->movement().goto_active(m2));
}

// The same loop once a2 is spent (a man past the tenth): 0x407FD1 drops his goals, 0x407068 aims
// his own walk at the head's dest and HIS vt+0x80 runs - a draw only when he holds an order
// (0x6F65C0 returns on a null +0x54).
GOC_TEST(teamsched18_walk_in_men_past_the_count_walk_themselves) {
    auto w = ts18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->reanchor_systems();
    std::size_t head = 0, m1 = 0, m2 = 0;
    EXPECT(ts18_crew(*w, head, m1, m2));
    if (!m2) return;
    auto& all = w->entities_mutable().all_mutable();
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = all[head].fine_col;
    go.dest_row = all[head].fine_row;
    w->orders().clear(head);
    w->orders().assign(head, go);
    w->orders().clear(m1);
    w->orders().clear(m2);
    Order hold;
    hold.kind = OrderKind::Stand;
    w->orders().assign(m2, hold);   // only the second man holds an order
    Ts18CountRng rng;
    EXPECT(w->orders().walk_in_crew_for_pin(head, go, w->movement(), w->entities_mutable(), rng,
                                            1));
    // head 1 + m1 turned (head's draw) 1 + m2 walks and draws (he has an order) 1.
    EXPECT_EQ(rng.draws, 3);
    Ts18CountRng rng0;
    w->orders().clear(m2);
    EXPECT(w->orders().walk_in_crew_for_pin(head, go, w->movement(), w->entities_mutable(), rng0,
                                            0));
    EXPECT_EQ(rng0.draws, 1);   // nobody holds an order: the head's draw alone
}

// vt+0x8C(dest, 11, 3, 0) (0x4CE040 case 1 @0x4CE1A6, 0x4061E5 -> 0x5DD420) is the per-cell
// stimulus, not an animation: code 11 into the keeper's one pending slot of the building at the
// dest, as Collect's arrival writes it (0x4D0B10 @0x4D0C8E).
GOC_TEST(teamsched18_donate_arrival_sends_the_code_11_stimulus) {
    auto w = ts18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->reanchor_systems();
    Cell* biz = nullptr;
    auto& grid = *const_cast<goc::core::CityGrid*>(w->grid());
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 3 || !c.is_business() || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        biz = &c;
        break;
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    std::size_t donor = 0;
    for (std::size_t i = 0; i < w->entities().all().size(); ++i)
        if (w->entities().all()[i].kind == EntityKind::Person && w->entities().all()[i].alive &&
            w->entities().all()[i].gang == 0 && w->entities().all()[i].raw_tag == 29) {
            donor = i;
            break;
        }
    Order o;
    o.kind = OrderKind::DeliverMoney;
    o.dest_col = biz->fine_col;
    o.dest_row = biz->fine_row;
    w->orders().clear(donor);
    w->orders().assign(donor, o);
    const auto idx = static_cast<std::size_t>(biz - grid.cells().data());
    auto& keeper = w->witnesses().keeper(idx);
    keeper.pending_code = 0;
    keeper.pending1 = 0;
    EXPECT(w->orders().stimulus_11_for_pin(donor, o));
    EXPECT_EQ(static_cast<int>(keeper.pending_code), 11);
    EXPECT_EQ(keeper.pending1, static_cast<std::uint32_t>(donor) + 1);
}
