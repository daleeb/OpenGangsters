// FBI: the F.B.I. agent pool: pool seeding from section 10 and from
// the generator (0x4F3EA0 / 0x425430), the opener's draw (0x4F6BC0: rand(0x158) % count, an empty
// pool leaves the crime pending), the detail's return at the pool tail (0x580360 LABEL_183), the
// pool's weekly (0x4F4340 @0x4F464F) and the GOCS v196 tail with its pre-v196 migration.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_gen.h"
#include "core/police/fbi_pool.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/constants.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::FbiAgent;
using goc::core::FbiDetailRec;
using goc::core::JusticeSystem;

namespace {

bool fbi_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec) &&
           fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

// Every draw is `v`; counts them.
class FbiFixedRng final : public goc::core::IRng {
public:
    explicit FbiFixedRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override {
        ++draws;
        return v_;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t v_;
};

std::size_t fbi_person(EntityStore& ents, std::uint8_t tag, int gang) {
    Entity e;
    e.id = 0xB1000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.loyalty = 250;
    e.fine_col = 40;
    e.fine_row = 40;
    ents.add(e);
    return ents.size() - 1;
}

CrimeEvent fbi_crime(JusticeSystem& js, int kind) {
    CrimeEvent c;
    c.serial = js.next_serial();
    js.set_next_serial(c.serial + 1);
    c.order_type = static_cast<std::uint8_t>(kind);
    c.state = CrimeState::Pending;
    c.owner = 1;
    c.gang = 0;
    c.col = 40;
    c.row = 40;
    c.suspicion = 100;
    c.grace = 3;
    return c;
}

const CrimeEvent* fbi_find(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

FbiAgent fbi_agent(std::uint8_t skill, std::uint8_t weapon = 9) {
    FbiAgent a;
    a.quartet = {skill, 30, 31, weapon};
    a.anim_set = weapon;
    return a;
}

// A jury pool so the justice pass has its juror civilians (as j2's set-ups).
void fbi_jury(EntityStore& ents) {
    for (int i = 0; i < 12; ++i) fbi_person(ents, 16, -1);
}

std::optional<goc::core::World> fbi_world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    wire_app_combat_tables(w);
    wire_app_crime_table(w);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

const goc::data::GameConstants* fbi_constants() {
    static const auto c =
        goc::data::GameConstants::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    return c ? &*c : nullptr;
}

}  // namespace

// 0x425430: eleven draws in order (rand 0x13B, 0x237, 0x238, then {0x13C, 0x13D} x 4), the +0x70
// base by the opponents byte (2 -> 128, other non-zero -> 100, 0 -> 80), the weapon thresholds
// 0xAA / 0xD2, +0x58 := +0x73 and the attitude arithmetic at the stock constants.
GOC_TEST(w51fbi_agent_roll_bytes) {
    struct Case { int diff; std::uint32_t skill_draw; int skill; int weapon; };
    const Case cases[] = {
        {0, 0x29, 0x29 + 80, 9},   // 121
        {1, 0x4A, 0x4A + 100, 2},  // 174: >= 0xAA, < 0xD2
        {2, 0x00, 128, 9},         // 128
        {2, 0x52, 0x52 + 128, 2},  // 210 = 0xD2: not below 0xD2 -> 3
        {3, 0x09, 0x09 + 100, 9},  // 109
        {1, 0x45, 0x45 + 100, 9},  // 169 = 0xA9
        {1, 0x46, 0x46 + 100, 2},  // 170 = 0xAA
        {2, 0x50, 0x50 + 128, 2},  // 208 = 0xD0 -> 2
    };
    for (const Case& c : cases) {
        std::vector<std::uint32_t> stat{c.skill_draw + 128u * 3u, 1000u + 15u, 2000u + 35u};
        std::vector<std::uint32_t> att;
        for (std::uint32_t k = 0; k < 4; ++k) {
            att.push_back(256u * 5u + 10u * (k + 1));   // hostility: r % 256
            att.push_back(128u * 7u + 20u * (k + 1));   // fear: r % 128 + 0
        }
        std::size_t si = 0, ai = 0;
        FbiAgent a;
        goc::core::roll_fbi_agent(
            a, c.diff, fbi_constants(), [&]() { return stat[si++]; },
            [&]() { return att[ai++]; });
        EXPECT_EQ(si, std::size_t{3});
        EXPECT_EQ(ai, std::size_t{8});
        const int want_weapon = c.skill >= 0xD2 ? 3 : c.weapon;
        EXPECT_EQ(static_cast<int>(a.quartet[0]), c.skill);
        EXPECT_EQ(static_cast<int>(a.quartet[1]), (1015 % 36) + 20);
        EXPECT_EQ(static_cast<int>(a.quartet[2]), (2035 % 36) + 20);
        EXPECT_EQ(static_cast<int>(a.quartet[3]), want_weapon);
        EXPECT_EQ(static_cast<int>(a.anim_set), want_weapon);
        for (std::size_t k = 0; k < 4; ++k) {
            const int h = (256 * 5 + 10 * (static_cast<int>(k) + 1)) % 256;
            const int f = (128 * 7 + 20 * (static_cast<int>(k) + 1)) % 128;
            EXPECT_EQ(static_cast<int>(a.hostility[k]), h);
            EXPECT_EQ(static_cast<int>(a.fear[k]), f);
            EXPECT_EQ(static_cast<int>(a.crime[k]), (250 + h - f) & 0xFF);
        }
    }
}

// An empty pool (count +0xE4 <= 0, @0x4F6BDD): nothing is drawn or written, the crime stays
// pending and is tried again next week; with one agent the opener takes exactly one more draw.
GOC_TEST(w51fbi_open_empty_pool_stays_pending) {
    int draws_empty = 0, draws_one = 0;
    for (const bool with_pool : {false, true}) {
        EntityStore ents;
        fbi_jury(ents);
        const std::size_t crook = fbi_person(ents, 29, 0);
        JusticeSystem js;
        CrimeEvent c = fbi_crime(js, 18);
        c.suspects.push_back(static_cast<std::uint32_t>(crook) + 1);
        const std::uint32_t serial = c.serial;
        js.crimes_mutable().push_back(c);
        if (with_pool) js.fbi().pool.push_back(fbi_agent(90));
        FbiFixedRng rng(4);
        (void)js.weekly_tick(ents, nullptr, rng);
        const CrimeEvent* got = fbi_find(js, serial);
        EXPECT(got != nullptr);
        if (!got) return;
        if (with_pool) {
            draws_one = rng.draws;
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Investigating));
            EXPECT_EQ(got->investigator_skill, 90);
            EXPECT(js.fbi().pool.empty());
            EXPECT_EQ(js.fbi().details.size(), std::size_t{1});
        } else {
            draws_empty = rng.draws;
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Pending));
            EXPECT_EQ(got->investigator_skill, -1);
            EXPECT(js.fbi().details.empty());
        }
    }
    EXPECT_EQ(draws_one - draws_empty, 1);
}

