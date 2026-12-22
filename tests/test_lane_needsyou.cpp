// Lane needsyou (2026-12-06): the `needs-you` rows settled by replicating retail.
//   B  the rollover's HQ check (0x6CFB30): a razed / damaged HQ moves to the
//              first undamaged premises on +0x1FC; with none the command dies there (0x6D9C20),
//              the gang weekly returns (the finance core and HoF marks do not run), and the
//              human's loss is the same rollover's 0x666F40 boss-dead arm (outcome 8).
//   (newspaper images) the paper's photo is the named person's own face, composed
//              from the person (0x53F4E0): no stale face after the city changes, no id collision.
#include <array>
#include <cstdint>
#include <memory>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/newspaper.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
using goc::core::Cell;
using goc::core::World;

bool ny_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> ny_scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

bool ny_load_into(World& w, const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

std::size_t ny_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// Torch every premises master gang g holds (0x6EE290's damage write: works state 2, five weeks).
int ny_damage_all_premises(World& w, std::size_t g) {
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    int n = 0;
    for (Cell& c : grid->cells_mutable()) {
        if (!c.premises || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises->owner_gang != static_cast<int>(g)) continue;
        c.premises->status = 2;
        c.premises->count = 5;
        c.works_state = 2;
        c.works_weeks = 5;
        ++n;
    }
    return n;
}

}  // namespace

