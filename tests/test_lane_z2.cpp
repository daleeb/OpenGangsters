// (2026-11-21): the AI's recruiting - the specialist hire off +0x27C only
// and g2's week-1 list against capture C29.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool z2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> z2_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int z2_env_int(const char* name, int def) {
#ifdef _MSC_VER
    char buf[16];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
    return def;
#else
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
#endif
}

// Q1's idle set-up (test_lane_q1.cpp q1_idle): the app's tables, week 24000, scenario byte
// 0, speed 4, the people bank.
std::optional<World> z2_idle_scene1(int burn) {
    auto w = z2_scene1();
    if (!w || !w->grid()) return std::nullopt;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    return w;
}

}  // namespace

// Probe (GOC_Z2_PROBE=1; GOC_Z2_BURN, default 0; GOC_Z2_WEEKS, default 3): C29's Scene1
// readings like for like. Each rival's +0x27C as it grows inside the week
// (the week tick, against C29's t / 30), then at each rollover its members and list. With
// GOC_SIM_LOG_FILE set the Recruit exec logs each listing ("recruit: gN listed").
GOC_TEST(z2_probe_recruit_lists_by_counter) {
    if (z2_env_int("GOC_Z2_PROBE", 0) == 0) { std::printf("  (skipped: GOC_Z2_PROBE unset)\n"); return; }
    if (!z2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = z2_idle_scene1(z2_env_int("GOC_Z2_BURN", 0));
    EXPECT(w.has_value());
    if (!w) return;
    const int weeks = z2_env_int("GOC_Z2_WEEKS", 3);
    int guard = 0;
    for (int wk = 0; wk <= weeks; ++wk) {
        std::array<std::size_t, 4> seen{};
        while (w->week() < static_cast<std::uint32_t>(wk) && ++guard < 400000) {
            w->advance(0.25);
            for (std::size_t g = 1; g <= 3; ++g) {
                const std::size_t n = w->recruit_list(g).size();
                if (n > seen[g] && w->week() + 1 == static_cast<std::uint32_t>(wk))
                    std::printf("  [wk %u t %llu/%u] g%zu list %zu\n", w->week(),
                                static_cast<unsigned long long>(w->week_progress_ticks()),
                                w->ticks_per_week(), g, n);
                seen[g] = n;
            }
        }
        const auto& all = w->entities().all();
        std::printf("  wk %u:", w->week());
        for (int g = 1; g <= 3; ++g) {
            int members = 0;
            for (const Entity& e : all)
                if (e.kind == EntityKind::Person && e.alive && e.gang == g) ++members;
            std::printf(" g%d mem %d strength %d list %zu;", g, members,
                        w->gang_list_strength(static_cast<std::size_t>(g)),
                        w->recruit_list(static_cast<std::size_t>(g)).size());
        }
        std::printf("\n");
    }
}

// Ext6C.07, 0x564850 at t30, solo_m.log L2226/2231. The two Recruit
// walks after the door scans. Each replay starts at the recorded draw
// state, independently of the generator used by an imported save.
GOC_TEST(z2_recruit_walk_pavement_and_draws) {
    if (!z2_install_present()) { std::printf("  (skipped: no install)\\n"); return; }
    auto w = z2_scene1();
    EXPECT(w && w->grid());
    if (!w || !w->grid()) return;
    const auto check = [&](int x, int y, int sx, int sy, int tx, int ty, int tsx, int tsy,
                           std::uint32_t seed, std::uint32_t end, std::size_t count,
                           int turn_x, int turn_y) {
        goc::core::Msvc1998Rng rng(seed);
        std::vector<goc::core::MovementSystem::WorldGoal> out;
        EXPECT(w->movement().route_goals(0, x, y, sx, sy, tx, ty, tsx, tsy, 0, out,
                                         nullptr, &rng, true));
        EXPECT_EQ(out.size(), count);
        if (out.size() < 2) return;
        EXPECT_EQ(out[1].x, turn_x);
        EXPECT_EQ(out[1].y, turn_y);
        EXPECT_EQ(out.back().x, tx * 96 + tsx);
        EXPECT_EQ(out.back().y, ty * 96 + tsy);
        std::uint64_t state = 0;
        EXPECT(rng.capture_state(state));
        EXPECT_EQ(state, static_cast<std::uint64_t>(end));
    };
    check(144, 82, 14, 58, 120, 107, 83, 25, 2441526292u, 3644359536u, 7,
          144 * 96 + 26, 80 * 96 + 74);
    check(80, 67, 90, 38, 112, 94, 25, 13, 3493225229u, 3236288661u, 4,
          80 * 96 + 69, 94 * 96 + 13);
}

// R5 CAP B. Replay the actual captured autosave. The seed by itself does
// not identify the layout or the four fronts. This is an opt-in diagnostic,
// independent of the installed save slots and of the Z2 scene probes.
GOC_TEST(ext5_captured_idle_city) {
    char path[2048]{};
#ifdef _MSC_VER
    std::size_t len = 0;
    if (getenv_s(&len, path, sizeof(path), "GOC_CAP_SAVE") != 0 || len == 0) return;
#else
    const auto* value = std::getenv("GOC_CAP_SAVE");
    if (!value) return;
    std::snprintf(path, sizeof(path), "%s", value);
#endif
    std::ifstream in(path, std::ios::binary);
    EXPECT(in.good());
    if (!in) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto data = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(data, secs);
    World w;
    const bool loaded = w.load(secs, true);
    EXPECT(loaded && w.grid());
    if (!loaded || !w.grid()) return;
    w.apply_retail_overlay();
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    wire_app_chargen_table(w);
    wire_app_crime_table(w);
    wire_app_economics_table(w);
    wire_app_people_bank(w);
    w.set_ticks_per_week(24000);
    // CAP2. Read the saved opponents byte (section 25, city+0x25BD)
    // for the two replay modes. Keep the R5 diagnostic at Normal.
    const int cap6 = z2_env_int("GOC_CAP6", 0);
    const bool walk = cap6 == 2;
    if (cap6) {
        const auto settings = goc::data::peek_retail_save(secs).settings_blob;
        EXPECT(settings.has_value());
        if (!settings) return;
        w.set_opponents_ai((*settings)[0x15]);
        std::printf("C6 opponents %d\n", w.opponents_ai());
    } else {
        w.set_opponents_ai(1);
    }
    w.scheduler().set_speed_level(4);
    // Trace just the first advance without consuming extra draws.
    // Compare with 0x712500, seeded by 0x7124F0.
    if (cap6) {
        std::printf("C6 seed %08x state %llx mode %d\n", unsigned(w.grid()->rng_seed()),
                    static_cast<unsigned long long>(w.debug_rng_state()), cap6);
        w.enable_draw_trace(true);
    }
    const auto& grid = *w.grid();
    EXPECT(w.gangs().size() >= 4u);
    if (w.gangs().size() < 4u) return;
    std::array<const Cell*, 4> hq{}, front{};
    for (std::size_t g = 0; g < 4; ++g) {
        const auto& gang = w.gangs()[g];
        hq[g] = grid.at(gang.hq_col, gang.hq_row);
        const auto* b = hq[g];
        if (b && b->premises)
            front[g] = grid.at(b->premises->tile_col, b->premises->tile_row);
        std::printf("CAP g%zu hq %d,%d front %d,%d cash %lld\n", g,
                    int(gang.hq_col), int(gang.hq_row), front[g] ? int(front[g]->fine_col) : -1,
                    front[g] ? int(front[g]->fine_row) : -1, static_cast<long long>(gang.cash));
    }
    EXPECT(hq[0] && front[0]);
    if (!hq[0] || !front[0]) return;
    std::array<int, 4> seen{-1, -1, -1, -1};
    auto show = [&] {
        std::printf("CAP week %u outcome %d cash %lld\n", w.week(), int(w.outcome()),
                    static_cast<long long>(w.gangs()[0].cash));
        const auto& roster = w.entities().all();
        const auto runner = front[0]->runner_entity;
        const auto* man = runner && runner <= roster.size() ? &roster[runner - 1] : nullptr;
        std::printf("CAP front c%u type %d class %d id %u gang %d profit %d lv %d\n",
                    w.week(), int(front[0]->type), man ? int(man->raw_tag) : -1,
                    man ? unsigned(man->id) : 0u, int(front[0]->runner_gang),
                    int(front[0]->biz_profit), int(front[0]->land_value));
        if (const auto* ec = w.econ_state(); cap6 && ec && front[0]->biz_kind < ec->records.size()) {
            // 0x46EE80, capacity before / after the rollover.
            const auto& r = ec->records[front[0]->biz_kind];
            std::printf("C6 market c%u kind %u CC %d NP %d\n", w.week(), unsigned(front[0]->biz_kind),
                        int(r.city_capacity), int(r.number_present));
        }
        if (!w.last_week().gang_ledgers.empty()) {
            const auto& l = w.last_week().gang_ledgers.front();
            std::printf("CAP ledger c%u legal %lld illegal %lld sales %lld wages %lld expenses %lld levy %lld\n",
                        w.week(), static_cast<long long>(l.legal_income),
                        static_cast<long long>(l.illegal_income), static_cast<long long>(l.sales_income),
                        static_cast<long long>(l.wages_paid), static_cast<long long>(l.expense_total()),
                        static_cast<long long>(l.levy_taken));
        }
    };
    show();
    std::vector<int> raid_phase;
    int guard = 0;
    // As in SG4, advance can continue after the latch. This is diagnostic
    // only. Keep the first outcome visible, never add cash or revive a boss.
    bool latched = false;
    // Scene1 rival pair from 0x4D8950 and 0x4CF0A0. Sample Pos6
    // and the installed order, including the first change of destination.
    auto sample = [&] {
        const auto& v = w.entities().all();
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto& m = v[i];
            if ((m.id != 16230 && m.id != 16275) || !m.alive || m.kind != EntityKind::Person) continue;
            const auto* q = w.orders().queue(i);
            const auto* o = q ? q->current() : nullptr;
            std::printf("C6 walk c%u t%llu g%d id%u class%d at %d,%d,%d,%d order %d ph%d to %d,%d\n",
                        w.week(), static_cast<unsigned long long>(w.week_progress_ticks()),
                        int(m.gang), unsigned(m.id), int(m.raw_tag), int(m.fine_col), int(m.fine_row),
                        int(m.sub_x), int(m.sub_y), o ? int(o->kind) : -1, o ? int(o->phase()) : -1,
                        o ? int(o->dest_col) : -1, o ? int(o->dest_row) : -1);
        }
    };
    // 0x4CF0A0. Sites and counts cannot identify the two
    // contested pairs. Record order on +27C before the week-end hire pass.
    std::vector<std::uint32_t> listed[4];
    const auto sample_lists = [&] {
        if (w.week() != 0) return;
        for (std::size_t gang = 0; gang < 4; ++gang) {
            const auto& ids = w.recruit_list(gang);
            while (listed[gang].size() < ids.size()) {
                const auto slot = listed[gang].size();
                const auto key = ids[slot];
                listed[gang].push_back(key);
                const auto& all = w.entities().all();
                EXPECT(key > 0 && key <= all.size());
                if (key == 0 || key > all.size()) continue;
                const auto& m = all[key - 1];
                std::printf("C6 listed c%u t%llu g%zu slot%zu id%u at %d,%d\n",
                            w.week(), static_cast<unsigned long long>(w.week_progress_ticks()),
                            gang, slot, unsigned(m.id), int(m.fine_col), int(m.fine_row));
            }
        }
    };
    if (walk) sample();
    while (w.week() < (walk ? 1u : 12u) && ++guard < 400000) {
        const auto last = w.week();
        w.advance(walk ? 0.03 : 0.25);
        if (cap6 && guard == 1) {
            const auto* d = w.draw_trace();
            EXPECT(d != nullptr);
            if (d) {
                std::printf("C6 first advance %zu draws\n", d->size());
                for (std::size_t i = 0; i < std::min<std::size_t>(d->size(), 32); ++i)
                    std::printf("C6 draw %zu actor%u sys%d value%u\n", i, unsigned((*d)[i].actor),
                                int((*d)[i].sys), unsigned((*d)[i].value));
            }
            w.enable_draw_trace(false);
        }
        if (walk) {
            sample();
            sample_lists();
        }
        for (std::size_t g = 1; g < 4; ++g) {
            const auto side = static_cast<int>(g);
            const int mask = (hq[0]->known_to(side) ? 1 : 0) | (front[0]->known_to(side) ? 2 : 0);
            if (mask == seen[g]) continue;
            seen[g] = mask;
            std::printf("CAP c%u t%llu g%zu known %d\n", w.week(),
                        static_cast<unsigned long long>(w.week_progress_ticks()), g, mask);
        }
        const auto& actors = w.entities().all();
        raid_phase.resize(actors.size(), -1);
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const auto& man = actors[i];
            if (man.kind != EntityKind::Person || !man.alive || man.gang < 1 || man.gang > 3)
                continue;
            const auto* q = w.orders().queue(i);
            const auto* o = q ? q->current() : nullptr;
            const int ph = o && o->kind == goc::core::OrderKind::Raid ? int(o->phase()) : -1;
            if (ph >= 0 && ph != raid_phase[i])
                std::printf("CAP raid c%u g%d id%u phase %d pos %d,%d target %d,%d\n",
                            w.week(), int(man.gang), unsigned(man.id), ph, int(man.fine_col),
                            int(man.fine_row), int(o->dest_col), int(o->dest_row));
            raid_phase[i] = ph;
        }
        const bool ended = w.outcome() != goc::core::Outcome::None;
        if (w.week() != last || (ended && !latched)) show();
        if (ended && !latched) std::puts("CAP outcome latched. Later ticks are diagnostic only.");
        latched = latched || ended;
    }
    if (walk) {
        const auto& all = w.entities().all();
        for (std::size_t gang = 1; gang < 4; ++gang) {
            std::printf("C6 retained c%u g%zu", w.week(), gang);
            for (const auto key : listed[gang]) {
                if (key && key <= all.size() && all[key - 1].gang == static_cast<int>(gang))
                    std::printf(" %u", unsigned(all[key - 1].id));
            }
            std::puts("");
        }
    }
    EXPECT(guard < 400000);
}