// 0x4F6BC0: idx = rand(0x158) % count; the agent leaves the pool at that index, the detail keeps
// +0x70 / +0x73 only (+0x71 / +0x72 = 0) and its crime takes his +0x70.
GOC_TEST(w51fbi_open_draws_agent) {
    EntityStore ents;
    fbi_jury(ents);
    const std::size_t crook = fbi_person(ents, 29, 0);
    JusticeSystem js;
    CrimeEvent c = fbi_crime(js, 18);
    c.suspects.push_back(static_cast<std::uint32_t>(crook) + 1);
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    js.fbi().pool = {fbi_agent(90), fbi_agent(140, 2), fbi_agent(200, 3)};
    FbiFixedRng rng(4);   // the gate (4 % 32) and idx = 4 % 3 = 1
    (void)js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = fbi_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Investigating));
    EXPECT_EQ(got->investigator_skill, 140);
    EXPECT_EQ(js.fbi().pool.size(), std::size_t{2});
    EXPECT_EQ(static_cast<int>(js.fbi().pool[0].quartet[0]), 90);
    EXPECT_EQ(static_cast<int>(js.fbi().pool[1].quartet[0]), 200);
    EXPECT_EQ(js.fbi().details.size(), std::size_t{1});
    if (js.fbi().details.empty()) return;
    const FbiDetailRec& d = js.fbi().details[0];
    EXPECT_EQ(d.crime_serial, serial);
    EXPECT_EQ(static_cast<int>(d.agent.quartet[0]), 140);
    EXPECT_EQ(static_cast<int>(d.agent.quartet[1]), 0);
    EXPECT_EQ(static_cast<int>(d.agent.quartet[2]), 0);
    EXPECT_EQ(static_cast<int>(d.agent.quartet[3]), 2);
}

