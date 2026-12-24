// Lane BODIES (1.4, 2026-12-11), the limbo bank and the "died" mark.
// Retail: the Die ends append the dead man to the city's bank +0x24 (0x6F22D0, 0x5D2740
// L1015 / L1916, 0x516A70 L1640, 0x425A90 L1117, 0x4C3DD0 L1081); World_cleanup_week 0x663A00 (rollover
// step 34) walks it in list order: a man held by a crime record (+0x50, 0x405BFF) is skipped, one of age
// <= 1 gets one more (+0x24 bits 30-31), an older one is unlinked (0x40204A), taken off the cells
// (0x405FD3 -> 0x712810) and deleted. The recode keeps a deleted gang man's slot as a tombstone
// (World::destroy_person) and the "died" mark (Entity::died) for the news readers.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/entity/person_class.h"
#include "core/police/justice.h"
#include "core/sim/news_digest.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::NewsDigestFeed;
using goc::core::World;

namespace {

bool load_scene1(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// A live gang man of class 28 / 29 (not a lieutenant record, which is class 31), standing on the map.
std::uint32_t pick_hood(const World& w, std::uint32_t skip1 = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (i1 == skip1 || e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.custody ||
            e.aboard)
            continue;
        const int cls = goc::core::person_class(e, i1, &w.gang_boss_indices());
        if (cls == 28 || cls == 29) return i1;
    }
    return 0;
}

// A live civilian (class 16).
std::uint32_t pick_civilian(const World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && !e.custody && !e.aboard && e.raw_tag == 16)
            return static_cast<std::uint32_t>(i + 1);
    }
    return 0;
}

bool on_bank(const World& w, std::uint32_t i1) {
    const auto& l = w.limbo_list();
    return std::find(l.begin(), l.end(), i1) != l.end();
}

}  // namespace

// 0x663A00 over the Die ends' bank: a dead hood lies for two rollovers and goes at the third.
GOC_TEST(bodies_dead_hood_lies_three_rollovers_then_goes_0x663A00) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t h = pick_hood(w);
    EXPECT(h != 0);
    if (!h) return;
    EXPECT(!on_bank(w, h));
    w.debug_kill_person(h, 2);
    w.debug_track_limbo();
    EXPECT(on_bank(w, h));                                  // the Die end's append (0x6F22D0 L2254)
    EXPECT(w.entities().all()[h - 1].died);                 // the mark
    EXPECT_EQ(static_cast<int>(w.entities().all()[h - 1].body_age), 0);
    w.debug_week_cleanup_bodies();                          // rollover 1: age 1
    EXPECT(on_bank(w, h));
    EXPECT(!w.entities().all()[h - 1].corpse_swept);
    w.debug_week_cleanup_bodies();                          // rollover 2: age 2
    EXPECT(on_bank(w, h));
    EXPECT(!w.entities().all()[h - 1].corpse_swept);
    EXPECT(w.entities().all()[h - 1].kind == EntityKind::Person);
    w.debug_week_cleanup_bodies();                          // rollover 3: deleted
    const Entity& e = w.entities().all()[h - 1];
    EXPECT(e.corpse_swept);
    EXPECT(!on_bank(w, h));
    EXPECT(!e.limbo);
    EXPECT(e.kind == EntityKind::Unknown);                  // the slot is a tombstone
    EXPECT(e.died);                                         // the mark outlives the object
    const auto& d = w.destroyed_persons();
    EXPECT(std::find(d.begin(), d.end(), h) != d.end());
}

// The bank is a list: append-unique, in the order the Die ends met it.
GOC_TEST(bodies_bank_is_append_unique_in_death_order_0x6F22D0_L2254) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t a = pick_hood(w);
    const std::uint32_t b = pick_hood(w, a);
    EXPECT(a != 0 && b != 0);
    if (!a || !b) return;
    const std::uint32_t first = std::max(a, b), second = std::min(a, b);   // the higher index dies first
    w.debug_kill_person(first, 2);
    w.debug_track_limbo();
    w.debug_kill_person(second, 2);
    w.debug_track_limbo();
    w.debug_track_limbo();   // met again: not added twice
    const auto& l = w.limbo_list();
    EXPECT_EQ(l.size(), std::size_t{2});
    if (l.size() == 2) {
        EXPECT_EQ(l[0], first);
        EXPECT_EQ(l[1], second);
    }
}

