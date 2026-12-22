// Lane SKL1 (the stealth audit): the
// skill bytes the old `Entity::stealth` stand-in covered, each pinned to the
// retail byte it ports.
//   - the accountant's launder (0x4BEF30 L73) and levy skim (0x4BF180 L17) read
//     his +0x80 Intelligence;
//   - the Risky-money accountant term (0x6DEB20 `2 * *(acct + 128) / 3`) reads it;
//   - the raid loot (0x4D2250 @0x4D2561 `mov al, [esi+0AFh]` -> 0x626620) reads the
//     raider's +0xAF Business, mints the haul on his +0x134 (no till cap / debit)
//     and gives 0 with no window bit on a kind-0x96 cell;
//   - the snitch quote base (0x632940 `v3 += *(member + 128)`) sums Intelligence.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace skl1_test {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::GangDef;
using goc::core::World;

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    const goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                               std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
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

Entity accountant(int gang, std::uint8_t intelligence, std::uint8_t stealth) {
    Entity a;
    a.kind = EntityKind::Person;
    a.raw_tag = 26;
    a.gang = gang;
    a.intelligence = intelligence;
    a.stealth = stealth;
    return a;
}

}  // namespace skl1_test

// The AI gang's retained accountant skims base * Intelligence / 256 and
// launders legal * Intelligence / -31; his Stealth plays no part.
GOC_TEST(skl1_econ3_accountant_skim_and_launder_read_intelligence) {
    using namespace skl1_test;
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 100000;
    gangs[0].ledger.launder_pool = 20000;
    gangs[0].ledger.legal_income = 3100;   // net 3100 -> levy base 620
    EntityStore ents;
    ents.add(accountant(0, 64, 255));
    gangs[0].accountant_index1 = 1;        // AI gang: he skims every week
    std::vector<goc::core::GangLedger> snap;
    goc::core::weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &snap);
    EXPECT_EQ(snap.size(), 1u);
    if (snap.empty()) return;
    EXPECT_EQ(static_cast<long long>(snap[0].levy_base), 620);
    // skim = 620 * 64 / 256 = 155 (stealth 255 would give 617).
    EXPECT_EQ(static_cast<long long>(snap[0].levy_taken), 620 - 155);
    EXPECT_EQ(ents.all()[0].evasion_ring[ents.all()[0].evasion_slot], 155);
    // launder 3100 * 64 / -31 = -6400 -> 13600, then the skim lands: 13755.
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.launder_pool), 13755);
}

// 0x6DEB20's accountant term reads +0x80. An Intelligence-0 accountant
// counts as none (v2 = 0 -> 1); his Stealth does not move the figure.
// Triage int/50: 0x6DEB20 reads the gang command's LIVE ledger words
// (+1264 legal, +1268 illegal), so the pin seeds GangDef::ledger, not the last
// week's report. Legal 0 floors the base at 100 whatever the opponents factor,
// so the expected figures are exact.
GOC_TEST(skl1_econ3_risky_money_reads_the_accountants_intelligence) {
    using namespace skl1_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    auto& gangs = const_cast<std::vector<GangDef>&>(w.gangs());
    gangs[0].ledger.legal_income = 0;          // +1264: base = max(factor * 0 / 10, 100)
    gangs[0].ledger.illegal_income = 100000;   // +1268
    // (illegal / base - (v2 * 0.12 + 9.88)) * base, truncated, floor 0 (0x6DEB20).
    const auto expect_for = [](int v2) {
        const double r = (static_cast<double>(100000 / 100) -
                          (static_cast<double>(v2) * 0.12 + 9.88)) *
                         100.0;
        return static_cast<std::int64_t>(r);
    };
    w.justice().fbi().pressure[0] = 10;   // 0x6DEB20 runs only under FBI pressure
    std::size_t acct = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag != 31) {
            acct = i;
            break;
        }
    EXPECT(acct != SIZE_MAX);
    if (acct == SIZE_MAX) return;
    gangs[0].accountant_index1 = 0;
    const std::int64_t none = w.gang_risky_money(0);
    EXPECT_EQ(none, expect_for(1));                   // no accountant: v2 = 1
    all[acct].raw_tag = 26;
    gangs[0].accountant_index1 = static_cast<std::uint32_t>(acct) + 1;
    all[acct].intelligence = 0;
    all[acct].stealth = 255;
    EXPECT_EQ(w.gang_risky_money(0), none);          // v2 0 -> 1, as no accountant
    all[acct].intelligence = 255;
    all[acct].stealth = 0;
    const std::int64_t smart = w.gang_risky_money(0);
    EXPECT_EQ(smart, expect_for(2 * 255 / 3));        // v2 = 2 * +0x80 / 3 = 170
    EXPECT(smart < none);                             // a lower figure
    all[acct].stealth = 200;
    EXPECT_EQ(w.gang_risky_money(0), smart);          // Stealth is not read
    std::printf("  risky money: none %lld, Intelligence 255 %lld\n",
                static_cast<long long>(none), static_cast<long long>(smart));
}

