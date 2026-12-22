// L51 (ui_book): priest appeals from the record's +0x70 / +0x72 words, row m
// before row n; the Economics files' grammar columns, "Unknown" for types 4 / 5, the
// death record's booked cell (GOCS v175); the dead tab's verbs.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/command_tabs.h"
#include "core/sim/news_digest.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/newspaper.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::NewsDigest;
using goc::core::World;
using goc::game::ui::Newspaper;

namespace {

bool l51_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct L51Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    std::unique_ptr<Newspaper> paper;
    bool ok = false;

    L51Rig() {
        if (!l51_install() || !assets.load(vfs)) return;
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
        if (!f) return;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        const goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        if (!world.load(secs)) return;
        world.set_economics_table(assets.econ ? &*assets.econ : nullptr);
        world.set_illegal_economics_table(assets.illegal_econ ? &*assets.illegal_econ : nullptr);
        const fs::path ini =
            fs::path(goctest::temp_fixture_dir("goc_l51_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        paper = std::make_unique<Newspaper>(*ctx, *wq);
        ok = true;
    }
};

std::vector<std::size_t> l51_priests(World& w) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (World::is_class24_record(all[i])) out.push_back(i);
    return out;
}

// The 11x11 window mean of the block land value (0x596640 @0x59707F-@0x5970EC).
int l51_mean_at(const goc::core::CityGrid& g, int bx, int by) {
    int s = 0, n = 0;
    for (int y = by - 5; y < by + 6; ++y)
        for (int x = bx - 5; x < bx + 6; ++x)
            if (x >= 0 && y >= 0 && x < static_cast<int>(g.width()) &&
                y < static_cast<int>(g.height())) {
                s += g.at(static_cast<std::uint32_t>(x * 5), static_cast<std::uint32_t>(y * 5))
                         ->land_value;
                ++n;
            }
    return n ? s / n : 0;
}

}  // namespace

// (0x596640 @0x59702B / @0x597040): the appeal's cell is the record's +0x70 / +0x72
// words, not the priest's live position.
GOC_TEST(w51_336_priest_appeal_uses_anchor_cell) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto* grid = r.world.grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    const auto pr = l51_priests(r.world);
    EXPECT(pr.size() >= 1);   // Scene1's four class-24 records
    if (pr.empty()) return;
    auto& all = r.world.entities_mutable().all_mutable();
    for (std::size_t k = 1; k < pr.size(); ++k) all[pr[k]].alive = false;   // one record only
    const int bw = static_cast<int>(grid->width());
    const int bh = static_cast<int>(grid->height());
    int poor = -1, rich = -1;
    for (int b = 0; b < bw * bh && (poor < 0 || rich < 0); ++b) {
        const int m = l51_mean_at(*grid, b % bw, b / bw);
        if (m < 40 && poor < 0) poor = b;
        if (m >= 40 && rich < 0) rich = b;
    }
    std::printf("  poor block %d rich block %d\n", poor, rich);
    EXPECT(poor >= 0 && rich >= 0);
    if (poor < 0 || rich < 0) return;
    Entity& p = all[pr[0]];
    const auto at = [](int b, int w, bool col) {
        return static_cast<std::int16_t>((col ? b % w : b / w) * 5 + 2);
    };
    // Anchor on the poor window, live cell on the rich one: an appeal.
    p.anchor_col = at(poor, bw, true);
    p.anchor_row = at(poor, bw, false);
    p.fine_col = static_cast<std::uint16_t>(at(rich, bw, true));
    p.fine_row = static_cast<std::uint16_t>(at(rich, bw, false));
    auto s = r.paper->section_stories(4, NewsDigest{});
    EXPECT_EQ(s.size(), std::size_t{1});
    if (!s.empty()) {
        const std::string want =
            r.world.news_person_name_plain(static_cast<std::uint32_t>(pr[0]) + 1) +
            " appeals for funds to raise the quality of life around the district of ";
        EXPECT(s[0].rfind(want, 0) == 0);
        const auto& sh = grid->street_names_horizontal();
        const std::size_t k = static_cast<std::size_t>(p.anchor_row / 5);
        if (k < sh.size()) {
            std::string st = World::news_recase(sh[k]);
            if (!st.empty() && st[0] >= 'a' && st[0] <= 'z') st[0] = static_cast<char>(st[0] - 32);
            EXPECT(s[0] == want + st);
        }
    }
    // Swapped: nothing.
    p.anchor_col = at(rich, bw, true);
    p.anchor_row = at(rich, bw, false);
    p.fine_col = static_cast<std::uint16_t>(at(poor, bw, true));
    p.fine_row = static_cast<std::uint16_t>(at(poor, bw, false));
    EXPECT(r.paper->section_stories(4, NewsDigest{}).empty());
    // A record whose words stayed -1 / -1 (0x606340): c0 = -1/5 - 5 = -5, k = 0: blocks
    // (0..5, 0..5), the district is street row 0.
    p.anchor_col = -1;
    p.anchor_row = -1;
    int sum = 0, n = 0;
    for (int y = 0; y <= 5; ++y)
        for (int x = 0; x <= 5; ++x)
            if (x < bw && y < bh) {
                sum += grid->at(static_cast<std::uint32_t>(x * 5), static_cast<std::uint32_t>(y * 5))
                           ->land_value;
                ++n;
            }
    const bool posts = n != 0 && sum / n < 40;
    EXPECT_EQ(r.paper->section_stories(4, NewsDigest{}).size(), posts ? std::size_t{1} : std::size_t{0});
}