namespace {

bool z2_on_reserve(const World& w, std::uint32_t i1) {
    const auto& r = w.reserve_list();
    return std::find(r.begin(), r.end(), i1) != r.end();
}

// The first free, live reserve man of `tag` on the map (index + 1), or 0.
std::uint32_t z2_free_reserve_man(const World& w, std::uint8_t tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang < 0 && e.raw_tag == tag &&
            e.on_map() && z2_on_reserve(w, static_cast<std::uint32_t>(i + 1)))
            return static_cast<std::uint32_t>(i + 1);
    }
    return 0;
}

}  // namespace

// Retail's Recruit Lawyer 0x676D60 walks only the gang's
// +0x27C list for a tag 27 (the list walk @0x676DE8-@0x676ECA); with none listed it
// goes to the latch +0x49 and the kind-15 batch over the marked blocks (@0x677120). The
// recode's reduction also hired a free lawyer standing on a site the gang knows (P3, 5c8690e7).
GOC_TEST(z2_ai_lawyer_hire_takes_no_free_man_off_a_known_site) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();   // the supply staffs the sites from the reserve
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g) && e.raw_tag == 27)
            e.alive = false;
    w->debug_set_gang_cash(g, 10000000);   // affordable
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    std::vector<std::size_t> free_lawyers;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.raw_tag != 27 ||
            !e.on_map() || !z2_on_reserve(*w, static_cast<std::uint32_t>(i + 1)))
            continue;
        goc::core::reveal_cell_to_gang(*grid, e.fine_col, e.fine_row, static_cast<int>(g));
        free_lawyers.push_back(i);
    }
    EXPECT(!free_lawyers.empty());
    EXPECT(w->recruit_list(g).empty());
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  %zu free lawyers on known sites; slot after the task #%u\n", free_lawyers.size(),
                w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
    for (const std::size_t i : free_lawyers) EXPECT_EQ(all[i].gang, -1);
}