// The raid loot is profit * Business / 126 + profit / 2, banked on the raider
// with no till read or write; a kind-0x96 cell gives nothing and keeps its window bit
// clear.
GOC_TEST(skl1_ord5_raid_loot_reads_business_and_leaves_the_till) {
    using namespace skl1_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    // A field gangster standing outdoors (test_violence's pick order).
    std::size_t thug = SIZE_MAX;
    for (int outdoor = 1; outdoor >= 0 && thug == SIZE_MAX; --outdoor)
        for (int tag : {29, 28, 31})
            for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
                if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
                    (!outdoor || mv.walkable(all[i].fine_col, all[i].fine_row)))
                    thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    EXPECT(goctest::link_test_man(w, thug));
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::vector<Cell*> targets;
    for (auto& c : cells) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.biz_kind == 0x96) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        targets.push_back(&c);
        if (targets.size() == 2) break;
    }
    EXPECT_EQ(targets.size(), 2u);
    if (targets.size() < 2) return;
    const auto raid = [&](Cell& target) -> std::int32_t {
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dy = -r; dy <= r && !placed; ++dy)
                for (int dx = -r; dx <= r && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(target.fine_col + dx, target.fine_row + dy)) {
                        all[thug].fine_col = static_cast<std::uint16_t>(target.fine_col + dx);
                        all[thug].fine_row = static_cast<std::uint16_t>(target.fine_row + dy);
                        placed = true;
                    }
                }
        EXPECT(placed);
        all[thug].till = 0;
        const std::uint32_t h1 =
            goc::core::crew_head_of(all, static_cast<std::uint32_t>(thug) + 1);
        const std::int32_t box0 = h1 ? all[h1 - 1].team_box : 0;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::Raid;
        o.dest_col = target.fine_col;
        o.dest_row = target.fine_row;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int t = 0; t < 600 && w.orders().queue(thug)->has_current(); ++t)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
        std::int32_t got = all[thug].till;
        if (h1) {   // the Raid's end hands the haul to the crew head's +0x180 box
            got += all[h1 - 1].team_box - box0;
            all[h1 - 1].team_box = box0;
        }
        return got;
    };

    // A small till and a Business byte far from the Stealth byte: the haul is the
    // full roll, the till is untouched.
    Cell& a = *targets[0];
    a.biz_till = 40;
    a.biz_profit = 300;
    a.order_flags = static_cast<std::uint16_t>(a.order_flags & ~0x20u);
    all[thug].business = 63;
    all[thug].stealth = 0;
    const std::int32_t loot_a = raid(a);
    std::printf("  raid loot %d (expected %d), till %d\n", static_cast<int>(loot_a),
                300 * 63 / 126 + 150, static_cast<int>(a.biz_till));
    EXPECT_EQ(static_cast<int>(loot_a), 300 * 63 / 126 + 150);   // 300
    EXPECT_EQ(static_cast<int>(a.biz_till), 40);
    EXPECT((a.order_flags & 0x20u) != 0);

    // A no-trade kind-0x96 cell: 0x626620 returns 0 before it sets the window bit.
    Cell& b = *targets[1];
    b.biz_kind = 0x96;
    b.biz_till = 5000;
    b.biz_profit = 300;
    b.order_flags = static_cast<std::uint16_t>(b.order_flags & ~0x20u);
    const std::int32_t loot_b = raid(b);
    EXPECT_EQ(static_cast<int>(loot_b), 0);
    EXPECT_EQ(static_cast<int>(b.biz_till), 5000);
    EXPECT((b.order_flags & 0x20u) == 0);
}

// The snitch quote's base sums the unknown members' +0x80 Intelligence (0x632940),
// >> 2, banded by the snitch's attitude (0x631F40): Intelligence 0 prices 0 whatever
// the other skills; Intelligence 200 prices from base = count * 50.
GOC_TEST(skl1_snitch_quote_base_sums_intelligence) {
    using namespace skl1_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { human = g; break; }
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << human);
    // The seller is the first city snitch (Spy::b99 = his +0x99 quality), the quote
    // 0x631F40 = snitch_price over his book-build count (0x6317B0).
    EXPECT(!w.spy_patrol().spies().empty());
    if (w.spy_patrol().spies().empty()) return;
    const std::uint32_t spy = w.spy_patrol().spies()[0].entity_index;
    const int q = w.spy_patrol().spies()[0].b99;
    EXPECT(q >= 1 && q <= 3);
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4 && rival == SIZE_MAX; ++g) {
        if (g == human || !w.gangs()[g].active) continue;
        int n = 0;
        for (const auto& e : all)
            if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g)) ++n;
        if (n >= 9) rival = g;
    }
    if (rival == SIZE_MAX) { std::printf("  (no rival with 9 members - skipped)\n"); return; }
    // A full pool (> 8 unknown): count = quality.
    const auto set_skills = [&](std::uint8_t intel, std::uint8_t other) {
        for (auto& e : all) {
            if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(rival))
                continue;
            e.identity_known_mask &= static_cast<std::uint8_t>(~bit);
            e.intelligence = intel;
            e.stealth = e.intimidation = e.firearms = other;
        }
    };
    set_skills(0, 255);
    w.snitch_fill_counts(spy, human);
    EXPECT_EQ(w.snitch_price(spy, rival, human), 0);
    set_skills(200, 0);
    const int base = (q * 200) >> 2;
    w.snitch_fill_counts(spy, human);
    const int quote = w.snitch_price(spy, rival, human);
    std::printf("  snitch quote %d (quality %d, base %d)\n", quote, q, base);
    EXPECT(quote == base || quote == base + (base >> 1) || quote == 2 * base);
}
