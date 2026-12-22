// Lane LAW2 (.. the 0x723FC0 edge cases): the court's
// inputs (0x484670 reads the jurors' and the D.A.'s +0x18), the guilty arm 0x485030 over
// every employed suspect, the squeal 0x724AD0, the court pipeline 0x723FC0's victim / jury /
// case-5 checks, and the lawyer's kind-41 bribe 0x75F940.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/police/justice.h"
#include "core/sim/gang.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
using namespace goc::core;

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<goc::data::CrimeTable> crime_table() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

// A standalone court: a held suspect, a mate at large, a D.A., a judge and `jurors`
// keepers (a rigged pool), one crime of kind 0x1A against gang 0 in court with a record.
struct Court {
    EntityStore ents;
    JusticeSystem js;
    std::vector<GangDef> gangs = std::vector<GangDef>(1);
    std::size_t held = 0, mate = 0, da = 0, judge = 0;
    std::vector<std::uint32_t> jurors;
    std::size_t add(std::uint8_t tag, int gang) {
        Entity e;
        e.id = 9100u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.gang = gang;
        e.fine_col = 30;
        e.fine_row = 30;
        ents.add(e);
        return ents.size() - 1;
    }
    Court(const goc::data::CrimeTable& ct, int n_jurors) {
        js.set_crime_table(&ct);
        held = add(29, 0);
        mate = add(29, 0);
        da = add(22, -1);
        judge = add(21, -1);
        // The jury is `n_jurors` keepers (a rigged pool of that size).
        js.rig_juror_pool(static_cast<std::size_t>(n_jurors));
        for (int i = 0; i < n_jurors; ++i)
            jurors.push_back(JusticeSystem::kJurorRigBase + static_cast<std::uint32_t>(i) + 1u);
        auto& all = ents.all_mutable();
        all[held].custody = true;
        all[held].arrested = true;   // D: the court reads bit 0x80 (0x485030), not custody
        all[held].wanted = true;
        all[held].loyalty = 250;
        all[mate].loyalty = 250;
    }
    CrimeEvent& crime(CrimeState st, int value) {
        CrimeEvent c;
        c.serial = 1;
        c.order_type = 0x1A;
        c.owner = 0;
        c.state = st;
        c.gang = 0;
        c.suspicion = value;
        c.grace = 5;
        c.suspects = {static_cast<std::uint32_t>(held) + 1, static_cast<std::uint32_t>(mate) + 1};
        c.judge_index1 = static_cast<std::uint32_t>(judge) + 1;
        c.attorney_index1 = static_cast<std::uint32_t>(da) + 1;
        if (st == CrimeState::InCourt) c.jurors = jurors;
        js.crimes_mutable().push_back(c);
        return js.crimes_mutable().back();
    }
    void record(std::uint8_t state, std::uint8_t timer) {
        CourtCase cc;
        cc.state = state;
        cc.timer = timer;
        cc.crime_serial = 1;
        js.court_cases_mutable().push_back(cc);
    }
    void set_bench(int hostility, int favor, int da_skill) {
        auto& all = ents.all_mutable();
        for (const std::uint32_t j1 : jurors) {
            js.rig_juror_hostility(j1, 0, static_cast<std::uint8_t>(hostility));
            (void)favor;   // official_favor is gone
        }
        all[da].attitude_hostility[0] = static_cast<std::uint8_t>(hostility);
        all[da].stealth = static_cast<std::uint8_t>(da_skill);
    }
};
}  // namespace

// 0x484670 sums the jurors' and the D.A.'s +0x18 hostility toward the first
// suspect's gang; the old official_favor byte is not read. A hostile bench with no case
// value convicts; a friendly one acquits whatever the favor byte says.
GOC_TEST(law2_verdict_reads_juror_and_da_hostility) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    {
        Court k(*ct, 12);
        k.set_bench(255, 0, 255);   // 255 + 255 + 2 * 255 = 1020 > the defence's 379 at most
        k.crime(CrimeState::InCourt, 0);
        k.record(1, 1);
        DefaultRng rng(7);
        const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
        EXPECT_EQ(static_cast<int>(k.js.court_cases().front().verdict), 2);
        EXPECT_EQ(r.acquittals, 0);
    }
    {
        Court k(*ct, 12);
        k.set_bench(0, 255, 0);   // strength 0: the favor byte would have made it 510
        k.crime(CrimeState::InCourt, 0);
        k.record(1, 1);
        DefaultRng rng(7);
        const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
        EXPECT_EQ(static_cast<int>(k.js.court_cases().front().verdict), 1);
        EXPECT_EQ(r.acquittals, 1);
    }
}

