// L10 (law): the guilty arm's employer gate, the refund gate and
// the case-4 picks / window, the police roll's negative range, the AI lawyer's
// payroll prune 0x4B4AE0. 100 / 102 / 103 are NOT DONE in this lane (hand-back).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/person_class.h"
#include "core/police/justice.h"
#include "core/police/payroll.h"
#include "core/police/police_roll.h"
#include "core/sim/gang.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
using namespace goc::core;

bool w51l10_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<goc::data::CrimeTable> w51l10_crime_table() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

// A standalone court: a D.A., a judge and `jurors` rigged keepers; suspects are added by
// the test (tag-29 hoods of gang 0 by default) and one crime of the given kind is filed.
struct W51Court {
    EntityStore ents;
    JusticeSystem js;
    std::vector<GangDef> gangs = std::vector<GangDef>(1);
    std::size_t da = 0, judge = 0;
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
    W51Court(const goc::data::CrimeTable& ct, int n_jurors) {
        js.set_crime_table(&ct);
        da = add(22, -1);
        judge = add(21, -1);
        // The jury is `n_jurors` rigged keepers.
        js.rig_juror_pool(static_cast<std::size_t>(n_jurors));
        for (int i = 0; i < n_jurors; ++i)
            jurors.push_back(JusticeSystem::kJurorRigBase + static_cast<std::uint32_t>(i) + 1u);
    }
    std::size_t hood(int gang, bool no_employer, bool held) {
        const std::size_t i = add(29, gang);
        auto& all = ents.all_mutable();
        all[i].no_employer = no_employer;
        all[i].custody = held;
        // D (0x485030): the court's abort guard counts the +0x84 0x80 bit
        // (`arrested`), not the recode's custody; a held man carries both.
        all[i].arrested = held;
        all[i].wanted = held;
        all[i].loyalty = 0;
        return i;
    }
    CrimeEvent& crime(CrimeState st, int kind, int value, std::vector<std::size_t> suspects) {
        CrimeEvent c;
        c.serial = 1;
        c.order_type = static_cast<std::uint8_t>(kind);
        c.owner = 0;
        c.state = st;
        c.gang = 0;
        c.suspicion = value;
        c.grace = 5;
        for (std::size_t s : suspects) c.suspects.push_back(static_cast<std::uint32_t>(s) + 1);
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
    void bench(int hostility, int da_skill) {
        auto& all = ents.all_mutable();
        for (const std::uint32_t j1 : jurors)
            js.rig_juror_hostility(j1, 0, static_cast<std::uint8_t>(hostility));
        all[da].attitude_hostility[0] = static_cast<std::uint8_t>(hostility);
        all[da].stealth = static_cast<std::uint8_t>(da_skill);
    }
};
}  // namespace

// The guilty arm's gate is the employer word (0x485030 @0x485284-@0x48528B), not the
// gang code. A mobile-list unit (gang code, no employer) is left alone: not convicted, not
// released, no informant record; the employed mate is convicted.
GOC_TEST(w51l10_informant_skips_no_employer) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    {
        W51Court k(*ct, 12);
        const std::size_t a = k.hood(0, true, true);    // no employer, held
        const std::size_t b = k.hood(0, false, false);  // employed, at large
        k.bench(255, 255);
        k.crime(CrimeState::InCourt, 0x1A, 0, {a, b});
        k.record(1, 1);
        DefaultRng rng(7);
        const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
        auto& all = k.ents.all_mutable();
        EXPECT_EQ(r.convictions, 1);
        EXPECT(!all[a].convicted);
        EXPECT_EQ(all[a].gang, 0);
        EXPECT(all[a].custody);   // untouched
        EXPECT(all[b].convicted);
        EXPECT_EQ(all[b].gang, -1);
    }
    // The informant test (a financial kind, loyalty 0 under a D.A. of skill 200) arms the op
    // record for the employed man and for nobody else. Merge 62 re-stage: kind 0x25 (37, a
    // financial kind outside 44..57), because racket kinds 44 / 45 / 48 / 51 always drop at
    // 0x723E50 before the verdict (LABEL_23) and this fixture has no cell.
    for (int employed = 0; employed < 2; ++employed) {
        W51Court k(*ct, 12);
        const std::size_t s = k.hood(0, employed == 0, true);
        k.bench(255, 200);
        k.crime(CrimeState::InCourt, 0x25, 40, {s});
        k.record(1, 1);
        DefaultRng rng(7);
        const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
        EXPECT_EQ(r.fbi_ops_armed, employed);
        EXPECT_EQ(r.convictions, employed);
        EXPECT_EQ(static_cast<int>(k.js.fbi().ops[0].value > 0), employed);
    }
}