// 0x61F290 /138-161 unlinks the tile at step 0x557A40.
// Only 0x663A00 may age a record, after checking the crime hold.
GOC_TEST(ext_body_cell_unlinks_before_age_and_round_trips_61F290) {
    World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no Scene1)"); return; }
    const auto h = pick_hood(w);
    const auto c = pick_civilian(w);
    EXPECT(h && c && w.grid());
    if (!h || !c || !w.grid()) return;
    const auto& cells = w.grid()->cells();
    const auto it = std::find_if(cells.begin(), cells.end(),
                                 [](const auto& cell) { return cell.type == 0; });
    EXPECT(it != cells.end());
    if (it == cells.end()) return;
    const auto x = it->fine_col, y = it->fine_row;
    for (auto i1 : {h, c}) {
        auto& man = w.entities_mutable().all_mutable()[i1 - 1];
        man.fine_col = x;
        man.fine_row = y;
        EXPECT(w.debug_drop_body(i1));
    }
    EXPECT_EQ(w.movement().body_head(x, y), c);
    w.debug_drain_body_tiles();
    EXPECT_EQ(w.movement().body_head(x, y), 0u);
    const auto& bank = w.limbo_list();
    EXPECT(bank.size() >= 2);
    if (bank.size() < 2) return;
    EXPECT_EQ(bank[bank.size() - 2], c);
    EXPECT_EQ(bank.back(), h);
    w.debug_drain_body_tiles();
    EXPECT_EQ(std::count(bank.begin(), bank.end(), c), 1);
    EXPECT_EQ(w.entities().all()[c - 1].body_age, 0);
    CrimeEvent crime;
    crime.serial = 9102;
    crime.order_type = 26;
    crime.victim_index1 = c;
    w.justice().crimes_mutable().push_back(crime);
    w.debug_week_cleanup_bodies();
    const std::string path = goctest::temp_fixture("ext_tile_bank");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World loaded;
    EXPECT(load_scene1(loaded));
    EXPECT(goc::core::load_world_state(loaded, "Scene1", path));
    std::error_code ec;
    fs::remove(path, ec);
    EXPECT_EQ(loaded.movement().body_head(x, y), 0u);
    const auto& all = loaded.entities().all();
    EXPECT(all[c - 1].limbo && all[c - 1].corpse_swept && all[c - 1].died);
    EXPECT_EQ(all[c - 1].body_age, 0);
    EXPECT_EQ(all[h - 1].body_age, 1);
    for (int i = 0; i < 2; ++i) loaded.debug_week_cleanup_bodies();
    EXPECT(all[h - 1].kind == EntityKind::Unknown);
    EXPECT(all[c - 1].kind == EntityKind::Person);
    loaded.justice().crimes_mutable().clear();
    for (int i = 0; i < 3; ++i) loaded.debug_week_cleanup_bodies();
    EXPECT(all[c - 1].kind == EntityKind::Unknown);
}

GOC_TEST(ext_body_retired_lieutenant_leaves_both_lists_once_48E140) {
    World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no Scene1)"); return; }
    auto& all = w.entities_mutable().all_mutable();
    const auto it = std::find_if(all.begin(), all.end(), [&](const Entity& e) {
        return e.kind == EntityKind::Person && e.on_map() && e.raw_tag == 28 &&
               e.type_index == 31 && e.source_section != 15 && e.gang >= 0 &&
               static_cast<std::size_t>(e.gang) < w.gangs().size() && w.gangs()[e.gang].active &&
               !goc::core::is_gang_command(e, goc::core::index1_in(e, all), &w.gang_boss_indices());
    });
    EXPECT(it != all.end());
    if (it == all.end()) return;
    const auto i = static_cast<std::size_t>(it - all.begin());
    goc::core::DefaultRng rng(11);
    EXPECT(w.orders().die(i, w.entities_mutable(), rng));
    w.debug_run_weekly_crew_morale();
    EXPECT(all[i].delisted && all[i].limbo && all[i].corpse_swept);
    const auto* q = w.orders().queue(i);
    EXPECT(q != nullptr);
    if (!q) return;
    const auto generation = q->generation();
    w.debug_run_weekly_crew_morale();
    // Releasing the retired record again would clear its order again.
    EXPECT_EQ(w.orders().queue(i)->generation(), generation);
    for (int k = 0; k < 3; ++k) w.debug_week_cleanup_bodies();
    EXPECT(all[i].kind == EntityKind::Unknown && all[i].died);
}