// 0x580360 LABEL_183: a solved crime, an out-of-time crime and a crime another path dropped each
// disband their detail; the agent is appended at the pool tail with +0x70 / +0x73 and +0x71 /
// +0x72 / 0.
GOC_TEST(w51fbi_detail_returns_to_pool_tail) {
    for (const int how : {0, 1, 2}) {   // solved, out of time, dropped elsewhere
        EntityStore ents;
        fbi_jury(ents);
        const std::size_t crook = fbi_person(ents, 29, 0);
        JusticeSystem js;
        CrimeEvent c = fbi_crime(js, 18);
        c.suspects.push_back(static_cast<std::uint32_t>(crook) + 1);
        const std::uint32_t serial = c.serial;
        js.crimes_mutable().push_back(c);
        js.fbi().pool = {fbi_agent(90), fbi_agent(140, 2)};
        FbiFixedRng open_rng(how == 0 ? 31 : 3);   // idx = v % 2 -> 1 (v = 31) / 1 (v = 3)
        (void)js.weekly_tick(ents, nullptr, open_rng);
        EXPECT_EQ(js.fbi().details.size(), std::size_t{1});
        EXPECT_EQ(js.fbi().pool.size(), std::size_t{1});
        CrimeEvent* live = nullptr;
        for (CrimeEvent& k : js.crimes_mutable())
            if (k.serial == serial) live = &k;
        EXPECT(live != nullptr);
        if (!live || js.fbi().details.empty()) return;
        if (how == 1) live->grace = 0;
        if (how == 2) {
            live->state = CrimeState::Dropped;
            live->grace = 3;
        }
        // the roll: 100 + 140 + r > 255 solves (r = 31); r = 0 does not
        FbiFixedRng rng(how == 0 ? 31 : 0);
        const auto r = js.weekly_tick(ents, nullptr, rng);
        std::printf("  how %d: pool %zu details %zu fbi_solved %d\n", how, js.fbi().pool.size(),
                    js.fbi().details.size(), r.fbi_solved);
        EXPECT(js.fbi().details.empty());
        EXPECT_EQ(js.fbi().pool.size(), std::size_t{2});
        if (js.fbi().pool.size() != 2) return;
        EXPECT_EQ(static_cast<int>(js.fbi().pool[0].quartet[0]), 90);
        const FbiAgent& back = js.fbi().pool[1];
        EXPECT_EQ(static_cast<int>(back.quartet[0]), 140);
        EXPECT_EQ(static_cast<int>(back.quartet[1]), 0);
        EXPECT_EQ(static_cast<int>(back.quartet[2]), 0);
        EXPECT_EQ(static_cast<int>(back.quartet[3]), 2);
        if (how == 0) EXPECT_EQ(r.fbi_solved, 1);
    }
}

// 0x4F4340 @0x4F464F: the pool's weekly runs after the details' weeklies, before the custody
// walk, over the pool in order; the World's hook takes the draws, a bare JusticeSystem none.
GOC_TEST(w51fbi_pool_weekly_runs_after_the_details_in_pool_order) {
    std::vector<int> seen_skill;
    std::vector<int> draws_at;
    int draws_total_without = 0, draws_total_with = 0;
    for (const bool hook : {false, true}) {
        EntityStore ents;
        fbi_jury(ents);
        JusticeSystem js;
        js.fbi().pool = {fbi_agent(11), fbi_agent(22), fbi_agent(33)};
        if (hook)
            js.set_fbi_agent_weekly([&](FbiAgent& a, goc::core::IRng& rng) {
                seen_skill.push_back(a.quartet[0]);
                draws_at.push_back(static_cast<int>(rng.next_u32() % 4u));
            });
        FbiFixedRng rng(7);
        (void)js.weekly_tick(ents, nullptr, rng);
        (hook ? draws_total_with : draws_total_without) = rng.draws;
    }
    EXPECT_EQ(draws_total_with - draws_total_without, 3);   // one per agent
    EXPECT_EQ(seen_skill.size(), std::size_t{3});
    if (seen_skill.size() == 3) {
        EXPECT_EQ(seen_skill[0], 11);
        EXPECT_EQ(seen_skill[1], 22);
        EXPECT_EQ(seen_skill[2], 33);
    }
}

