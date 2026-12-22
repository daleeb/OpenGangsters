// L22 (people_ai): people_ai-3 / people_ai-4 items.
//   The supply's reserve move skips a man with +0x84 bit 0x80 (held)
//   crew loyalty reads Constants 88 / 89; a walk-out keeps his loyalty
//   CharGen fill: file column i -> HOODREC byte +0xAC + i, retail row walk
//   the +0x29C demote grudge (0x67D3D0 appends, the human weekly 0x6D6860 adds 32)
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/gen_tables.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> l22_scene1() {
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

std::vector<Entity>& l22_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::string l22_chargen_text(const std::vector<int>& weights, bool stepped) {
    std::ostringstream o;
    o << weights.size() << "\n";
    for (const int wt : weights) {
        o << wt << " 10 1 ";
        for (int i = 0; i < 10; ++i) o << (stepped ? 10 * i : 0) << " 1 ";
        o << "\n";
    }
    return o.str();
}

}  // namespace

GOC_TEST(w51_162_set_hood_skills_inverts_hood_skills) {
    Entity e;
    const std::array<std::uint8_t, 10> s{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    e.set_hood_skills(s);
    EXPECT(e.hood_skills() == s);
    EXPECT_EQ(static_cast<int>(e.skills_aux[0]), 1);   // +0xAC Arson = file column 0
    EXPECT_EQ(static_cast<int>(e.organisation), 10);   // +0xB5 = file column 9
}

GOC_TEST(w51_162_zero_weight_walk) {
    const auto t = goc::data::CharGenTable::parse(l22_chargen_text({5, 0, 5}, false));
    EXPECT(t.has_value());
    if (!t) return;
    EXPECT_EQ(t->pick_archetype(5), 1u);    // v reaches 0 exactly on the zero-weight row
    EXPECT_EQ(t->pick_archetype(10), 0u);   // v = 0 stops at row 0
    EXPECT_EQ(t->pick_archetype(7), 2u);
    const auto z = goc::data::CharGenTable::parse(l22_chargen_text({0, 5}, false));
    EXPECT(z.has_value());
    if (z) EXPECT_EQ(z->pick_archetype(0), 0u);   // row 0 whatever its weight
}

GOC_TEST(w51_162_site_mint_fill_is_unpermuted) {
    auto w = l22_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto table = goc::data::CharGenTable::parse(l22_chargen_text({1}, true));
    EXPECT(table.has_value());
    if (!table) return;
    w->set_chargen_table(&*table);
    for (Entity& e : l22_all(*w))
        if (e.kind == EntityKind::Person && e.gang < 0 && e.raw_tag == 29) e.alive = false;
    const std::size_t before = w->entities().all().size();
    w->debug_run_weekly_population();
    int hoods = 0;
    for (std::size_t i = before; i < w->entities().all().size(); ++i) {
        const Entity& e = w->entities().all()[i];
        if (e.kind != EntityKind::Person || e.gang >= 0 || e.raw_tag != 29) continue;
        ++hoods;
        const auto hs = e.hood_skills();
        for (std::size_t k = 0; k < 10; ++k) EXPECT_EQ(static_cast<int>(hs[k]), static_cast<int>(10 * k));
    }
    EXPECT(hoods > 0);
}

GOC_TEST(w51_164_demote_grudge_adds_32_at_begin) {
    auto w = l22_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = l22_all(*w);
    std::vector<std::size_t> lts;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 28)
            lts.push_back(i);
    EXPECT(lts.size() >= 3);
    if (lts.size() < 3) return;
    for (int variant = 0; variant < 3; ++variant) {
        const std::size_t u = lts[static_cast<std::size_t>(variant)];
        all[u].attitude_hostility[0] = variant == 1 ? 240 : 100;
        all[u].wanted = false;
        EXPECT(w->demote_lieutenant(u) >= 0);
        EXPECT_EQ(w->demote_grudge()[0].size(), 1u);
        if (variant == 2) all[u].wanted = true;
        if (variant == 0) {   // dedupe: promote-free repeat of the same id
            EXPECT_EQ(w->demote_grudge()[0][0], static_cast<std::uint32_t>(u) + 1);
        }
        w->debug_run_week_planners();
        EXPECT(w->demote_grudge()[0].empty());
        const int h = all[u].attitude_hostility[0];
        if (variant == 0) EXPECT_EQ(h, 132);
        if (variant == 1) EXPECT_EQ(h, 255);   // saturates
        if (variant == 2) EXPECT_EQ(h, 100);   // wanted: no add
    }
    for (std::size_t g = 1; g < 4; ++g) EXPECT(w->demote_grudge()[g].empty());
}

