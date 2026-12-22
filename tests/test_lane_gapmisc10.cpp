// Lane gapmisc round 10: (" round 10").
// The squad's order-book weekly: 0x7425E0 @L267-@L279 / @L338-@L349 and the five 0x74AF90 calls at the end
// of 0x56D5E0 (@0x56E4F0-@0x56E6E0).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/police_squad.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderSystem;
using goc::core::SquadList;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A guard squad's head (class 18 on the Guard list, no squad point so the weekly's setPos is not
// made), his order book cleared.
std::size_t guard_head(goc::core::World& w) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const auto& all = ents.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 17 || e.squad_index1 != 0 ||
            !e.on_map())
            continue;
        if (!goc::core::promote_to_squad_head(ents, w.police_squads(), i, SquadList::Guard))
            continue;
        w.orders().clear(i);
        return i;
    }
    return all.size();
}

Order order_of(OrderKind k, std::uint32_t flags, unsigned phase) {
    Order o;
    o.kind = k;
    o.flags = flags;
    o.set_phase(static_cast<std::uint8_t>(phase));
    return o;
}

}  // namespace

// 0x7425E0 @L267-@L279 (and 0x74AF90's first arm): a squad whose order book holds suspended orders
// has its current order deleted and the OLDEST suspended one made current with its phase bits
// cleared; the rest are deleted. 0x568F20 links a suspension in FRONT, so the base order is last.
GOC_TEST(gapmisc10_the_weekly_collapses_a_squads_queue_to_its_oldest_order_7425E0_74AF90) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = guard_head(*w);
    EXPECT(h < w->entities().size());
    if (h >= w->entities().size()) return;
    OrderSystem& os = w->orders();
    os.assign(h, order_of(OrderKind::GuardLocation, 0, 1));
    os.suspend_install(h, order_of(OrderKind::KillPerson, goc::core::kOrderAutoIssued, 0),
                       OrderSystem::SuspendRule::AsIs);
    os.suspend_install(h, order_of(OrderKind::Stand, goc::core::kOrderAutoIssued, 0),
                       OrderSystem::SuspendRule::AsIs);
    const auto* q = os.queue(h);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::Stand);
    EXPECT_EQ(q ? q->pending_count() : 9u, std::size_t{2});
    w->debug_run_police_upkeep();
    q = os.queue(h);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::GuardLocation);
    EXPECT_EQ(q ? q->pending_count() : 9u, std::size_t{0});
    EXPECT_EQ(q && q->current() ? q->current()->phase() : 9u, 0u);
}

// 0x7425E0 @L338-@L349 (kind 1): the kept guard squad's phase and goals are cleared and its done
// bit with them; the Slot's Stop count (the squad's 12000 hold, a goal) goes too.
GOC_TEST(gapmisc10_the_weekly_restarts_a_kept_guard_squad_7425E0_L338) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = guard_head(*w);
    EXPECT(h < w->entities().size());
    if (h >= w->entities().size()) return;
    OrderSystem& os = w->orders();
    os.assign(h, order_of(OrderKind::GuardLocation,
                          goc::core::kOrderDone | goc::core::kOrderSquadWait, 2));
    w->debug_run_police_upkeep();
    const auto* q = os.queue(h);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::GuardLocation);
    if (!q || !q->current()) return;
    EXPECT_EQ(q->current()->phase(), 0u);
    EXPECT((q->current()->flags & goc::core::kOrderDone) == 0);
    EXPECT((q->current()->flags & goc::core::kOrderSquadWait) == 0);
}

// 0x74AF90's second arm (the end of 0x56D5E0): a squad whose current order is the escort (kind 32)
// with nothing queued under it has it deleted.
GOC_TEST(gapmisc10_the_weekly_deletes_a_squads_escort_order_74AF90) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = guard_head(*w);
    EXPECT(h < w->entities().size());
    if (h >= w->entities().size()) return;
    OrderSystem& os = w->orders();
    os.assign(h, order_of(OrderKind::ArrestEscort, goc::core::kOrderPoliceSquad, 1));
    w->debug_run_police_upkeep();
    const auto* q = os.queue(h);
    EXPECT(q == nullptr || !q->has_current());
}

// The kind byte: 0x4616D0 L56 (and 0x462DB0 / 0x4E13F0 / 0x4D9FB0 / 0x49A530) set
// the held man's order's kind byte +0x10 := 0 and empty its goals, or make a new 0x70 order when +0x54 is
// empty; the Stop(0, 12000, holder) is then its only goal and the park (0x516A70) makes it a
// kind 4. A man's own queue (+0x88) is left alone.
GOC_TEST(gapmisc10_a_held_mans_order_is_emptied_to_the_parked_record_4616D0_L56) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& all = w->entities().all();
    std::size_t a = all.size(), b = all.size(), holder = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang < 0 ||
            (e.raw_tag != 29 && e.raw_tag != 31))
            continue;
        if (a == all.size()) a = i;
        else if (b == all.size()) b = i;
    }
    for (std::size_t i = 0; i < all.size() && holder == all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) holder = i;
    EXPECT(a < all.size() && b < all.size() && holder < all.size());
    if (a >= all.size() || b >= all.size() || holder >= all.size()) return;
    OrderSystem& os = w->orders();
    os.clear(a);
    Order go = order_of(OrderKind::GoTo, 0, 1);
    go.dest_col = static_cast<std::uint16_t>(all[a].fine_col + 3);
    go.dest_row = all[a].fine_row;
    os.assign(a, go);
    os.assign(a, order_of(OrderKind::Stand, goc::core::kOrderAutoIssued, 0));   // queued behind
    os.hold_stop12(a, static_cast<std::uint32_t>(holder) + 1);
    const auto* q = os.queue(a);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::GoTo);
    EXPECT_EQ(q ? q->pending_count() : 9u, std::size_t{1});   // the queue stays
    EXPECT(os.stop12_hold_of(a));
    // No order: a new one (0x408003) carries the Stop.
    os.clear(b);
    os.hold_stop12(b, static_cast<std::uint32_t>(holder) + 1);
    q = os.queue(b);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::GoTo);
    EXPECT(os.stop12_hold_of(b));
}