// Scene1 ships 100 tag-19 records and no details (504); the pool is those
// records in file order, with each record's +0x70 / +0x73. Every stock scene ships no details.
GOC_TEST(w51fbi_pool_seeded_from_section10) {
    if (!fbi_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fbi_world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& staff = w->scenario_extras().force.fbi_staff;
    const auto& pool = w->justice().fbi().pool;
    EXPECT_EQ(pool.size(), std::size_t{100});
    EXPECT_EQ(staff.size(), std::size_t{100});
    EXPECT(w->justice().fbi().details.empty());
    if (pool.size() != 100 || staff.size() != 100) return;
    for (const std::size_t i : {std::size_t{0}, std::size_t{37}, std::size_t{99}}) {
        EXPECT_EQ(static_cast<int>(pool[i].quartet[0]), static_cast<int>(staff[i].police_stats[0]));
        EXPECT_EQ(static_cast<int>(pool[i].quartet[3]), static_cast<int>(staff[i].police_stats[3]));
        EXPECT_EQ(pool[i].id, staff[i].id);
    }
}

GOC_TEST(w51fbi_all_stock_scenes_have_no_details) {
    if (!fbi_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int scenes = 0;
    for (const auto& de : fs::directory_iterator(fs::path(GOC_GAME_ROOT) / "Scenarios")) {
        const std::string name = de.path().stem().string();
        if (de.path().extension() != ".dat" || name.rfind("Scene", 0) != 0) continue;
        auto w = fbi_world_of(name);
        if (!w) continue;
        ++scenes;
        const auto& f = w->scenario_extras().force;
        if (!f.ok) continue;
        EXPECT_EQ(f.fbi_agents.size(), std::size_t{0});
        EXPECT_EQ(w->justice().fbi().pool.size(), f.fbi_staff.size() - f.fbi_pool_from);
        EXPECT(w->justice().fbi().details.empty());
    }
    std::printf("  %d stock scenes\n", scenes);
    EXPECT(scenes > 0);
}

namespace {

std::optional<goc::core::CityGenResult> fbi_gen(std::uint32_t seed, int ai_difficulty) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    static std::vector<std::string> ver, hor;
    if (ver.empty()) goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.ai_difficulty = ai_difficulty;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, fbi_constants());
}

}  // namespace

// A generated city's pool is Constants[9] (100) agents, every home the F.B.I.'s fine
// door (0x4F3EA0), rolled by 0x425430 (+0x70 in 80 / 100 / 128 + 0..127);
// the generator is deterministic; a pre-v196 regeneration rolls none.
GOC_TEST(w51fbi_gen_city_pool) {
    if (!fbi_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int diff : {0, 1, 2}) {
        auto r = fbi_gen(777, diff);
        auto r2 = fbi_gen(777, diff);
        EXPECT(r.has_value() && r2.has_value());
        if (!r || !r2) return;
        EXPECT_EQ(r->fbi_pool.size(), std::size_t{100});
        EXPECT_EQ(r->fbi_pool.size(), r2->fbi_pool.size());
        const int base = diff == 2 ? 128 : (diff == 0 ? 80 : 100);
        for (std::size_t i = 0; i < r->fbi_pool.size(); ++i) {
            const FbiAgent& a = r->fbi_pool[i];
            EXPECT_EQ(static_cast<int>(a.fine_col), r->civic_door[2][0]);
            EXPECT_EQ(static_cast<int>(a.fine_row), r->civic_door[2][1]);
            EXPECT(a.quartet[0] >= base && a.quartet[0] < base + 128);
            EXPECT(a.quartet[1] >= 20 && a.quartet[1] < 56);
            if (i < r2->fbi_pool.size()) {
                EXPECT_EQ(static_cast<int>(a.quartet[0]),
                          static_cast<int>(r2->fbi_pool[i].quartet[0]));
                EXPECT_EQ(static_cast<int>(a.hostility[2]),
                          static_cast<int>(r2->fbi_pool[i].hostility[2]));
            }
        }
        EXPECT(r->fbi_zeal >= 128 && r->fbi_zeal < 208);
    }
}

namespace {

std::uint32_t fbi_fnv(const std::uint8_t* p, std::size_t n) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

}  // namespace