// has_employer (the shared helper) - a command, a mobile unit, a civilian and a
// released man have none.
GOC_TEST(w51l10_has_employer_helper) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.gang = 1;
    EXPECT(has_employer(e, 5, nullptr));
    e.no_employer = true;
    EXPECT(!has_employer(e, 5, nullptr));
    e.no_employer = false;
    e.gang = -1;
    EXPECT(!has_employer(e, 5, nullptr));
    e.gang = 1;
    GangCommands cmd{0, 5, 0, 0};
    EXPECT(!has_employer(e, 5, &cmd));
    EXPECT(has_employer(e, 6, &cmd));
}

namespace {
// A short-jury Solved crime: the refund runs with `suspects` (the dead are pruned first).
int w51l10_short_jury_refund(const goc::data::CrimeTable& ct, int value,
                             const std::vector<std::pair<int, bool>>& men,  // gang, no_employer
                             std::vector<int>& suspicions, int dead_slot = -1) {
    W51Court k(ct, 5);
    std::vector<std::size_t> idx;
    for (const auto& m : men) idx.push_back(k.hood(m.first, m.second, false));
    if (dead_slot >= 0) k.ents.all_mutable()[idx[static_cast<std::size_t>(dead_slot)]].alive = false;
    k.crime(CrimeState::Solved, 0x1A, value, idx);
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    suspicions.clear();
    for (std::size_t i : idx) suspicions.push_back(k.ents.all()[i].suspicion);
    return r.dropped;
}
}  // namespace

// The refund gates once, on the FIRST suspect's employer, then pays every suspect
// (0x723FC0 @0x724343-@0x724366): no per-suspect test.
GOC_TEST(w51l10_refund_first_suspect_gates) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    std::vector<int> s;
    // First suspect has no employer: nobody is refunded.
    EXPECT_EQ(w51l10_short_jury_refund(*ct, 41, {{0, true}, {0, false}}, s), 1);
    EXPECT_EQ(s[0], 0);
    EXPECT_EQ(s[1], 0);
    // First suspect employed: everyone, the civilian and the mobile unit included, gets 41 / 2.
    EXPECT_EQ(w51l10_short_jury_refund(*ct, 41, {{0, false}, {-1, false}, {0, true}}, s), 1);
    EXPECT_EQ(s[0], 20);
    EXPECT_EQ(s[1], 20);
    EXPECT_EQ(s[2], 20);
    // A dead suspect is pruned before the refund (0x724770): not refunded; a dead first
    // suspect hands the gate to the next live one.
    EXPECT_EQ(w51l10_short_jury_refund(*ct, 41, {{0, false}, {0, false}, {0, false}}, s, 1), 1);
    EXPECT_EQ(s[0], 20);
    EXPECT_EQ(s[1], 0);
    EXPECT_EQ(s[2], 20);
    EXPECT_EQ(w51l10_short_jury_refund(*ct, 41, {{0, true}, {0, false}, {0, false}}, s, 0), 1);
    EXPECT_EQ(s[1], 20);
    EXPECT_EQ(s[2], 20);
}

// The +0x7C add is 16 bits wide (`add word [..], ax`): it wraps.
GOC_TEST(w51l10_refund_wraps_16bit) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    W51Court k(*ct, 5);
    const std::size_t a = k.hood(0, false, false);
    k.ents.all_mutable()[a].suspicion = 32760;
    k.crime(CrimeState::Solved, 0x1A, 40, {a});
    DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    // 32760 + 20 wraps to -32756; the weekly tenth (+0x7C -= +0x7C / 10) only runs in the World.
    EXPECT_EQ(static_cast<int>(k.ents.all()[a].suspicion), -32756);
}

// Every drop ends the pass at +0x28 == 0 (it writes 1 and LABEL_143 steps it down),
// so the docket's state-3 arm deletes the crime at the next pass, not the one after.
GOC_TEST(w51l10_drop_ends_at_zero_and_is_deleted_next_pass) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    W51Court k(*ct, 5);
    const std::size_t a = k.hood(0, false, false);
    k.crime(CrimeState::Solved, 0x1A, 40, {a});
    DefaultRng rng(7);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT(k.js.crimes().size() == 1 && k.js.crimes().front().state == CrimeState::Dropped);
    EXPECT_EQ(k.js.crimes().front().grace, 0);
    k.js.weekly_tick(k.ents, &k.gangs, rng);
    EXPECT(k.js.crimes().empty());
}