GOC_TEST(w51_161_deserter_keeps_his_loyalty) {
    auto w = l22_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = l22_all(*w);
    std::vector<char> posted(all.size(), 0);
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.runner_entity > 0 && c.runner_entity <= all.size()) posted[c.runner_entity - 1] = 1;
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == 1 && e.raw_tag == 28 &&
            e.type_index == 31 && !posted[i] && !e.arrested && !e.custody &&
            goc::core::on_gang_lists(e, 1))   // a listed lieutenant (0x6D3E70): not a section-15 record
            lt = i;
    }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    // Satisfied pay (0x460300: diff <= 0 steps +4): a wage above his role figure.
    all[lt].wage = 5000;
    all[lt].wage_demand = all[lt].wage;
    all[lt].loyalty = 10;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(w->entities().all()[lt].gang, -1);
    // 10 + 4 (satisfied pay) - 2: the release 0x6D87A0 takes the leaver toll (0x4087A6(-2)
    // over the lists) first, while he is still listed; then no +0x9C write (not 128).
    EXPECT_EQ(static_cast<int>(w->entities().all()[lt].loyalty), 12);
    // 0x460300 posts a type-1 event. 0x438580
    // masks the cell at insertion. 0x437D70 frees the nodes
    // at Begin, independently of the last employer at +0x78.
    const auto& log = w->orders().dead_log();
    bool logged = false;
    for (const auto& n : log) if (n.index1 == lt + 1) logged = true;
    EXPECT(logged);
    Entity probe = w->entities().all()[lt];
    bool masked = false, visible = false;
    int human = -1;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) human = static_cast<int>(i);
    for (const auto& cell : w->grid()->cells()) {
        if (cell.type < 1 || cell.type > 10) continue;
        const bool seen = cell.known_to(human);
        if (seen ? visible : masked) continue;
        probe.fine_col = cell.fine_col;
        probe.fine_row = cell.fine_row;
        w->orders().log_dead(probe, static_cast<std::uint32_t>(lt + 1), true);
        EXPECT_EQ(log.back().col, seen ? cell.fine_col : -1);
        EXPECT_EQ(log.back().row, seen ? cell.fine_row : -1);
        (seen ? visible : masked) = true;
        if (visible && masked) break;
    }
    EXPECT(visible && masked);
    w->enter_planning();
    EXPECT(!log.empty());
    w->begin_working_week();
    EXPECT(log.empty());
    EXPECT_EQ(w->entities().all()[lt].deserted_gang, 1);
}

GOC_TEST(w51_160_reserve_move_skips_a_held_man) {
    auto w = l22_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool held : {false, true}) {
        auto v = l22_scene1();
        EXPECT(v.has_value());
        if (!v) return;
        auto& all = l22_all(*v);
        EXPECT(!v->reserve_list().empty());
        if (v->reserve_list().empty()) return;
        for (Entity& e : all)
            if (e.kind == EntityKind::Person && e.gang < 0 &&
                (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
                e.alive = false;
        const std::size_t i = v->reserve_list().front() - 1;
        all[i].alive = true;
        all[i].raw_tag = 26;
        all[i].gang = 0;
        all[i].arrested = held;
        v->debug_run_weekly_population();
        const Entity& m = v->entities().all()[i];
        std::printf("  held %d: gang %d\n", held ? 1 : 0, m.gang);
        if (held) EXPECT_EQ(m.gang, 0);
    }
}