GOC_TEST(ext_body_all_person_classes_share_the_unheld_drain_663A00) {
    World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no Scene1)"); return; }
    auto& all = w.entities_mutable().all_mutable();
    std::vector<std::size_t> ids;
    for (int cls : {16, 17, 18, 25, 28, 29, 31}) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = static_cast<std::uint8_t>(cls == 31 ? 28 : cls);
        e.type_index = static_cast<std::uint8_t>(cls);
        e.alive = false;
        e.limbo = false;
        e.source_section = 0xFE;
        ids.push_back(all.size());
        w.entities_mutable().add(e);
    }
    w.debug_track_limbo();
    for (int i = 0; i < 2; ++i) w.debug_week_cleanup_bodies();
    for (auto id : ids) EXPECT(all[id].limbo && all[id].body_age == 2);
    w.debug_week_cleanup_bodies();
    for (auto id : ids) {
        EXPECT(!all[id].limbo);
        EXPECT(all[id].died && all[id].kind == EntityKind::Unknown);
    }
}

GOC_TEST(ext_body_dead_witnesses_shift_before_the_kind_switch_724770) {
    goc::core::EntityStore people;
    Entity dead;
    dead.kind = EntityKind::Person;
    dead.raw_tag = 16;
    dead.alive = false;
    dead.case_witness_mark = 1;
    people.add(dead);
    Entity live = dead;
    live.alive = true;
    people.add(live);
    CrimeEvent c;
    c.serial = 77;
    c.order_type = 38;   // no 0x723FC0
    c.state = goc::core::CrimeState::Concluded;
    c.witnesses = {1, 1, 2};
    c.victim_index1 = 1;
    c.judge_index1 = c.attorney_index1 = c.investigator_index1 = 1;
    c.suspicion = 103;
    goc::core::JusticeSystem justice;
    justice.crimes_mutable().push_back(c);
    goc::core::DefaultRng rng(1);
    justice.weekly_tick(people, nullptr, rng);
    EXPECT_EQ(justice.crimes().size(), 1u);
    if (justice.crimes().empty()) return;
    const auto& after = justice.crimes().front();
    EXPECT_EQ(after.suspicion, 67);   // 103 -> 83 -> 67
    EXPECT(after.witnesses == std::vector<std::uint32_t>{2});
    EXPECT_EQ(after.victim_index1, 1u);
    EXPECT_EQ(after.judge_index1 | after.attorney_index1 | after.investigator_index1, 0u);
    EXPECT(!people.all()[0].case_witness_mark);
    EXPECT(people.all()[1].case_witness_mark);
}

// 0x405BFF (+0x50 != 0): a man a crime record holds is skipped by the drain (0x722F80 / 0x724D90 raise
// the count on the record's +0x44); the age does not move, and the body goes after the record lets go.
GOC_TEST(bodies_crime_record_victim_is_held_0x405BFF) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t h = pick_hood(w);
    EXPECT(h != 0);
    if (!h) return;
    CrimeEvent c;
    c.serial = 9101;
    c.order_type = 26;
    c.victim_index1 = h;
    w.justice().crimes_mutable().push_back(c);
    w.debug_kill_person(h, 2);
    w.debug_track_limbo();
    for (int k = 0; k < 5; ++k) w.debug_week_cleanup_bodies();
    EXPECT(on_bank(w, h));
    EXPECT(!w.entities().all()[h - 1].corpse_swept);
    EXPECT_EQ(static_cast<int>(w.entities().all()[h - 1].body_age), 0);   // held: the age never moved
    w.justice().crimes_mutable().clear();                                  // 0x723040 lets go
    for (int k = 0; k < 3; ++k) w.debug_week_cleanup_bodies();
    EXPECT(!on_bank(w, h));
    EXPECT(w.entities().all()[h - 1].kind == EntityKind::Unknown);
}