// Case 4 runs both picks; with no judge and no D.A. in the city it drops and refunds
// TWICE (@0x72436D-@0x724372 reaches the D.A. block from the judge's drop), and the +0x28
// window is written last, after the drops: the crime ends the pass at window - 1.
GOC_TEST(w51l10_case4_double_refund_and_window) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    W51Court k(*ct, 12);
    const std::size_t a = k.hood(0, false, true);
    auto& all = k.ents.all_mutable();
    all[k.da].alive = false;
    all[k.judge].alive = false;
    CrimeEvent& c = k.crime(CrimeState::Solved, 0x1A, 41, {a});
    c.judge_index1 = c.attorney_index1 = 0;
    c.grace = 3;
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    const CrimeEvent& after = k.js.crimes().front();
    EXPECT(after.state == CrimeState::Dropped);
    EXPECT_EQ(r.dropped, 2);
    EXPECT_EQ(r.to_court, 0);
    EXPECT_EQ(all[a].suspicion, 40);   // 2 x (41 / 2)
    const int window = k.js.crime_window(0x1A);
    EXPECT_EQ(after.grace, (window - 1) & 0xFF);
}

// A judge already set (+0x30 non-null) is not re-picked in case 4.
GOC_TEST(w51l10_case4_keeps_set_judge) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    W51Court k(*ct, 12);
    const std::size_t second_judge = k.add(21, -1);
    const std::size_t a = k.hood(0, false, true);
    CrimeEvent& c = k.crime(CrimeState::Solved, 0x1A, 41, {a});
    c.judge_index1 = static_cast<std::uint32_t>(second_judge) + 1;   // not the least-loaded first
    c.attorney_index1 = 0;
    DefaultRng rng(7);
    const JusticeWeekly r = k.js.weekly_tick(k.ents, &k.gangs, rng);
    const CrimeEvent& after = k.js.crimes().front();
    EXPECT(after.state == CrimeState::InCourt);
    EXPECT_EQ(after.judge_index1, static_cast<std::uint32_t>(second_judge) + 1);
    EXPECT_EQ(after.attorney_index1, static_cast<std::uint32_t>(k.da) + 1);
    EXPECT_EQ(r.to_court, 1);
}

// A negative modded POLICE_HOSTILITY / POLICE_FEAR range is retail's signed idiv: the
// draw takes r % |range| (not 1); same eleven draws.
GOC_TEST(w51l10_police_roll_negative_range_takes_abs) {
    std::string text;
    for (int i = 0; i < 138; ++i) {
        int v = 0;
        if (i == 44) v = -5;    // POLICE_HOSTILITY range
        if (i == 18) v = -7;    // POLICE_FEAR range
        if (i == 71) v = 200;   // POLICE_SQUEAL_BASE
        text += std::to_string(v) + "\n";
    }
    const auto c = goc::data::GameConstants::parse(text);
    EXPECT(c.has_value());
    if (!c) return;
    const std::uint32_t script[11] = {100, 7, 8, 13, 15, 22, 24, 9, 10, 4, 5};
    std::size_t at = 0;
    const auto next = [&]() { return script[at++ % 11]; };
    Entity e;
    e.raw_tag = 17;
    roll_police_officer(e, 0, &*c, false, next, next);
    EXPECT_EQ(static_cast<int>(at), 11);
    EXPECT_EQ(static_cast<int>(e.attitude_hostility[0]), 13 % 5);
    EXPECT_EQ(static_cast<int>(e.attitude_fear[0]), 15 % 7);
    EXPECT_EQ(static_cast<int>(e.attitude_hostility[1]), 22 % 5);
    EXPECT_EQ(static_cast<int>(e.attitude_fear[1]), 24 % 7);
    EXPECT_EQ(static_cast<int>(e.attitude_hostility[2]), 9 % 5);
    EXPECT_EQ(static_cast<int>(e.attitude_fear[2]), 10 % 7);
    EXPECT_EQ(static_cast<int>(e.attitude_hostility[3]), 4 % 5);
    EXPECT_EQ(static_cast<int>(e.attitude_fear[3]), 5 % 7);
}

