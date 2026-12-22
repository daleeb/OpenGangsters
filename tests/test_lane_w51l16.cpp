// W51L16 pins (orders-3 / orders-4 items).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/move/reporter_patrol.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "game/world_queries.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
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

std::size_t find_gangster(goc::core::World& w, std::size_t skip = SIZE_MAX) {
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (int outdoor = 1; outdoor >= 0; --outdoor) {
        for (int tag : {29, 28, 27, 26, 31}) {
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (i == skip) continue;
                if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
                    continue;
                if (all[i].raw_tag != tag) continue;
                if (outdoor && !mv.walkable(all[i].fine_col, all[i].fine_row))
                    continue;
                // Stage this field man with an employer. The gang number alone
                // does not put a Scene1 extra on the 0x663EF0 walk.
                if (!goctest::link_test_man(w, i)) continue;
                return i;
            }
        }
    }
    return SIZE_MAX;
}

}  // namespace

// Retail has no ransom (0x4D45B0 has no treasury access;
// the 0x5C record ctor 0x4A69F0 has no amount field). A Kidnap carrying a
// stale Order.money (an old save) registers custody with no money moving.
GOC_TEST(w51_049_kidnap_custody_moves_no_money) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 16) { vict = i; break; }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    const int vg = (all[thug].gang + 1) % 4;
    const int mg = all[thug].gang;
    all[vict].gang = vg;
    all[vict].raw_tag = 26;   // lane squads r13: retail never kidnaps a civilian (0x7803C0 has no vt+0x130)
    all[vict].type_index = 26;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all[thug].fine_col + dx, all[thug].fine_row + dy)) {
                    all[vict].fine_col =
                        static_cast<std::uint16_t>(all[thug].fine_col + dx);
                    all[vict].fine_row =
                        static_cast<std::uint16_t>(all[thug].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    const auto vl0 = w.gangs()[static_cast<std::size_t>(vg)].ledger;
    const auto ml0 = w.gangs()[static_cast<std::size_t>(mg)].ledger;
    const std::int64_t vcash0 = w.gangs()[static_cast<std::size_t>(vg)].cash;
    const std::int64_t mcash0 = w.gangs()[static_cast<std::size_t>(mg)].cash;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    o.money = 500;   // a stale save value: nothing may read it
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    for (int t = 0; t < 6000 && w.orders().queue(thug)->has_current(); ++t)
        w.debug_run_ticks(1);
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    EXPECT(!w.orders().abductions().empty() && w.orders().abductions()[0].held);
    const auto& vg1 = w.gangs()[static_cast<std::size_t>(vg)];
    const auto& mg1 = w.gangs()[static_cast<std::size_t>(mg)];
    EXPECT_EQ(vg1.cash, vcash0);
    EXPECT_EQ(mg1.cash, mcash0);
    EXPECT_EQ(vg1.ledger.protection_paid, vl0.protection_paid);
    EXPECT_EQ(mg1.ledger.illegal_income, ml0.illegal_income);
}
namespace {

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;

std::optional<goc::core::World> scene1_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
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

int count_telegrams(const goc::core::World& w, goc::core::TelegramKind kind) {
    int n = 0;
    for (const auto& t : w.telegram_feed().composed())
        if (t.type == static_cast<std::uint8_t>(kind)) ++n;
    return n;
}

}  // namespace

// The person pursuits (Tail 0x4D4460, Kidnap 0x4D45B0, Recruit 0x4CF0A0;
// Assault 0x4D6060 alike) go through the goal-6 pursuit 0x5DF4C0, which pushes the
// walk again when it ends short and pops only on target-gone / in range. Toward
// (52,77), the Scene1 cell no route reaches, the order stays current with no
// Msg_OrderFailed; killing the target ends Tail / Kidnap within a few ticks.
GOC_TEST(w51_052_pursuit_rewalks_unreachable_target) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const OrderKind kind :
         {OrderKind::TailPerson, OrderKind::Kidnap, OrderKind::Recruit}) {
        auto w = scene1_world();
        EXPECT(w.has_value());
        if (!w) return;
        w->scheduler().set_speed_level(0);
        w->advance(w->scheduler().tick_seconds());
        auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        std::size_t att = all.size(), tgt = all.size();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29)
                continue;
            if (e.gang == goc::game::human_gang_idx(*w) && att == all.size()) att = i;
            if (e.gang == 3 && tgt == all.size()) tgt = i;
        }
        EXPECT(att < all.size() && tgt < all.size());
        if (att >= all.size() || tgt >= all.size()) return;
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dc = -r; dc <= r && !placed; ++dc)
                for (int dr = -r; dr <= r && !placed; ++dr) {
                    const int c = all[att].fine_col + dc, rr = all[att].fine_row + dr;
                    if (c < 0 || rr < 0 || !w->movement().walkable(c, rr)) continue;
                    all[att].fine_col = static_cast<std::uint16_t>(c);
                    all[att].fine_row = static_cast<std::uint16_t>(rr);
                    all[att].sub_x = all[att].sub_y = 48;
                    placed = true;
                }
        EXPECT(placed);
        w->orders().clear(tgt);
        all[tgt].fine_col = 52;
        all[tgt].fine_row = 77;
        all[tgt].sub_x = all[tgt].sub_y = 48;
        Order o;
        o.kind = kind;
        o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
        o.target_id = all[tgt].id;
        w->orders().set_order(att, o);
        const int failed0 = count_telegrams(*w, goc::core::TelegramKind::OrderFailed);
        bool live = true;
        int tt = 0;
        for (int t = 0; t < 1500 && live; ++t) {
            tt = t;
            w->advance(w->scheduler().tick_seconds());
            const auto* q = w->orders().queue(att);
            live = q && q->current() && q->current()->kind == kind;
        }
        std::printf("  kind %d toward a man no route reaches: live=%d at tick %d failed+%d\n",
                    static_cast<int>(kind), live ? 1 : 0, tt,
                    count_telegrams(*w, goc::core::TelegramKind::OrderFailed) - failed0);
        EXPECT(live);
        EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderFailed), failed0);
        if (kind == OrderKind::Recruit) continue;
        all[tgt].alive = false;
        int t = 0;
        for (; t < 60 && live; ++t) {
            w->advance(w->scheduler().tick_seconds());
            const auto* q = w->orders().queue(att);
            live = q && q->current() && q->current()->kind == kind;
        }
        std::printf("  kind %d: target killed, ended=%d after %d ticks\n",
                    static_cast<int>(kind), live ? 0 : 1, t);
        EXPECT(!live);
    }
}
namespace {

// A Donate by the human gang's hood at an occupied civilian business, settled at the
// rollover's report walk. `live_org`: org 0's home is moved onto a newspaper master
// (kind 139), so 0x660B70's test keeps it; else Scene1's stock orgs stay as authored
// (all four fail the test and go at the first rollover).
void donate_press_case(bool live_org, int& org_before, int& org_after, int& staff_before,
                       int& staff_after, int& staff_n) {
    org_before = org_after = staff_before = staff_after = -1;
    staff_n = 0;
    auto wp = scene1();
    if (!wp) return;
    auto& w = wp->w;
    const int g = goc::game::human_gang_idx(w);
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t donor = SIZE_MAX;
    // merge 63 re-stage: 0x4C5D70 books Buy / Donate on the buyer's team link
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == 29 &&
            w.orders().own_team_link(static_cast<std::uint32_t>(i) + 1) != 0) { donor = i; break; }
    goc::core::Cell* c = nullptr;
    for (auto& x : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (x.type != 3 || !x.is_business() || x.runner_gang >= 0 || x.racket_gang >= 0) continue;
        if (x.master_col != 0xFFFF || x.master_row != 0xFFFF) continue;
        if (x.closed_weeks != 0 || x.works_state != 0 || x.vacant || !x.occupied) continue;
        if (!w.economy() || !w.economy()->valid_kind(x.biz_kind)) continue;
        c = &x;
        break;
    }
    EXPECT(donor != SIZE_MAX && c != nullptr && g >= 0);
    if (donor == SIZE_MAX || !c || g < 0) return;
    auto& rp = w.reporters_mutable();
    if (live_org) {
        const goc::core::Cell* news = nullptr;
        for (const auto& x : w.grid()->cells())
            if (x.type == 3 && x.biz_kind == 139 && x.master_col == 0xFFFF) { news = &x; break; }
        EXPECT(news != nullptr);
        if (!news) return;
        rp.orgs_mutable()[0].home_col = static_cast<std::int16_t>(news->fine_col);
        rp.orgs_mutable()[0].home_row = static_cast<std::int16_t>(news->fine_row);
    }
    const auto gi = static_cast<std::size_t>(g);
    const_cast<std::vector<goc::core::NewspaperOrg>&>(w.newspaper_orgs())[0].hostility[gi] = 200;
    org_before = 200;
    for (const auto& wk : rp.walkers())
        if (wk.org == 0) {
            all[wk.entity_index].attitude_hostility[gi] = 200;
            ++staff_n;
        }
    staff_before = 200;
    bool placed = false;
    for (int r = 1; r <= 5 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (w.movement().walkable(c->fine_col + dx, c->fine_row + dy)) {
                    all[donor].fine_col = static_cast<std::uint16_t>(c->fine_col + dx);
                    all[donor].fine_row = static_cast<std::uint16_t>(c->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    Order o;
    o.kind = OrderKind::DeliverMoney;
    o.flags = goc::core::kOrderReport;   // 0x48F860 L83 0x20 (0x4C5D70)
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    o.money = 1000;
    w.debug_set_gang_cash(gi, 50000);
    w.orders().clear(donor);
    w.orders().assign(donor, o);
    for (int t = 0; t < 3000 && w.orders().queue(donor)->has_current(); ++t) w.debug_run_ticks(1);
    w.debug_settle_week_buys();
    EXPECT_EQ(w.gangs()[gi].cash, 49000);   // the Donate did settle
    org_after = w.newspaper_orgs()[0].hostility[gi];
    for (const auto& wk : rp.walkers())
        if (wk.org == 0) { staff_after = all[wk.entity_index].attitude_hostility[gi]; break; }
}

}  // namespace

// The report walk runs after the rollover's cull 0x660B70 (0x65FA00 L456 before),
// so a Scene1 stock org (its cell is no kind-0x8B master) and its walkers take
// nothing from a Donate.
GOC_TEST(w51_055_donate_skips_culled_orgs_and_their_walkers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int ob, oa, sb, sa, n;
    donate_press_case(false, ob, oa, sb, sa, n);
    EXPECT(n > 0);
    EXPECT_EQ(oa, 200);
    EXPECT_EQ(sa, 200);
}

// An org the cull keeps: the org's byte and every walker on its +0x7C list take 90%.
GOC_TEST(w51_055_donate_calms_live_org_and_its_staff) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int ob, oa, sb, sa, n;
    donate_press_case(true, ob, oa, sb, sa, n);
    EXPECT(n > 0);
    EXPECT_EQ(oa, 180);
    EXPECT_EQ(sa, 180);
}
// A squad member whose walk to the leader ends short is parked, not dropped
// (0x6F22D0 @0x6F61D2-@0x6F6250: Stop(1, 0), order kind := 4): he stays on the leader's
// list on a Stand.
GOC_TEST(w51_052_member_short_of_leader_is_parked) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = scene1_world();
    EXPECT(wo.has_value());
    if (!wo || !wo->grid()) return;
    auto& w = *wo;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const int hg = goc::game::human_gang_idx(w);
    const auto& gd = w.gangs()[static_cast<std::size_t>(hg)];
    const auto spawn = [&](std::uint8_t tag) -> std::size_t {
        Entity e;
        e.id = 0xEE600000u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.source_section = 0xFF;
        e.gang = hg;
        e.loyalty = 200;
        e.sub_x = e.sub_y = 48;
        bool ok = false;
        for (int rad = 0; rad <= 8 && !ok; ++rad)
            for (int dy = -rad; dy <= rad && !ok; ++dy)
                for (int dx = -rad; dx <= rad && !ok; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (w.movement().walkable(gd.hq_col + dx, gd.hq_row + dy)) {
                        e.fine_col = static_cast<std::uint16_t>(gd.hq_col + dx);
                        e.fine_row = static_cast<std::uint16_t>(gd.hq_row + dy);
                        ok = true;
                    }
                }
        if (!ok) return SIZE_MAX;
        ents.add(e);
        w.movement().bind(ents);
        w.orders().bind(ents, true);
        return ents.size() - 1;
    };
    const std::size_t lead = spawn(28), nearby = spawn(29), stranded = spawn(29);
    EXPECT(lead != SIZE_MAX && nearby != SIZE_MAX && stranded != SIZE_MAX);
    if (lead == SIZE_MAX || nearby == SIZE_MAX || stranded == SIZE_MAX) return;
    w.debug_run_ticks(1);
    auto& all = ents.all_mutable();
    const auto& mv = w.movement();
    int ic = -1, ir = -1;
    const int fw = static_cast<int>(w.grid()->fine_width());
    const int fh = static_cast<int>(w.grid()->fine_height());
    for (int y = 2; y < fh - 2 && ic < 0; ++y)
        for (int x = 2; x < fw - 2 && ic < 0; ++x) {
            if (!mv.walkable(x, y)) continue;
            bool reach = false;
            for (int dy = -2; dy <= 2 && !reach; ++dy)
                for (int dx = -2; dx <= 2 && !reach; ++dx)
                    if (mv.walkable(all[stranded].fine_col + dx, all[stranded].fine_row + dy) &&
                        mv.reachable(all[stranded].fine_col + dx, all[stranded].fine_row + dy, x, y))
                        reach = true;
            if (!reach) { ic = x; ir = y; }
        }
    EXPECT(ic >= 0);
    if (ic < 0) return;
    int dc = -1, dr = -1;
    for (int rad = 8; rad <= 12 && dc < 0; ++rad)
        for (int dy = -rad; dy <= rad && dc < 0; ++dy)
            for (int dx = -rad; dx <= rad && dc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int x = all[lead].fine_col + dx, y = all[lead].fine_row + dy;
                if (x < 0 || y < 0) continue;
                const auto* cell = w.grid()->at(static_cast<std::uint32_t>(x),
                                                static_cast<std::uint32_t>(y));
                if (!cell || cell->type != 0 || !mv.walkable(x, y)) continue;
                if (!mv.reachable(all[lead].fine_col, all[lead].fine_row, x, y)) continue;
                dc = x; dr = y;
            }
    EXPECT(dc >= 0);
    if (dc < 0) return;
    for (const std::size_t i : {lead, nearby}) {
        all[i].fine_col = static_cast<std::uint16_t>(ic);
        all[i].fine_row = static_cast<std::uint16_t>(ir);
    }
    Order go;
    go.kind = OrderKind::GoTo;
    go.crew = 3;
    go.dest_col = static_cast<std::uint16_t>(dc);
    go.dest_row = static_cast<std::uint16_t>(dr);
    w.orders().assign(lead, go);
    w.orders().form_squad(lead,
                          {static_cast<std::uint32_t>(nearby) + 1,
                           static_cast<std::uint32_t>(stranded) + 1},
                          ents);
    int t = 0;
    // Merge 147 (teamsched r13) retired the recode's gather hold and squad_released with it; the
    // retail rule left is the member's own park (0x6F22D0 @0x6F61D2-@0x6F6250), seen as his Stand.
    const auto parked = [&] {
        const auto* q = w.orders().queue(stranded);
        return q && q->has_current() && q->current()->kind == OrderKind::Stand;
    };
    while (t < 3000 && !parked()) { w.debug_run_ticks(1); ++t; }
    EXPECT(parked());
    EXPECT_EQ(all[lead].squad.size(), 2u);
    EXPECT_EQ(all[stranded].squad_leader1, static_cast<std::uint32_t>(lead) + 1);
    const auto* fq = w.orders().queue(stranded);
    EXPECT(fq && fq->has_current() && fq->current()->kind == OrderKind::Stand);
    // He stays on the leader's list after the leader's order runs on. (The old pin that his Stand
    // is still current 300 ticks later went with squad_released / the gather hold, merge 147; how
    // long retail's Stand(kind 4) lives past the park is not read: open question.)
    w.debug_run_ticks(300);
    EXPECT_EQ(all[stranded].squad_leader1, static_cast<std::uint32_t>(lead) + 1);
}