// GOCS v196: the pool and the details (ids included) round-trip; a pre-v196 save (the tail cut off, the stamp
// and the checksum patched) migrates: the scene's pool minus one agent per open F.B.I.
// investigation, which becomes that crime's detail.
GOC_TEST(w51fbi_gocs_roundtrip_and_pre_v196_migration) {
    if (!fbi_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fbi_world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const fs::path tmp = fs::temp_directory_path() / "goc_w51fbi_roundtrip.sav";
    const fs::path old = fs::temp_directory_path() / "goc_w51fbi_pre194.sav";
    // an open investigation with no detail record (what a pre-v196 save holds)
    CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 18;
    c.state = CrimeState::Investigating;
    c.owner = 1;
    c.investigator_skill = 128;
    c.investigation_weeks = 4;
    c.grace = 3;
    c.col = 40;
    c.row = 40;
    w->justice().crimes_mutable().push_back(c);
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp.string()));
    // round trip: a drawn detail and a reordered pool come back as saved
    {
        auto w2 = fbi_world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        auto& f = w->justice().fbi();
        FbiAgent d = f.pool[3];
        f.pool.erase(f.pool.begin() + 3);
        f.details.push_back(FbiDetailRec{0x80000007u, c.serial, d});
        EXPECT(goc::core::save_world_state(*w, "Scene1", old.string()));
        EXPECT(goc::core::load_world_state(*w2, "Scene1", old.string()));
        const auto& g = w2->justice().fbi();
        EXPECT_EQ(g.pool.size(), std::size_t{99});
        EXPECT_EQ(g.details.size(), std::size_t{1});
        if (g.pool.size() == 99 && g.details.size() == 1) {
            EXPECT_EQ(g.details[0].crime_serial, c.serial);
            EXPECT_EQ(g.details[0].id, 0x80000007u);
            EXPECT_EQ(static_cast<int>(g.details[0].agent.quartet[0]),
                      static_cast<int>(d.quartet[0]));
            EXPECT_EQ(static_cast<int>(g.pool[3].quartet[0]),
                      static_cast<int>(f.pool[3].quartet[0]));
        }
        f.pool.insert(f.pool.begin() + 3, d);   // restore
        f.details.clear();
    }
    // the pre-v196 file: cut the tail (pool 100 + details 0), stamp 193, repatch the checksum
    std::ifstream in(tmp, std::ios::binary);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in),
                                    std::istreambuf_iterator<char>()};
    in.close();
    const std::size_t agent = 4 + 2 + 1 + 1 + 1 + 1 + 1 + 4 + 2 + 2 + 1 + 1 + 4 + 1 + 4 + 4 + 4;
    const std::size_t tail = 4 + 100 * agent + 4 + 4;
    EXPECT(bytes.size() > tail + 12);
    if (bytes.size() <= tail + 12) return;
    bytes.resize(bytes.size() - tail);
    const std::uint32_t v = 193;
    std::memcpy(bytes.data() + 4, &v, 4);
    const std::uint32_t fnv = fbi_fnv(bytes.data() + 12, bytes.size() - 12);
    std::memcpy(bytes.data() + 8, &fnv, 4);
    {
        std::ofstream out(old, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    auto w3 = fbi_world_of("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", old.string()));
    const auto& g = w3->justice().fbi();
    EXPECT_EQ(g.pool.size(), std::size_t{99});
    EXPECT_EQ(g.details.size(), std::size_t{1});
    if (g.details.size() == 1) EXPECT_EQ(g.details[0].crime_serial, c.serial);
    std::error_code ec;
    fs::remove(tmp, ec);
    fs::remove(old, ec);
}

// 0x580360 @0x580380: each detail takes its own 0x5D1EC0 first, before its crime roll, in list
// order, then the pool's agents follow (0x4F4340 @0x4F464F).
GOC_TEST(w51fbi_each_detail_takes_its_own_weekly_before_the_pool) {
    EntityStore ents;
    fbi_jury(ents);
    JusticeSystem js;
    std::vector<int> order;   // quartet[0] of whoever took the weekly, in order
    js.set_fbi_agent_weekly(
        [&](FbiAgent& a, goc::core::IRng&) { order.push_back(a.quartet[0]); });
    for (int k = 0; k < 2; ++k) {
        CrimeEvent c = fbi_crime(js, 18);
        c.state = CrimeState::Investigating;
        c.investigator_skill = 50 + k;
        c.investigator_index1 = 0x80000001u + static_cast<std::uint32_t>(k);
        js.crimes_mutable().push_back(c);
        js.fbi().details.push_back(
            FbiDetailRec{0x80000001u + static_cast<std::uint32_t>(k), c.serial, fbi_agent(static_cast<std::uint8_t>(50 + k))});
    }
    js.fbi().pool = {fbi_agent(7), fbi_agent(8)};
    FbiFixedRng rng(0);
    (void)js.weekly_tick(ents, nullptr, rng);
    EXPECT_EQ(order.size(), std::size_t{4});
    if (order.size() == 4) {
        EXPECT_EQ(order[0], 50);
        EXPECT_EQ(order[1], 51);
        EXPECT_EQ(order[2], 7);
        EXPECT_EQ(order[3], 8);
    }
}