namespace {
std::optional<World> w51l10_scene1(const goc::data::CrimeTable* ct) {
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

struct W51Prune {
    std::optional<World> w;
    std::size_t g = 0;
    std::uint32_t law1 = 0;
    std::uint32_t in_col = 0, in_row = 0, out_col = 0, out_row = 0;   // fine cells
    std::vector<std::size_t> police;
    bool ok = false;
};

// An AI gang with a retained lawyer, a turf block and a non-turf block, and the police.
W51Prune w51l10_prune_fixture(const goc::data::CrimeTable* ct) {
    W51Prune p;
    p.w = w51l10_scene1(ct);
    if (!p.w) return p;
    World& w = *p.w;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t g = 0; g < w.gangs().size() && g < 4 && !p.ok; ++g) {
        if (w.gangs()[g].human || !w.gangs()[g].active) continue;
        const std::uint32_t l1 = w.gangs()[g].attorney_index1;
        if (l1 == 0 || l1 > all.size()) continue;
        bool have_in = false, have_out = false;
        const goc::core::CityGrid& grid = *w.grid();
        for (std::uint32_t by = 0; by < grid.height(); ++by)
            for (std::uint32_t bx = 0; bx < grid.width(); ++bx) {
                const auto* cl = grid.block_claims(bx, by);
                if (!cl) continue;
                if ((*cl)[g] > 0 && !have_in) {
                    p.in_col = bx * 5 + 2;
                    p.in_row = by * 5 + 2;
                    have_in = true;
                } else if ((*cl)[g] == 0 && !have_out) {
                    p.out_col = bx * 5 + 2;
                    p.out_row = by * 5 + 2;
                    have_out = true;
                }
            }
        if (!have_in || !have_out) continue;
        p.g = g;
        p.law1 = l1;
        p.ok = true;
    }
    if (!p.ok) return p;
    for (std::size_t i = 0; i < all.size() && p.police.size() < 4; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17)
            p.police.push_back(i);
    p.ok = p.police.size() == 4;
    return p;
}
}  // namespace

// payroll_dismiss = 0x75D6E0: the first node naming him leaves, hostility += 3 h
// (clamped), the lawyer's gang flag A is cleared.
GOC_TEST(w51l10_payroll_dismiss_triples_hostility_and_clears_flag) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    auto fx = w51l10_prune_fixture(ct ? &*ct : nullptr);
    if (!fx.ok) { std::printf("  (skipped: no AI gang fixture)\n"); return; }
    World& w = *fx.w;
    auto& all = w.entities_mutable().all_mutable();
    Entity& law = all[fx.law1 - 1];
    law.payroll.clear();
    const int g = static_cast<int>(fx.g);
    const std::size_t o = fx.police[0], q = fx.police[1];
    all[o].attitude_hostility[fx.g] = 40;
    all[q].attitude_hostility[fx.g] = 100;
    EXPECT(payroll_enlist(law, o, w.entities_mutable()));
    EXPECT(payroll_enlist(law, q, w.entities_mutable()));
    const int h_o = all[o].attitude_hostility[fx.g];   // enlistment halved it
    const int h_q = all[q].attitude_hostility[fx.g];
    EXPECT(on_payroll_of(all[o], g));
    EXPECT(payroll_dismiss(law, o, w.entities_mutable()));
    EXPECT(!on_payroll_of(all[o], g));
    EXPECT_EQ(static_cast<int>(law.payroll.size()), 1);
    EXPECT_EQ(static_cast<int>(all[o].attitude_hostility[fx.g]), std::min(255, 4 * h_o));
    EXPECT_EQ(static_cast<int>(all[q].attitude_hostility[fx.g]), h_q);   // untouched
    EXPECT(!payroll_dismiss(law, o, w.entities_mutable()));              // no node: 0
    all[q].attitude_hostility[fx.g] = 200;
    EXPECT(payroll_dismiss(law, q, w.entities_mutable()));
    EXPECT_EQ(static_cast<int>(all[q].attitude_hostility[fx.g]), 255);   // 200 + 600, clamped
    EXPECT(law.payroll.empty());
}

// 0x4B4AE0 keeps an officer in the turf at or under 0x80, and lets one outside the
// turf go whatever his hostility.
GOC_TEST(w51l10_ai_assets_dismisses_paid_officers_outside_turf) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    auto fx = w51l10_prune_fixture(ct ? &*ct : nullptr);
    if (!fx.ok) { std::printf("  (skipped: no AI gang fixture)\n"); return; }
    World& w = *fx.w;
    auto& all = w.entities_mutable().all_mutable();
    Entity& law = all[fx.law1 - 1];
    law.payroll.clear();
    const int g = static_cast<int>(fx.g);
    const std::size_t stay = fx.police[0], go = fx.police[1];
    for (const std::size_t i : {stay, go}) {
        all[i].attitude_hostility[fx.g] = 80;
        all[i].attitude_fear[fx.g] = 0;
    }
    all[stay].fine_col = static_cast<std::uint16_t>(fx.in_col);
    all[stay].fine_row = static_cast<std::uint16_t>(fx.in_row);
    all[go].fine_col = static_cast<std::uint16_t>(fx.out_col);
    all[go].fine_row = static_cast<std::uint16_t>(fx.out_row);
    EXPECT(payroll_enlist(law, stay, w.entities_mutable()));
    EXPECT(payroll_enlist(law, go, w.entities_mutable()));
    const int h_stay = all[stay].attitude_hostility[fx.g];
    const int h_go = all[go].attitude_hostility[fx.g];
    w.debug_ai_payroll_prune(fx.g);
    EXPECT_EQ(static_cast<int>(law.payroll.size()), 1);
    EXPECT(on_payroll_of(all[stay], g));
    EXPECT(!on_payroll_of(all[go], g));
    EXPECT_EQ(static_cast<int>(all[stay].attitude_hostility[fx.g]), h_stay);
    EXPECT_EQ(static_cast<int>(all[go].attitude_hostility[fx.g]), std::min(255, 4 * h_go));
}

