// W51L065: (the planning book never names the command: 0x5FF5E0 @0x5FF644 lists only the
// +0xFC teams, 0x6D6860 @0x6D69D1 walks the same list) and (0x6CFB30, the
// gang weekly's replacement candidate: World::mint_gang_candidates).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/heads/heads.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/sim/person_init.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/app_assets.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;

namespace {

bool l65_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

const goc::game::AppAssets& l65_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<goc::core::PersonLookTables> l65_looks() {
    const fs::path root(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return std::nullopt;
    auto heads = goc::assets::HeadsCatalog::load(
        (root / "Graphics" / "Interface" / "640" / "Heads.dat").string(),
        (root / "Graphics" / "Interface" / "640" / "Faces").string(), *pal, *pal);
    auto people = goc::assets::PeopleBank::load((root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!heads || !people) return std::nullopt;
    goc::core::PersonLookTables t;
    for (const auto& c : heads->categories()) t.categories.push_back({c.male_heads, c.female_heads});
    for (const auto& h : heads->heads()) {
        goc::core::PersonLookTables::Head th;
        for (std::size_t k = 0; k < th.feat_count.size() && k < h.feat_count.size(); ++k)
            th.feat_count[k] = h.feat_count[k];
        th.pool = static_cast<std::int16_t>(h.pool);
        t.heads.push_back(th);
    }
    for (const auto& p : people->pools()) t.pools.push_back({p.a, p.b});
    return t;
}

std::optional<goc::core::World> l65_scene1(bool tables) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    auto decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    if (tables) {
        const auto& a = l65_assets();
        auto looks = l65_looks();
        if (!looks) return std::nullopt;
        if (a.chargen_table) w.set_chargen_table(&*a.chargen_table);
        if (a.names_dat) w.set_names(&*a.names_dat);
        w.set_appearance_tables(*looks);
    }
    return w;
}

goc::core::EntityStore& l65_store(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities());
}

// Strip gang g to its command and the specialists: every other man leaves the gang.
void l65_gut(goc::core::World& w, int g) {
    for (Entity& e : l65_store(w).all_mutable())
        if (e.kind == EntityKind::Person && e.gang == g && e.raw_tag != 31 && e.raw_tag != 26 &&
            e.raw_tag != 27)
            e.gang = -1;
}

int l65_human(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

int l65_ai(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active && w.designated_boss_index1(g) != 0)
            return static_cast<int>(g);
    return -1;
}

std::size_t l65_post_head(goc::core::World& w, int g, std::size_t cell) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 28;
    e.type_index = 28;
    e.gang = g;
    e.alive = true;
    l65_store(w).add(e);
    const std::size_t idx = w.entities().size() - 1;
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    cells[cell].runner_entity = static_cast<std::uint32_t>(idx) + 1;
    return idx;
}

}  // namespace