// 0x663A00 -> 0x5A4710 L12. 0x722F80,
// 0x723300, 0x724770 and 0x724D90
// change the reference count for +44. Other case roles do not hold it.
GOC_TEST(ext62_body_bank_holds_only_the_retained_victim) {
    World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no Scene1)"); return; }
    auto& es = w.entities_mutable();
    const auto body = [&](std::uint8_t tag) {
        Entity e{};
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.alive = false;
        e.source_section = 0xfe;
        es.add(e);
        return static_cast<std::uint32_t>(es.size());
    };
    const auto victim = body(16), suspect = body(29), witness = body(16), officer = body(17);
    CrimeEvent c{};
    c.suspects.push_back(suspect);
    c.witnesses.push_back(witness);
    c.investigator_index1 = officer;
    c.victim_index1 = victim;
    auto& cases = w.justice().crimes_mutable();
    cases.push_back(c);
    cases.push_back(c);
    w.debug_week_cleanup_bodies();
    cases.pop_back();   // 0x723040: one reference remains.
    for (int k = 0; k < 2; ++k) w.debug_week_cleanup_bodies();
    for (auto id : {suspect, witness, officer}) {
        EXPECT(!on_bank(w, id));
        EXPECT(es.all()[id - 1].died && es.all()[id - 1].kind == EntityKind::Unknown);
    }
    EXPECT(on_bank(w, victim));
    EXPECT_EQ(int(es.all()[victim - 1].body_age), 0);
    cases.pop_back();
    w.debug_week_cleanup_bodies();
    EXPECT_EQ(int(es.all()[victim - 1].body_age), 1);
}

// The news readers: a deleted body is still one of the dead (the mark), so the deaths count and the
// casualty ids do not shrink when 0x663A00 deletes him.
GOC_TEST(bodies_died_mark_keeps_the_news_readers_whole_across_the_delete) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t h = pick_hood(w);
    EXPECT(h != 0);
    if (!h) return;
    const int before = NewsDigestFeed::dead_count(w);
    w.debug_kill_person(h, 2);
    w.debug_track_limbo();
    EXPECT_EQ(NewsDigestFeed::dead_count(w), before + 1);
    const std::uint32_t id = w.entities().all()[h - 1].id;
    for (int k = 0; k < 3; ++k) w.debug_week_cleanup_bodies();
    EXPECT(w.entities().all()[h - 1].kind == EntityKind::Unknown);
    EXPECT_EQ(NewsDigestFeed::dead_count(w), before + 1);                  // not a negative death
    const auto ids = NewsDigestFeed::dead_ids(w);
    EXPECT(std::find(ids.begin(), ids.end(), id) != ids.end());
}

// 0x663A00 /155-156: the third unheld drain deletes class 16.
GOC_TEST(bodies_civilian_body_leaves_the_bank_and_becomes_a_tombstone_663A00) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t c = pick_civilian(w);
    EXPECT(c != 0);
    if (!c) return;
    w.debug_kill_person(c, 2);
    w.debug_track_limbo();
    EXPECT(on_bank(w, c));
    const auto size = w.entities().size();
    for (int k = 0; k < 2; ++k) {
        w.debug_week_cleanup_bodies();
        EXPECT(on_bank(w, c));
        EXPECT(w.entities().all()[c - 1].kind == EntityKind::Person);
    }
    w.debug_week_cleanup_bodies();
    const Entity& e = w.entities().all()[c - 1];
    EXPECT(e.corpse_swept);
    EXPECT(!on_bank(w, c));
    EXPECT(e.kind == EntityKind::Unknown);
    EXPECT(e.died);
    EXPECT_EQ(e.body_seq, 0u);
    EXPECT_EQ(w.entities().size(), size);
    const std::string tmp = goctest::temp_fixture("goc_ext_civ_tombstone");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World loaded;
    EXPECT(load_scene1(loaded));
    EXPECT(goc::core::load_world_state(loaded, "Scene1", tmp));
    EXPECT_EQ(loaded.entities().size(), size);
    EXPECT(loaded.entities().all()[c - 1].kind == EntityKind::Unknown);
    EXPECT(loaded.entities().all()[c - 1].died);
    loaded.debug_week_cleanup_bodies();
    EXPECT(!on_bank(loaded, c));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// GOCS v266: the bank and the marks round-trip.