// The guilty arm walks every suspect with an employer, held or not; the mate at
// large is convicted and leaves the gang too; 0x4849C0's walk (GL2) skips him two passes later.
GOC_TEST(law2_guilty_convicts_the_suspect_at_large) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 12);
    k.set_bench(255, 0, 255);
    k.crime(CrimeState::InCourt, 0);
    k.record(1, 1);
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    auto& all = k.ents.all_mutable();
    EXPECT_EQ(r.convictions, 2);
    EXPECT(all[k.mate].convicted);
    EXPECT_EQ(all[k.mate].gang, -1);
    EXPECT(!all[k.mate].custody);
    EXPECT(all[k.held].custody);
    k.js.weekly_tick(k.ents, &k.gangs, rng);   // stage 3, timer 1 -> 0
    EXPECT(all[k.mate].alive);
    const JusticeWeekly r3 = k.js.weekly_tick(k.ents, &k.gangs, rng);
    // Merge-55 re-pin (GL2, main/police round 4 6ce96cd9; 0x4849C0 @0x484B9D-@0x484BA0 + 0x723A60):
    // the case-delete walk erases each visited suspect by value while its index steps on, so the
    // second suspect (the mate, suspects = {held, mate}) is never visited: he stays alive and
    // convicted on the jailed list. Was: both removed, the mate at large.
    EXPECT(all[k.mate].alive);
    EXPECT(all[k.mate].convicted);
    EXPECT(!all[k.held].alive);
    EXPECT_EQ(r3.removed, 1);
    EXPECT(r3.removed_at_large.empty());
}

// With the World's deferral the verdict leaves the gang to the World's release.
GOC_TEST(law2_deferred_release_hands_the_convicts_over) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 12);
    k.js.set_defer_release(true);
    k.set_bench(255, 0, 255);
    k.crime(CrimeState::InCourt, 0);
    k.record(1, 1);
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    const auto& all = k.ents.all();
    EXPECT_EQ(r.convicted_index1.size(), 2u);
    EXPECT_EQ(all[k.held].gang, 0);   // the World's release_gang_member clears it
    EXPECT(all[k.held].convicted);
}

// 0x724AD0 returns the talk flag unless every suspect is held, even when the
// non-held one was already wanted (case 4 marks them all): the case adjourns.
GOC_TEST(law2_squeal_adjourns_with_a_wanted_suspect_at_large) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 12);
    auto& all = k.ents.all_mutable();
    all[k.held].loyalty = 0;   // 16 + 0 > 0 >> 3: he talks
    all[k.mate].wanted = true;
    k.crime(CrimeState::InCourt, 50);
    k.record(0, 4);
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT_EQ(r.squealed, 1);
    EXPECT_EQ(static_cast<int>(k.js.court_cases().front().state), 2);
}

// 0x723FC0 head: a crime whose +0x44 victim is one of its suspects is dropped.
GOC_TEST(law2_victim_among_suspects_drops_the_crime) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 12);
    CrimeEvent& c = k.crime(CrimeState::Pending, 50);
    c.victim_index1 = static_cast<std::uint32_t>(k.mate) + 1;
    DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT(k.js.crimes().front().state == CrimeState::Dropped);
}

// 0x723FC0 case 4: a pool that runs out before 12 jurors drops the crime "couldn't arrest
// anyone" with the value/2 refund (no default jurors).
GOC_TEST(law2_short_jury_drops_with_refund) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 5);
    auto& all = k.ents.all_mutable();
    all[k.held].suspicion = 10;
    k.crime(CrimeState::Solved, 40);
    DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT(k.js.crimes().front().state == CrimeState::Dropped);
    EXPECT(k.js.court_cases().empty());
    EXPECT(all[k.held].suspicion >= 25);   // 10 + 40 / 2, less the weekly tenth
}