// Every priest appeal precedes every donation line (@0x59724C falls to LABEL_142).
GOC_TEST(w51_336_appeals_precede_donations) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto* grid = r.world.grid();
    if (!grid) return;
    const auto pr = l51_priests(r.world);
    if (pr.empty()) return;
    auto& all = r.world.entities_mutable().all_mutable();
    for (std::size_t k = 1; k < pr.size(); ++k) all[pr[k]].alive = false;
    const int bw = static_cast<int>(grid->width());
    const int bh = static_cast<int>(grid->height());
    int poor = -1;
    for (int b = 0; b < bw * bh && poor < 0; ++b)
        if (l51_mean_at(*grid, b % bw, b / bw) < 40) poor = b;
    EXPECT(poor >= 0);
    if (poor < 0) return;
    all[pr[0]].anchor_col = static_cast<std::int16_t>((poor % bw) * 5 + 2);
    all[pr[0]].anchor_row = static_cast<std::int16_t>((poor / bw) * 5 + 2);
    goc::core::OrderSystem::NewsEvent ev;
    ev.type = 12;
    ev.gang = 0;
    ev.amount = 500;
    r.world.orders().book_news_event(ev);
    r.world.orders().close_news_week();
    const auto s = r.paper->section_stories(4, NewsDigest{});
    EXPECT_EQ(s.size(), std::size_t{2});
    if (s.size() == 2) {
        EXPECT(s[0].find("appeals for funds") != std::string::npos);
        EXPECT(s[1].find("donates $500") != std::string::npos);
    }
}

// (0x526A40, 0x46DA80): types 4 and 5 answer "Unknown" in every
// style; the other types read the file's five columns.
GOC_TEST(w51_339_type4_type5_unknown_and_file_grammar) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto* grid = const_cast<goc::core::CityGrid*>(r.world.grid());
    if (!grid || !r.assets.econ) return;
    const auto& econ = *r.assets.econ;
    int diamond = -1, optom = -1;
    for (std::size_t i = 0; i < econ.size(); ++i) {
        if (econ[i].name == "Diamond Merchant") diamond = static_cast<int>(i);
        if (econ[i].name == "Optometrist") optom = static_cast<int>(i);
    }
    EXPECT(diamond >= 0 && optom >= 0);
    // A plain cell to stage on (a master: no master link).
    goc::core::Cell* c = nullptr;
    for (auto& cell : grid->cells_mutable())
        if (cell.type == 3 && cell.master_col == 0xFFFF && !cell.premises) { c = &cell; break; }
    EXPECT(c != nullptr);
    if (!c || diamond < 0 || optom < 0) return;
    const int fc = c->fine_col, fr = c->fine_row;
    c->biz_kind = static_cast<std::uint8_t>(diamond);
    EXPECT(r.world.news_context_line(fc, fr, 2) == econ[static_cast<std::size_t>(diamond)].grammar[2]);
    EXPECT(r.world.news_context_line(fc, fr, 2) == "at the Diamond Merchants");
    c->biz_kind = static_cast<std::uint8_t>(optom);
    EXPECT(r.world.news_context_line(fc, fr, 2) == "at the Optometrists");
    for (const int t : {4, 5}) {
        c->type = static_cast<std::uint8_t>(t);
        for (int style = 0; style < 5; ++style)
            EXPECT(r.world.news_context_line(fc, fr, style) == "Unknown");
    }
}

