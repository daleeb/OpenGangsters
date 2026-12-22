// Lane misc14 (1.4). Static reads of the retail exe and
// (no retail run); -MISC14.
//
// 0x4C9A60 (the class 28 / 31 notify, vt+0x5C of 0x77EF60 / 0x77E848) has a case 12 (the
// turf odds 0x4C72E0 -> a kind-0 retreat, else a kind-0x1A Kill), but no code in retail sends a
// person code 12: the direct vt+0x5C calls, the queued vt+0x60 (0x4C9A20 onto +0x158, drained
// by 0x4C99D0; 0x5A40C0's +0x48 / +0x4C for the other classes), the tile broadcast vt+0x8C
// (0x5DD420) and the radius broadcast vt+0x88 (0x5DD630 -> vt+0x8C) only ever carry the codes
// 0..7, 9, 0xA, 0xB, 0xD, 0x11..0x19 (every variable code is one of these passed through). The
// recode's street_look_event therefore has no case-12 arm, as retail in practice.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

// The first live person of gang g with class `tag` who is not the command.
std::size_t member_of(const World& w, std::size_t g, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == tag &&
            w.designated_boss_index1(g) != i + 1)
            return i;
    return SIZE_MAX;
}

}  // namespace

// A head on one of case 12's order kinds (0xC Explore here) handed code
// 12 by a rival head keeps his order (no 0x4C72E0 retreat, no kind-0x1A Kill): retail never
// sends the code, so its consumer never runs.
GOC_TEST(misc14_case12_has_no_sender_and_no_consumer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) human = g;
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (g != human && member_of(w, g, 28) != SIZE_MAX) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    const std::size_t lt = member_of(w, human, 28);
    const std::size_t foe = member_of(w, rival, 28);
    EXPECT(lt != SIZE_MAX && foe != SIZE_MAX);
    if (lt == SIZE_MAX || foe == SIZE_MAX) return;
    w.orders().clear(lt);
    Order ex;
    ex.kind = OrderKind::Explore;
    ex.dest_col = w.entities().all()[lt].fine_col;
    ex.dest_row = w.entities().all()[lt].fine_row;
    w.orders().assign(lt, ex, false);
    const auto* q = w.orders().queue(lt);
    EXPECT(q != nullptr && q->current() != nullptr);
    if (!q || !q->current()) return;
    const std::uint32_t gen = q->generation();
    const std::size_t pend = q->pending_count();
    const auto stats = w.street_look_stats();
    w.debug_street_look_event(lt, foe, 12);
    q = w.orders().queue(lt);
    EXPECT(q != nullptr && q->current() != nullptr);
    if (!q || !q->current()) return;
    EXPECT_EQ(static_cast<int>(q->current()->kind), static_cast<int>(OrderKind::Explore));
    EXPECT_EQ(q->generation(), gen);
    EXPECT_EQ(q->pending_count(), pend);
    EXPECT_EQ(w.street_look_stats().event0, stats.event0);
    EXPECT_EQ(w.street_look_stats().event21, stats.event21);
}