// 0x723FC0 case 5: a crime in court with no court record drops ("isn't there").
GOC_TEST(law2_court_crime_without_record_drops) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    Court k(*ct, 12);
    k.crime(CrimeState::InCourt, 50);
    DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT(k.js.crimes().front().state == CrimeState::Dropped);
    EXPECT(k.js.court_cases().empty());
}

namespace {
std::optional<World> scene1(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}
std::size_t human_of(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}
}  // namespace

// Bribe Officials books the lawyer's kind-41 order and pays nothing; the answer
// (0x75F940 phase 1) accepts when res <= Intelligence + 48, drops the judge's crime and
// pays the price read after the arm; a refusal raises his hostility by 16 and pays nothing.
// The chief's quote is 0x579820 (Constants 118 / 119), not the constable pair.
GOC_TEST(law2_bribe_officials_is_the_lawyers_order) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::uint32_t law1 = w->gangs()[human].attorney_index1;
    if (law1 == 0) {
        std::printf("  (skipped: no retained lawyer in Scene1)\n");
        return;
    }
    std::uint32_t judge1 = 0, suspect1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (!judge1 && e.raw_tag == 21) judge1 = static_cast<std::uint32_t>(i) + 1;
        if (!suspect1 && e.gang == static_cast<int>(human) && e.raw_tag == 29)
            suspect1 = static_cast<std::uint32_t>(i) + 1;
    }
    EXPECT(judge1 != 0 && suspect1 != 0);
    if (!judge1 || !suspect1) return;
    // Chief quote: 0x579820 on the chief's own resistance.
    const int chief_q = w->bribe_official_quote(human, World::BribeTarget::Chief);
    EXPECT(chief_q >= 10000);
    // A case before this judge, holding a man of ours.
    CrimeEvent c;
    c.serial = 777;
    c.order_type = 0x1A;
    c.state = CrimeState::InCourt;
    c.gang = static_cast<int>(human);
    c.suspicion = 60;
    c.suspects = {suspect1};
    c.judge_index1 = judge1;
    w->justice().crimes_mutable().push_back(c);
    auto& gd = const_cast<std::vector<GangDef>&>(w->gangs())[human];
    gd.cash = 1000000;
    const std::int64_t cash0 = gd.cash;
    EXPECT(w->bribe_official(human, World::BribeTarget::Judge, judge1));
    EXPECT_EQ(gd.cash, cash0);   // booked, not paid
    if (!w->planning()) {
        const OrderQueue* q = w->orders().queue(law1 - 1);
        EXPECT(q && (q->has_current() || !q->pending().empty()));
    }
    Order o;
    o.kind = OrderKind::BribeOfficial;
    o.bkind = 0x15;
    o.target_index1 = judge1;
    // Accepted: a friendly judge, a sharp lawyer.
    all[judge1 - 1].attitude_hostility[human] = 0;
    all[judge1 - 1].attitude_fear[human] = 255;
    all[law1 - 1].intelligence = 200;
    const int quote_after = w->bribe_official_quote(human, World::BribeTarget::Judge, judge1);
    EXPECT(w->official_bribe_answer(law1 - 1, o));
    bool dropped = false;
    for (const CrimeEvent& m : w->justice().crimes())
        if (m.serial == 777) dropped = m.state == CrimeState::Dropped;
    EXPECT(dropped);
    EXPECT(gd.cash < cash0);
    std::printf("  judge bribe paid %lld (case quote %d)\n",
                static_cast<long long>(cash0 - gd.cash), quote_after);
    // Refused: a hostile judge, a dull lawyer; +16 hostility, nothing paid.
    all[judge1 - 1].attitude_hostility[human] = 200;
    all[judge1 - 1].attitude_fear[human] = 0;
    all[law1 - 1].intelligence = 0;
    const std::int64_t cash1 = gd.cash;
    EXPECT(!w->official_bribe_answer(law1 - 1, o));
    EXPECT_EQ(static_cast<int>(all[judge1 - 1].attitude_hostility[human]), 216);
    EXPECT_EQ(gd.cash, cash1);
}