GOC_TEST(bodies_gocs266_bank_and_marks_round_trip) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // bodies v266 (placeholder); squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    const std::uint32_t h = pick_hood(w);
    const std::uint32_t g = pick_hood(w, h);
    const std::uint32_t c = pick_civilian(w);
    EXPECT(h && g && c);
    if (!h || !g || !c) return;
    w.debug_kill_person(h, 2);
    w.debug_kill_person(c, 2);
    w.debug_track_limbo();
    w.debug_week_cleanup_bodies();                       // both at age 1
    w.debug_kill_person(g, 2);
    w.debug_track_limbo();                               // g joins at age 0 behind them
    for (int k = 0; k < 2; ++k) w.debug_week_cleanup_bodies();   // h and c go; g at age 2
    const std::string tmp = goctest::temp_fixture("goc_bodies266");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World r;
    EXPECT(load_scene1(r));
    EXPECT(goc::core::load_world_state(r, "Scene1", tmp));
    EXPECT(r.limbo_list() == w.limbo_list());
    EXPECT(on_bank(r, g));
    EXPECT_EQ(static_cast<int>(r.entities().all()[g - 1].body_age), 2);
    EXPECT(r.entities().all()[h - 1].kind == EntityKind::Unknown);
    EXPECT(r.entities().all()[h - 1].died);
    EXPECT(r.entities().all()[c - 1].died);
    EXPECT_EQ(NewsDigestFeed::dead_count(r), NewsDigestFeed::dead_count(w));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The user's ruling of 2026-12-11, option (b): a save written before GOCS v266 loads with every dead
// class-28 / 29 man treated as already drained (no body, none on the bank) and every dead man marked.
GOC_TEST(bodies_pre_v266_save_loads_hoods_drained_and_every_dead_man_marked) {
    World w;
    if (!load_scene1(w)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const std::uint32_t h = pick_hood(w);
    const std::uint32_t g = pick_hood(w, h);
    const std::uint32_t c = pick_civilian(w);
    EXPECT(h && g && c);
    if (!h || !g || !c) return;
    w.debug_kill_person(h, 2);
    w.debug_kill_person(g, 2);
    w.debug_kill_person(c, 2);
    w.debug_track_limbo();
    w.debug_week_cleanup_bodies();   // age 1: all three lie on the bank in the writer
    const std::string tmp = goctest::temp_fixture("goc_bodies_pre266");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    {   // a writer from before the bump (GOCS v266): the version stamp 265, the tail not read
        std::ifstream in(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        EXPECT(goctest::downgrade_gocs_image(b, 265));
        std::ofstream f(tmp, std::ios::binary);
        f.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    World r;
    EXPECT(load_scene1(r));
    EXPECT(goc::core::load_world_state(r, "Scene1", tmp));
    const auto& all = r.entities().all();
    // Both dead hoods: drained (off the cells, off the bank), marked.
    for (const std::uint32_t i1 : {h, g}) {
        EXPECT(all[i1 - 1].corpse_swept);
        EXPECT(!all[i1 - 1].limbo);
        EXPECT(!on_bank(r, i1));
        EXPECT(all[i1 - 1].died);
        EXPECT_EQ(static_cast<int>(all[i1 - 1].body_seq), 0);
    }
    // No class-28 / 29 man is on the bank, and every dead man carries the mark.
    for (const std::uint32_t i1 : r.limbo_list()) {
        const int cls = goc::core::person_class(all[i1 - 1], i1, &r.gang_boss_indices());
        EXPECT(cls != 28 && cls != 29);
    }
    for (const Entity& e : all)
        if (e.kind == EntityKind::Person && !e.alive) EXPECT(e.died);
    // The other classes keep their body and their age (the v234 data), on the bank.
    EXPECT(on_bank(r, c));
    EXPECT(!all[c - 1].corpse_swept);
    EXPECT_EQ(static_cast<int>(all[c - 1].body_age), 1);
    // The reports stay complete: the dead count is what the old save showed.
    EXPECT_EQ(NewsDigestFeed::dead_count(r), NewsDigestFeed::dead_count(w));
    std::error_code ec;
    fs::remove(tmp, ec);
}