// 0x4B4AE0: even a head without a Patrol order contributes to
// the local mean while he is on +0x138. A different squad list does not.
GOC_TEST(w51l10_ai_assets_count_listed_patrol_head_between_orders) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    auto fx = w51l10_prune_fixture(ct ? &*ct : nullptr);
    EXPECT(fx.ok);
    if (!fx.ok) return;
    World& w = *fx.w;
    auto& all = w.entities_mutable().all_mutable();
    Entity& law = all[fx.law1 - 1];
    law.payroll.clear();
    const std::size_t paid = fx.police[0], head = fx.police[1];
    for (const auto i : {paid, head}) {
        all[i].fine_col = static_cast<std::uint16_t>(fx.in_col);
        all[i].fine_row = static_cast<std::uint16_t>(fx.in_row);
    }
    EXPECT(payroll_enlist(law, paid, w.entities_mutable()));
    all[paid].attitude_hostility[fx.g] = 161;
    all[head].attitude_hostility[fx.g] = 161;
    all[head].raw_tag = 18;
    auto& patrol = w.police_squads().squads(SquadList::Patrol);
    patrol.clear();
    patrol.emplace_back();
    patrol.back().head_index1 = static_cast<std::uint32_t>(head + 1);
    patrol.back().list = SquadList::Patrol;
    w.debug_ai_payroll_prune(fx.g);
    EXPECT_EQ(law.payroll.size(), 1u);
    patrol.back().list = SquadList::Guard;
    w.police_squads().squads(SquadList::Guard).push_back(patrol.back());
    patrol.clear();
    w.debug_ai_payroll_prune(fx.g);
    EXPECT(law.payroll.empty());
}

// An officer in the turf above 0x80 stays only while at or under the patrol mean; with
// no patrol squad in the turf the mean is 0, so every one above 0x80 goes.
GOC_TEST(w51l10_ai_assets_mean_zero_without_patrols) {
    if (!w51l10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = w51l10_crime_table();
    auto fx = w51l10_prune_fixture(ct ? &*ct : nullptr);
    if (!fx.ok) { std::printf("  (skipped: no AI gang fixture)\n"); return; }
    World& w = *fx.w;
    auto& all = w.entities_mutable().all_mutable();
    Entity& law = all[fx.law1 - 1];
    law.payroll.clear();
    const int g = static_cast<int>(fx.g);
    // Every police man leaves the turf for the count: no patrol head there.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag >= 17 && all[i].raw_tag <= 20) {
            all[i].fine_col = static_cast<std::uint16_t>(fx.out_col);
            all[i].fine_row = static_cast<std::uint16_t>(fx.out_row);
        }
    const std::size_t hot = fx.police[0], mild = fx.police[1];
    all[hot].attitude_hostility[fx.g] = 255;
    all[mild].attitude_hostility[fx.g] = 255;
    EXPECT(payroll_enlist(law, hot, w.entities_mutable()));
    EXPECT(payroll_enlist(law, mild, w.entities_mutable()));
    // Enlistment halved them: set the hot one to 0x90 (> 0x80) and the mild one to 0x80, then
    // move both into the turf.
    all[hot].attitude_hostility[fx.g] = 0x90;
    all[mild].attitude_hostility[fx.g] = 0x80;
    for (const std::size_t i : {hot, mild}) {
        all[i].attitude_fear[fx.g] = 0;
        all[i].fine_col = static_cast<std::uint16_t>(fx.in_col);
        all[i].fine_row = static_cast<std::uint16_t>(fx.in_row);
    }
    // They count as squads only with the Patrol order and the patrol role: they have neither.
    w.debug_ai_payroll_prune(fx.g);
    EXPECT_EQ(static_cast<int>(law.payroll.size()), 1);
    EXPECT(!on_payroll_of(all[hot], g));
    EXPECT(on_payroll_of(all[mild], g));
}