// B, the kill arm: no undamaged premises left -> 0x6D9C20 on the command, false return.
GOC_TEST(needsyou_w51_188b_no_undamaged_premises_kills_the_command) {
    if (!ny_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ny_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t h = ny_human(*w);
    const std::uint32_t b1 = w->designated_boss_index1(h);
    EXPECT(b1 > 0);
    if (b1 == 0) return;
    EXPECT(w->entities().all()[b1 - 1].alive);
    EXPECT(ny_damage_all_premises(*w, h) >= 1);
    w->debug_rebuild_gang_lists();
    EXPECT(!w->debug_weekly_hq_check(h));
    EXPECT(!w->entities().all()[b1 - 1].alive);
    // The other gangs' HQs are untouched: their checks pass.
    for (std::size_t g = 0; g < 4 && g < w->gangs().size(); ++g)
        if (g != h && w->gangs()[g].active) EXPECT(w->debug_weekly_hq_check(g));
}

// B, the move arm: the HQ goes to the FIRST undamaged premises on +0x1FC (the rebuild's
// column-major order), the boss lives.
GOC_TEST(needsyou_w51_188b_damaged_hq_moves_to_the_first_undamaged_premises) {
    if (!ny_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ny_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t h = ny_human(*w);
    EXPECT(ny_damage_all_premises(*w, h) >= 1);
    // Hand gang h two other premises masters (an operational state-0 pair), then rebuild.
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    std::vector<Cell*> picks;
    for (Cell& c : grid->cells_mutable()) {
        if (!c.premises || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises->owner_gang == static_cast<int>(h) || c.works_state == 3 ||
            c.closed_weeks != 0)
            continue;
        if (c.pending_disposal() == 1) continue;
        picks.push_back(&c);
        if (picks.size() == 2) break;
    }
    EXPECT(picks.size() == 2u);
    if (picks.size() != 2u) return;
    for (Cell* c : picks) {
        c->premises->owner_gang = static_cast<std::int8_t>(h);
        c->premises->status = 0;
    }
    w->debug_rebuild_gang_lists();
    const Cell* first = picks[0];
    for (const Cell* c : picks)
        if (c->fine_col < first->fine_col ||
            (c->fine_col == first->fine_col && c->fine_row < first->fine_row))
            first = c;
    const std::uint32_t b1 = w->designated_boss_index1(h);
    EXPECT(w->debug_weekly_hq_check(h));
    EXPECT(w->gangs()[h].hq_col == static_cast<int>(first->fine_col));
    EXPECT(w->gangs()[h].hq_row == static_cast<int>(first->fine_row));
    EXPECT(b1 > 0 && w->entities().all()[b1 - 1].alive);
}

// B: a gang whose 0x6CFB30 returned at L773 runs none of the finance core this week.
GOC_TEST(needsyou_w51_188b_returned_gang_skips_the_finance_core) {
    if (!ny_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ny_scene("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = ny_human(*w);
    std::vector<goc::core::GangDef> masked = w->gangs();
    std::vector<goc::core::GangDef> plain = w->gangs();
    goc::core::EntityStore em = w->entities();
    goc::core::EntityStore ep = w->entities();
    goc::core::PoliticsState pm, pp;
    std::array<bool, 4> mask{};
    mask[h] = true;
    goc::core::weekly_finance_pass(masked, em, nullptr, &pm, nullptr, nullptr, 0, 4, &mask);
    goc::core::weekly_finance_pass(plain, ep, nullptr, &pp, nullptr, nullptr, 0, 4, nullptr);
    std::printf("  g%zu cash: start %lld, returned %lld, ran %lld\n", h,
                static_cast<long long>(w->gangs()[h].cash), static_cast<long long>(masked[h].cash),
                static_cast<long long>(plain[h].cash));
    EXPECT(masked[h].cash == w->gangs()[h].cash);   // no bill, no levy
    EXPECT(plain[h].cash != w->gangs()[h].cash);    // the same gang pays when it ran
    for (std::size_t g = 0; g < masked.size(); ++g)
        if (g != h) EXPECT(masked[g].cash == plain[g].cash);   // the others are unaffected
}

// B end to end: the human's HQ torched with nothing else held -> at the rollover the
// command dies in the gang weekly and the same rollover latches outcome 8 (LoseKilled).
GOC_TEST(needsyou_w51_188b_torched_hq_loses_the_game_at_that_rollover) {
    if (!ny_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ny_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t h = ny_human(*w);
    const std::uint32_t b1 = w->designated_boss_index1(h);
    EXPECT(ny_damage_all_premises(*w, h) >= 1);
    int guard = 0;
    while (w->week() < 1 && w->outcome() == goc::core::Outcome::None && guard++ < 20000)
        w->advance(0.25);
    std::printf("  week %u outcome %d boss alive %d\n", w->week(), static_cast<int>(w->outcome()),
                b1 > 0 ? static_cast<int>(w->entities().all()[b1 - 1].alive) : -1);
    EXPECT(w->week() == 1u);
    EXPECT(w->outcome() == goc::core::Outcome::LoseKilled);
    EXPECT(b1 > 0 && !w->entities().all()[b1 - 1].alive);
}

// ---------------------------------------------------------------- (newspaper)

namespace {

struct NyPaperRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    NyPaperRig() {
        assets_ok = assets.load(vfs);
        const fs::path ini =
            fs::path(goctest::temp_fixture_dir("goc_lane_needsyou_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
    }
};

bool ny_same(const goc::assets::Sprite& a, const goc::assets::Sprite& b) {
    if (a.w != b.w || a.h != b.h || a.pixels.size() != b.pixels.size()) return false;
    for (std::size_t i = 0; i < a.pixels.size(); ++i)
        if (a.pixels[i].r != b.pixels[i].r || a.pixels[i].g != b.pixels[i].g ||
            a.pixels[i].b != b.pixels[i].b || a.pixels[i].a != b.pixels[i].a)
            return false;
    return true;
}

}  // namespace

// Retail composes each photo from the person when it builds the paper (0x53F4E0 -> 0x53E090).
// One Newspaper outlives the session: a person whose look changed under a cached id (a new game
// or a load reusing the id) gets his own face, and photo_index1 composes the entity it names.
GOC_TEST(needsyou_pr4_news_photo_is_the_named_persons_face) {
    NyPaperRig r;
    if (!r.assets_ok || !r.assets.heads_cat) { std::puts("  [skip] no GOG install"); return; }
    if (!ny_load_into(r.world, "Scene1")) { std::puts("  [skip] no Scene1"); return; }
    const auto& cat = r.assets.hatless_cat ? *r.assets.hatless_cat : *r.assets.heads_cat;
    const std::uint32_t bias = book::face_seed_bias(r.world);
    auto& all = const_cast<goc::core::EntityStore&>(r.world.entities()).all_mutable();
    std::size_t who = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].gang >= 0 &&
            all[i].raw_tag >= 26 && all[i].face_bits != 0) {
            who = i;
            break;
        }
    EXPECT(who != SIZE_MAX);
    if (who == SIZE_MAX) return;
    goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
    const std::uint32_t seed = all[who].id + 1;
    const goc::assets::Sprite* first = paper.photo(seed);
    EXPECT(first != nullptr);
    // The same id now carries another face (a new city's man).
    const std::uint32_t old_bits = all[who].face_bits;
    std::uint32_t new_bits = old_bits;
    for (std::size_t j = 0; j < all.size(); ++j) {
        if (all[j].kind != goc::core::EntityKind::Person || all[j].face_bits == 0) continue;
        all[who].face_bits = all[j].face_bits;
        const goc::assets::Sprite a = cat.compose(book::person_appearance(cat, all[who], bias), 64, true);
        all[who].face_bits = old_bits;
        const goc::assets::Sprite b = cat.compose(book::person_appearance(cat, all[who], bias), 64, true);
        if (!ny_same(a, b)) { new_bits = all[j].face_bits; break; }
    }
    EXPECT(new_bits != old_bits);
    all[who].face_bits = new_bits;
    const goc::assets::Sprite want =
        cat.compose(book::person_appearance(cat, all[who], bias), 64, true);
    const goc::assets::Sprite* again = paper.photo(seed);
    EXPECT(again != nullptr && ny_same(*again, want));
    const goc::assets::Sprite* by_index = paper.photo_index1(static_cast<std::uint32_t>(who) + 1);
    EXPECT(by_index != nullptr && ny_same(*by_index, want));
    // A second person given the same id keeps his own face through photo_index1.
    std::size_t twin = SIZE_MAX;
    for (std::size_t j = 0; j < all.size(); ++j)
        if (j != who && all[j].kind == goc::core::EntityKind::Person && all[j].face_bits != 0 &&
            all[j].face_bits != new_bits) {
            twin = j;
            break;
        }
    EXPECT(twin != SIZE_MAX);
    if (twin == SIZE_MAX) return;
    const std::uint32_t twin_id = all[twin].id;
    all[twin].id = all[who].id;   // ids collide across sections 5 / 15 (orders.h)
    const goc::assets::Sprite twin_want =
        cat.compose(book::person_appearance(cat, all[twin], bias), 64, true);
    const goc::assets::Sprite* twin_got = paper.photo_index1(static_cast<std::uint32_t>(twin) + 1);
    EXPECT(twin_got != nullptr && ny_same(*twin_got, twin_want));
    all[twin].id = twin_id;
}

GOC_TEST(pr4_re_elected_embedded_mayor_has_both_hatless_portraits) {
    NyPaperRig r;
    if (!r.assets_ok || !ny_load_into(r.world, "Scene1")) {
        std::puts("  [skip] no Scene1");
        return;
    }
    goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
    const auto& m = r.world.scenario_extras().mayor_person;
    EXPECT(m.has_value());
    if (!m) return;
    EXPECT(r.world.politics().mayor_org && !r.world.politics().mayor_person_index1);
    goc::core::NewsDigest digest;
    EXPECT(!paper.front_page_lead(digest).embedded_mayor);
    digest.election_result = 2;
    const auto lead = paper.front_page_lead(digest);
    EXPECT(lead.embedded_mayor && !lead.photo_index1);
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.id = m->id;
    e.raw_tag = 32;
    e.face_bits = m->face_bits;
    e.sprite_row = m->sprite_row;
    for (bool hi : {false, true}) {
        const auto& cat = hi ? r.assets.hatless_cat_hi : r.assets.hatless_cat;
        EXPECT(cat.has_value());
        if (!cat) continue;
        const auto look = book::person_appearance(*cat, e, book::face_seed_bias(r.world), &r.world);
        const auto want = cat->compose(look, hi ? 80 : 64, true);
        const auto* got = paper.lead_photo(lead, hi);
        EXPECT(got && got->w == (hi ? 80 : 64) && ny_same(*got, want));
    }
}