// GX10 (0x4F4340 @0x4F4618 + the node recycle at 0x580360 LABEL_183): when a detail that is not
// the list head dissolves, the walk ends and the later details take no weekly this week; a head
// that dissolves leaves the walk going.
GOC_TEST(w51fbi_gx10_walk_ends_after_a_dissolved_non_head_detail) {
    for (const bool head_goes : {false, true}) {
        EntityStore ents;
        fbi_jury(ents);
        JusticeSystem js;
        int weeklies = 0;
        js.set_fbi_agent_weekly([&](FbiAgent&, goc::core::IRng&) { ++weeklies; });
        for (int k = 0; k < 3; ++k) {
            CrimeEvent c = fbi_crime(js, 18);
            c.state = CrimeState::Investigating;
            c.investigator_skill = 10;   // never solves at rand 0 (100 + 10 + 0)
            c.grace = 3;
            c.investigator_index1 = 0x80000001u + static_cast<std::uint32_t>(k);
            // the dissolving one: its crime is gone (no crime row)
            const bool dies = (head_goes ? k == 0 : k == 1);
            if (!dies) js.crimes_mutable().push_back(c);
            js.fbi().details.push_back(FbiDetailRec{0x80000001u + static_cast<std::uint32_t>(k),
                                                    c.serial, fbi_agent(10)});
        }
        FbiFixedRng rng(0);
        (void)js.weekly_tick(ents, nullptr, rng);
        std::printf("  head_goes %d: weeklies %d details %zu pool %zu\n", head_goes ? 1 : 0,
                    weeklies, js.fbi().details.size(), js.fbi().pool.size());
        EXPECT_EQ(js.fbi().details.size(), std::size_t{2});
        EXPECT_EQ(js.fbi().pool.size(), std::size_t{1});
        // detail-walk weeklies: head dissolves -> all 3 (the new head is re-walked); middle
        // dissolves -> 2 (the third never ran); plus one for the returned pool agent
        EXPECT_EQ(weeklies, head_goes ? 3 + 1 : 2 + 1);
    }
}

// 0x4F5AE0: a state 4..7 crime with a null +0x2C takes a random street detail,
// rand(0x23C) % count, while the F.B.I. holds any; one that is linked, or no detail, draws nothing.
GOC_TEST(w51fbi_state4_crime_with_null_link_takes_a_street_detail) {
    int draws_without = 0, draws_with = 0;
    for (const bool details : {false, true}) {
        EntityStore ents;
        fbi_jury(ents);
        JusticeSystem js;
        CrimeEvent c = fbi_crime(js, 18);
        c.state = CrimeState::Concluded;   // 7
        c.investigator_index1 = 0;
        js.crimes_mutable().push_back(c);
        if (details) {
            CrimeEvent w = fbi_crime(js, 18);
            w.state = CrimeState::Investigating;
            w.investigator_skill = 10;
            w.investigator_index1 = 0x80000001u;
            w.grace = 3;
            js.crimes_mutable().push_back(w);
            js.fbi().details.push_back(FbiDetailRec{0x80000001u, w.serial, fbi_agent(10)});
            js.fbi().details.push_back(FbiDetailRec{0x80000002u, 0, fbi_agent(11)});
        }
        FbiFixedRng rng(1);
        (void)js.weekly_tick(ents, nullptr, rng);
        (details ? draws_with : draws_without) = rng.draws;
        if (details) {
            const CrimeEvent* got = fbi_find(js, c.serial);
            EXPECT(got != nullptr);
            // idx = 1 % 2 = 1 -> the second detail (the first pass runs before the weekly of
            // the details? no: the details' weeklies run first and the orphan 0x80000002 returns
            // to the pool, so one detail is left: 1 % 1 = 0)
            if (got) EXPECT(got->investigator_index1 == 0x80000001u);
        } else {
            const CrimeEvent* got = fbi_find(js, c.serial);
            EXPECT(got != nullptr);
            if (got) EXPECT_EQ(got->investigator_index1, 0u);
        }
    }
    EXPECT(draws_with > draws_without);
}