// (0x43AB60): the record keeps the cell of the BOOKING; the paper names it
// even when the corpse has moved.
GOC_TEST(w51_339_death_cell_is_the_booked_cell) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto& all = r.world.entities_mutable().all_mutable();
    std::size_t v = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0) { v = i; break; }
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    const auto booked_c = static_cast<std::uint8_t>(all[v].fine_col & 0xFF);
    const auto booked_r = static_cast<std::uint8_t>(all[v].fine_row & 0xFF);
    r.world.debug_kill_person(static_cast<std::uint32_t>(v) + 1, 2);
    const auto& book = r.world.telemetry().wk_death_book;
    EXPECT_EQ(book.size(), std::size_t{1});
    if (book.empty()) return;
    EXPECT_EQ(static_cast<int>(book[0].col), static_cast<int>(booked_c));
    EXPECT_EQ(static_cast<int>(book[0].row), static_cast<int>(booked_r));
    // The corpse moves; the booked cell does not.
    all[v].fine_col = static_cast<std::uint16_t>(all[v].fine_col + 7);
    all[v].fine_row = static_cast<std::uint16_t>(all[v].fine_row + 3);
    r.world.debug_news_at_rollover();
    const auto& lines = r.world.news_death_lines();
    EXPECT(lines.size() >= 2);
    if (lines.size() >= 2) {
        const std::string l1 = r.world.news_location_l1(booked_c, booked_r);
        EXPECT(lines.back().size() >= l1.size() &&
               lines.back().compare(lines.back().size() - l1.size(), l1.size(), l1) == 0);
    }
}

// GOCS v175: the booked cell round-trips.
GOC_TEST(w51_v175_death_cell_round_trip) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto& all = r.world.entities_mutable().all_mutable();
    std::size_t v = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0) { v = i; break; }
    if (v == SIZE_MAX) return;
    r.world.debug_kill_person(static_cast<std::uint32_t>(v) + 1, 1);
    all[v].fine_col = static_cast<std::uint16_t>(all[v].fine_col + 9);   // not the booked cell
    const auto want = r.world.telemetry().wk_death_book;
    const std::string path = goctest::temp_fixture("w51l51_v175");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", path));
    L51Rig r2;
    if (!r2.ok) return;
    EXPECT(goc::core::load_world_state(r2.world, "Scene1", path));
    const auto& got = r2.world.telemetry().wk_death_book;
    EXPECT_EQ(got.size(), want.size());
    if (got.size() == want.size() && !got.empty()) {
        EXPECT_EQ(static_cast<int>(got[0].col), static_cast<int>(want[0].col));
        EXPECT_EQ(static_cast<int>(got[0].row), static_cast<int>(want[0].row));
    }
    fs::remove(path);
}

namespace {
// A dead, not-yet-delisted lieutenant tab of the human gang.
std::size_t l51_dead_tab(World& w) {
    const int hg = goc::game::human_gang_idx(w);
    if (hg < 0) return SIZE_MAX;
    const auto tabs = goc::core::command_tabs(w, hg);
    if (tabs.empty()) return SIZE_MAX;
    w.debug_kill_person(static_cast<std::uint32_t>(tabs[0]) + 1, 2);
    return tabs[0];
}
}  // namespace

// (0x67C7B0): no life test on the card's Kill; the dead tab is released and
// goes now.
GOC_TEST(w51_343_kill_dead_tab_releases_and_delists) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const std::size_t t = l51_dead_tab(r.world);
    EXPECT(t != SIZE_MAX);
    if (t == SIZE_MAX) return;
    EXPECT(r.world.human_member_tab(t));
    goc::game::KillMemberCmd k;
    k.unit = static_cast<std::uint32_t>(t);
    const auto res = r.cmd.kill_member(k);
    EXPECT(res.ok);
    EXPECT(r.world.entities().all()[t].delisted);
}

// (0x67C390): the Sack releases the dead tab holder now.
GOC_TEST(w51_343_sack_dead_tab_delists_now) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const std::size_t t = l51_dead_tab(r.world);
    EXPECT(t != SIZE_MAX);
    if (t == SIZE_MAX) return;
    goc::game::DismissCmd d;
    d.unit = static_cast<std::uint32_t>(t);
    const auto res = r.cmd.dismiss(d);
    EXPECT(res.ok);
    EXPECT(r.world.entities().all()[t].delisted);
    // A second Sack: no tab any more, refused.
    EXPECT(!r.cmd.dismiss(d).ok);
}

// (0x5B9C00 / 0x4917D0 / 0x5B9A00 hold no life test): a job card books on the dead tab.
GOC_TEST(w51_343_order_books_on_dead_tab) {
    L51Rig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const std::size_t t = l51_dead_tab(r.world);
    EXPECT(t != SIZE_MAX);
    if (t == SIZE_MAX) return;
    const int hg = goc::game::human_gang_idx(r.world);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = r.world.entities().all()[t].fine_col;
    o.dest_row = r.world.entities().all()[t].fine_row;
    goc::game::IssueOrderCmd ic;
    ic.gang = static_cast<std::uint32_t>(hg);
    ic.unit = static_cast<std::uint32_t>(t);
    ic.order = o;
    const auto res = r.cmd.issue_order(ic);
    EXPECT(res.refusal != goc::core::kRefusalNotEnoughPeople);
}