// Nor does 0x676D60 seat a tag 27 of the gang's own who is not in the slot (the
// recode's member loop): the slot +0x48C is filled only off +0x27C.
GOC_TEST(z2_ai_lawyer_slot_is_not_refilled_from_the_gang) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    const auto& all = w->entities().all();
    const std::uint32_t l1 = gd.attorney_index1;
    EXPECT(l1 != 0 && l1 <= all.size());
    if (l1 == 0 || l1 > all.size()) return;
    EXPECT_EQ(all[l1 - 1].gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(all[l1 - 1].raw_tag), 27);
    gd.attorney_index1 = 0;   // the slot empties; the man stays a member
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  set-up lawyer #%u, slot after the task #%u\n", l1, w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
}

// The man off +0x27C goes through the register 0x6D8D10 (0x676D60 L220 /
// 0x6768D0 @0x676BAC.., thunk 0x4059C0), which sets him down at the HQ +0x2D0 (L28), and
// Recruit Accountant 0x6768D0 takes the first tag 26 on the list with no money test (the walk
// @0x67695C-@0x6769EC compares the tag only; the hit arm @0x676BAC goes straight to the
// release / register), where Recruit Lawyer gates on its two clauses (0x676D60 L107).
GOC_TEST(z2_ai_specialist_hire_takes_the_listed_man_through_the_register) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    EXPECT(gd.hq_col >= 0 && gd.hq_row >= 0);
    // The lawyer: affordable, one listed.
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    const std::uint32_t law = z2_free_reserve_man(*w, 27);
    EXPECT(law != 0);
    if (law == 0) return;
    w->debug_list_recruit(g, law);
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    const Entity& L = all[law - 1];
    std::printf("  lawyer #%u: slot #%u, gang %d at (%u,%u), HQ (%d,%d)\n", law,
                w->gangs()[g].attorney_index1, L.gang, L.fine_col, L.fine_row, gd.hq_col,
                gd.hq_row);
    EXPECT_EQ(w->gangs()[g].attorney_index1, law);
    EXPECT_EQ(L.gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(L.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(L.fine_row), gd.hq_row);
    EXPECT(std::find(w->recruit_list(g).begin(), w->recruit_list(g).end(), law) ==
           w->recruit_list(g).end());
    // The accountant: no money at all (neither clause of 0x676D60 L107 would hold), one listed.
    if (gd.accountant_index1 != 0 && gd.accountant_index1 <= all.size())
        all[gd.accountant_index1 - 1].alive = false;
    gd.accountant_index1 = 0;
    const std::uint32_t acc = z2_free_reserve_man(*w, 26);
    EXPECT(acc != 0);
    if (acc == 0) return;
    w->debug_list_recruit(g, acc);
    w->debug_set_gang_cash(g, 0);
    w->debug_ai_recruit_specialist(g, 26);
    std::printf("  accountant #%u at cash 0: slot #%u, gang %d\n", acc,
                w->gangs()[g].accountant_index1, all[acc - 1].gang);
    EXPECT_EQ(w->gangs()[g].accountant_index1, acc);
    EXPECT_EQ(all[acc - 1].gang, static_cast<int>(g));
}