// ---- no planning entry names the command ------------------------------------------
GOC_TEST(w51_065_no_planning_entry_names_the_boss) {
    if (!l65_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l65_scene1(false);
    EXPECT(w.has_value());
    if (!w) return;
    const int h = l65_human(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::uint32_t b1 = w->designated_boss_index1(static_cast<std::size_t>(h));
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    EXPECT_EQ(static_cast<int>(w->entities().all()[b1 - 1].raw_tag), 31);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    // The book refuses a booking on the command (-2) and keeps the plan unchanged.
    const std::size_t before = w->week_plan(static_cast<std::size_t>(h)).entries.size();
    EXPECT_EQ(w->plan_assign(static_cast<std::size_t>(h), b1 - 1, o), goc::core::kRefusalNotEnoughPeople);
    EXPECT_EQ(w->week_plan(static_cast<std::size_t>(h)).entries.size(), before);
    for (const auto& c : w->week_plan(static_cast<std::size_t>(h)).entries)
        EXPECT(c.unit_index1 != b1);
}

// The business popup's fallback unit (the first live man of the gang when the roster has no
// valid tab) is a 28 / 29 man, never the command.
GOC_TEST(w51_065_popup_fallback_unit_is_never_the_boss) {
    if (!l65_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l65_scene1(false);
    EXPECT(w.has_value());
    if (!w) return;
    const int h = l65_human(*w);
    if (h < 0) return;
    goc::game::WorldQueries q(*w, nullptr, nullptr);
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t u = q.popup_unit({}, 0);
        if (u != SIZE_MAX) EXPECT(w->entities().all()[u].raw_tag != 31);
        // Second pass: every man but the command is held; the fallback finds nobody.
        for (Entity& e : l65_store(*w).all_mutable())
            if (e.kind == EntityKind::Person && e.gang == h && e.raw_tag != 31) e.arrested = true;
    }
    EXPECT_EQ(q.popup_unit({}, 0), static_cast<std::size_t>(SIZE_MAX));
}

// ---- the gang weekly's candidate ---------------------------------------------------
GOC_TEST(w51_163_gutted_ai_gang_lists_one_candidate) {
    if (!l65_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l65_scene1(true);
    EXPECT(w.has_value());
    if (!w) return;
    const int g = l65_ai(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    const auto gs = static_cast<std::size_t>(g);
    const std::size_t before = w->entities().size();
    EXPECT(w->recruit_list(gs).empty());
    // A gang with men mints nothing.
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(gs).empty());
    EXPECT_EQ(w->entities().size(), before);
    l65_gut(*w, g);
    w->debug_mint_gang_candidates();
    EXPECT_EQ(w->recruit_list(gs).size(), std::size_t{1});
    EXPECT(w->entities().size() > before);
    if (w->recruit_list(gs).size() == 1) {
        const Entity& c = w->entities().all()[w->recruit_list(gs)[0] - 1];
        EXPECT_EQ(static_cast<int>(c.raw_tag), 29);
        EXPECT_EQ(c.gang, -1);
        EXPECT(c.order_ended);   // 0x6F1AC0: +0xB8 |= 2
        EXPECT_EQ(static_cast<int>(c.source_section), 0xFF);
        EXPECT(c.loyalty >= 64);   // 0x6F1BE0's loyalty % 192 + 64
        EXPECT(c.alive);
    }
    // The candidate list is no longer empty (+0x288): the next weekly mints nothing more.
    const std::size_t after = w->entities().size();
    w->debug_mint_gang_candidates();
    EXPECT_EQ(w->recruit_list(gs).size(), std::size_t{1});
    EXPECT_EQ(w->entities().size(), after);
}

GOC_TEST(w51_163_human_posted_gate) {
    if (!l65_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l65_scene1(true);
    EXPECT(w.has_value());
    if (!w) return;
    const int h = l65_human(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const auto hs = static_cast<std::size_t>(h);
    l65_gut(*w, h);
    // Two posted heads (class 28, crew link 0): +0x1C8 is not below 2, no candidate.
    l65_post_head(*w, h, 5);
    const std::size_t second = l65_post_head(*w, h, 9);
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(hs).empty());
    // One posted head: a candidate, and the hire page lists him.
    const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()[9].runner_entity = 0;
    (void)second;
    w->debug_mint_gang_candidates();
    EXPECT_EQ(w->recruit_list(hs).size(), std::size_t{1});
    {
        // Carry r16 re-stage: the hire page's cards are the snapshot lists (0x602230), all three type tabs.
        goc::game::ui::book::BookState page_st;
        std::size_t cards = 0;
        for (int t = 0; t < 3; ++t) cards += goc::game::ui::book::personnel_rows(page_st, *w, t).size();
        EXPECT_EQ(cards, std::size_t{1});
    }
}

GOC_TEST(w51_163_gate_blocks) {
    if (!l65_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l65_scene1(true);
    EXPECT(w.has_value());
    if (!w) return;
    const int g = l65_ai(*w);
    if (g < 0) return;
    const auto gs = static_cast<std::size_t>(g);
    l65_gut(*w, g);
    // One pool hood blocks (+0x148).
    Entity hood;
    hood.kind = EntityKind::Person;
    hood.raw_tag = 29;
    hood.type_index = 29;
    hood.gang = g;
    hood.alive = true;
    l65_store(*w).add(hood);
    const std::size_t pool_i = w->entities().size() - 1;
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(gs).empty());
    l65_store(*w).all_mutable()[pool_i].gang = -1;
    // One lieutenant record blocks (+0xFC).
    Entity lt;
    lt.kind = EntityKind::Person;
    lt.raw_tag = 28;
    lt.type_index = 31;
    lt.gang = g;
    lt.alive = true;
    l65_store(*w).add(lt);
    const std::size_t lt_i = w->entities().size() - 1;
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(gs).empty());
    l65_store(*w).all_mutable()[lt_i].gang = -1;
    // A dead boss mints nothing (L661).
    const std::uint32_t b1 = w->designated_boss_index1(gs);
    l65_store(*w).all_mutable()[b1 - 1].alive = false;
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(gs).empty());
    l65_store(*w).all_mutable()[b1 - 1].alive = true;
    // An inactive gang mints nothing.
    w->debug_set_gang_active(gs, false);
    w->debug_mint_gang_candidates();
    EXPECT(w->recruit_list(gs).empty());
    w->debug_set_gang_active(gs, true);
    // A dead entry on the list does not block: +0x27C is rebuilt without it.
    w->debug_mint_gang_candidates();
    EXPECT_EQ(w->recruit_list(gs).size(), std::size_t{1});
    const std::uint32_t cand1 = w->recruit_list(gs)[0];
    l65_store(*w).all_mutable()[cand1 - 1].alive = false;
    w->debug_mint_gang_candidates();
    EXPECT_EQ(w->recruit_list(gs).size(), std::size_t{2});
}
