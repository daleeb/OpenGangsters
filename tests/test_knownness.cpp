// Knownness (Round-3 §5 — the retail cell +0x28 nibble):
// writer-set pins (arrival, scout order kind 12 occupier
// install/flip/teardown, newspaper, know-all seeds), the
// no-decay/churn-survival contracts, and the GOCS v18 round-trip incl.
// the adjudicated pre-v18 all-known-to-human default.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/target_gate.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int human_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// Pick a hired field unit. 0x663EF0 skips a section-15 orphan
// even if his gang code is the player's and he is standing in the street.
std::size_t human_unit(const World& w) {
    const int h = human_gang(w);
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == h &&
            !e.no_employer && e.raw_tag == 29 && e.on_map())
            return i;
    }
    return SIZE_MAX;
}

// A civilian business MASTER unknown to the human gang, nearest to (c,r).
const Cell* nearest_unknown_biz(const World& w, int c, int r, int human) {
    const Cell* best = nullptr;
    int best_d = 1 << 30;
    for (const Cell& cell : w.grid()->cells()) {
        if (!cell.is_business()) continue;
        if (cell.master_col != 0xFFFF || cell.master_row != 0xFFFF) continue;
        if (cell.racket_gang >= 0 || cell.runner_gang >= 0 || cell.premises)
            continue;
        if (cell.known_to(human)) continue;
        const int d = std::max(std::abs(static_cast<int>(cell.fine_col) - c),
                               std::abs(static_cast<int>(cell.fine_row) - r));
        if (d < best_d) {
            best_d = d;
            best = &cell;
        }
    }
    return best;
}

std::uint32_t fnv1a32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

}  // namespace

// ---- primitives: master resolve + type gate + per-gang clear ---------------
GOC_TEST(knownness_primitives_master_and_type_gate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& grid = const_cast<CityGrid&>(*w->grid());
    // A multi-tile business secondary resolves to its master.
    const Cell* sec = nullptr;
    for (const Cell& c : grid.cells())
        if (c.is_business() && c.master_col != 0xFFFF && c.master_row != 0xFFFF) {
            sec = &c;
            break;
        }
    EXPECT(sec != nullptr);
    if (!sec) return;
    Cell* m = goc::core::reveal_cell_to_gang(grid, sec->fine_col, sec->fine_row,
                                             /*gang=*/2);
    EXPECT(m != nullptr);
    if (!m) return;
    EXPECT_EQ(m->fine_col, grid.at(sec->master_col, sec->master_row)->fine_col);
    EXPECT(m->known_to(2));
    EXPECT(!m->known_to(0));
    // The teardown clear drops ONLY that gang's bit.
    m->known_mask |= 0x1;
    goc::core::conceal_cell_from_gang(*m, 2);
    EXPECT(!m->known_to(2));
    EXPECT(m->known_to(0));
    // Roads/alleys are outside the writer family (types 1..11 gate).
    const Cell* road = nullptr;
    for (const Cell& c : grid.cells())
        if (c.type == 0) { road = &c; break; }
    EXPECT(road != nullptr);
    if (road)
        EXPECT(goc::core::reveal_cell_to_gang(grid, road->fine_col,
                                              road->fine_row, 1) == nullptr);
}

// ---- / load seeds: the retail week-0 knownness state -------------------
GOC_TEST(knownness_week0_seeds) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    EXPECT(human >= 0);
    int civic = 0, civic_known_all = 0;
    int biz_masters = 0, biz_unknown_to_human = 0;
    int own_assets = 0, own_assets_known = 0;
    for (const Cell& c : w->grid()->cells()) {
        if (c.type == 6 || c.type == 7 || c.type == 8) {
            ++civic;
            if (c.known_mask == 0xF) ++civic_known_all;
            continue;
        }
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.is_business()) {
            ++biz_masters;
            if (!c.known_to(human)) ++biz_unknown_to_human;
        }
        for (int g = 0; g < 4; ++g) {
            const bool owned =
                c.racket_gang == g || c.runner_gang == g ||
                (c.premises && c.premises->owner_gang == g);
            if (!owned) continue;
            ++own_assets;
            if (c.known_to(g)) ++own_assets_known;
        }
    }
    // (Y1): the load writes the pack's nibble over the ctors' know-all
    // bits (0x5241B0): Scene1's municipal cells read 0xF, its warehouses and soup kitchens /
    // churches 0.
    EXPECT(civic > 0);
    EXPECT_EQ(civic_known_all, 142);
    // Install replay: every gang knows 100% of its own assets.
    EXPECT(own_assets > 0);
    EXPECT_EQ(own_assets, own_assets_known);
    // The week-0 city is a mostly-Unknown city for the human (the retail
    // "Unknown" popups): the overwhelming majority of civilian businesses
    // start unscouted.
    EXPECT(biz_masters > 100);
    EXPECT(biz_unknown_to_human * 10 > biz_masters * 9);
    std::printf("  seeds: %d civic all-known, %d/%d businesses unknown to "
                "human, %d own assets known\n",
                civic, biz_unknown_to_human, biz_masters, own_assets);
}

// ---- arrival at a destination cell reveals it to the walker's gang -----
GOC_TEST(knownness_arrival_writer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const Entity& e0 = w->entities().all()[u];
    const Cell* dest = nearest_unknown_biz(*w, e0.fine_col, e0.fine_row, human);
    EXPECT(dest != nullptr);
    if (!dest) return;
    const std::uint32_t dc = dest->fine_col, dr = dest->fine_row;

    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    // Re-stage (merge 109 suite; round 6, site 2): the walker is a
    // class 28 / 31 gang head, whose GoTo exec 0x4CB870 ends a GoTo through 0x4C5D70 only with
    // 0x100 (kOrderNoDistract); a plain one becomes a Guard and stays current.
    { const auto& we = w->entities().all()[u];
      if (we.raw_tag == 28 || we.raw_tag == 31) o.flags = goc::core::kOrderNoDistract; }
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().assign(u, o);
    // Re-pin (gapmisc round 12): the GoTo is over when it is no longer his
    // current order; a gang head then takes 0x4C3DD0's idle arm (the auto order home) on his next update.
    const auto goto_over = [&] {
        const auto* c = w->orders().queue(u)->current();
        return !c || c->kind != goc::core::OrderKind::GoTo;
    };
    for (int slice = 0; slice < 600; ++slice) {
        w->debug_run_ticks(10);
        if (goto_over()) break;
    }
    EXPECT(goto_over());
    const Cell* after = w->grid()->at(dc, dr);
    EXPECT(after != nullptr);
    if (after) EXPECT(after->known_to(human));
}

// ---- an arrival sets the known bit and nothing else (0x4DD1B0 / 0x5256E0): retail has no reveal toast.
GOC_TEST(knownness_reveal_sets_known_bit_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const Entity& e0 = w->entities().all()[u];
    const Cell* dest = nearest_unknown_biz(*w, e0.fine_col, e0.fine_row, human);
    EXPECT(dest != nullptr);
    if (!dest) return;
    const std::uint16_t dc = dest->fine_col, dr = dest->fine_row;

    const auto walk_to = [&](std::uint16_t c, std::uint16_t r) {
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        // Re-stage (merge 109 suite; round 6, site 2): the walker is a
        // class 28 / 31 gang head, whose GoTo exec 0x4CB870 ends a GoTo through 0x4C5D70 only with
        // 0x100 (kOrderNoDistract); a plain one becomes a Guard and stays current.
        { const auto& we = w->entities().all()[u];
          if (we.raw_tag == 28 || we.raw_tag == 31) o.flags = goc::core::kOrderNoDistract; }
        o.dest_col = c;
        o.dest_row = r;
        // Re-pin (gapmisc round 12): the first arrival leaves him on his auto order
        // home (0x4C3DD0's idle arm), which an assigned order would wait behind; clear it so the second
        // GoTo is current at once, and the GoTo is over when it is no longer current.
        w->orders().clear(u);
        w->orders().assign(u, o);
        const auto goto_over = [&] {
            const auto* cur = w->orders().queue(u)->current();
            return !cur || cur->kind != goc::core::OrderKind::GoTo;
        };
        for (int slice = 0; slice < 600; ++slice) {
            w->debug_run_ticks(10);
            if (goto_over()) break;
        }
        EXPECT(goto_over());
    };
    walk_to(dc, dr);
    EXPECT(w->grid()->at(dc, dr)->known_to(human));   // known bit only (no toast feed)
    walk_to(dc, dr);   // re-arrival leaves it known
    EXPECT(w->grid()->at(dc, dr)->known_to(human));
}

// ---- the authored HQ prominence byte (port) ----------
// Scene1 parse pin against the file census: exactly 4 type-2 premises cells
// (the gang HQs), authored +0x44 prominence {0 covert at the O'Malley HQ
// (107,47), 255 landmark at the other three}, anchors on the +0x56 tile
// records. Oracle: the section-2 probes (probe_premises.py walk).
GOC_TEST(knownness_hq_prominence_parse_census) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int n_type2 = 0, n_covert = 0, n_landmark = 0;
    for (const Cell& c : w->grid()->cells()) {
        if (c.type != 2) continue;
        ++n_type2;
        EXPECT(c.premises.has_value());
        if (!c.premises) continue;
        // Anchor tile record present (the stand-at cell).
        EXPECT(c.premises->tile_col != 0xFFFF);
        EXPECT(c.premises->tile_row != 0xFFFF);
        if (c.premises->suspicion == 0) {
            ++n_covert;
            // The covert HQ is O'Malley's (107,47) — census pin.
            EXPECT_EQ(c.fine_col, 107);
            EXPECT_EQ(c.fine_row, 47);
            EXPECT_EQ(c.premises->tile_col, 106);
            EXPECT_EQ(c.premises->tile_row, 47);
        } else {
            EXPECT_EQ(c.premises->suspicion, 255);
            ++n_landmark;
        }
    }
    EXPECT_EQ(n_type2, 4);
    EXPECT_EQ(n_covert, 1);
    EXPECT_EQ(n_landmark, 3);
}

// ---- the scout order (kind 12) + the HQ front-door gate --------------
// retarget: is a rival-HQ anchor spot check (type-2 cells
// only, walker at the front door, authored prominence + stealth > 60) —
// ordinary block-centre businesses are NEVER passively revealed (the
// v0.13.69 kProminenceStandIn behaviour, retired this wave).
GOC_TEST(knownness_scout_order_and_blockcentre_gate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const auto centre_master = [&](std::uint32_t bx,
                                   std::uint32_t by) -> const Cell* {
        const Cell* c = w->grid()->at(bx * 5 + 2, by * 5 + 2);
        if (!c) return nullptr;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
            c = w->grid()->at(c->master_col, c->master_row);
        return c;
    };
    // Run one Explore order on block (bx,by) with the given scout/stealth.
    const auto run_scout = [&](std::size_t unit, std::uint32_t bx,
                               std::uint32_t by, std::uint8_t stealth) {
        all[unit].stealth = stealth;
        all[unit].fine_col = static_cast<std::uint16_t>(bx * 5 + 2);
        all[unit].fine_row = static_cast<std::uint16_t>(by * 5);
        all[unit].sub_x = 48;
        all[unit].sub_y = 48;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::Explore;   // kind 12
        // 0x4DD1B0: proceed even with a recognised rival on the
        // tile. Keep the front-door and strict prominence tests independent.
        o.flags |= goc::core::kOrderAggressive;
        o.dest_col = static_cast<std::uint16_t>(bx * 5 + 2);
        o.dest_row = static_cast<std::uint16_t>(by * 5 + 2);
        w->orders().assign(unit, o);
        bool done = false;
        for (int slice = 0; slice < 120 && !done; ++slice) {
            w->debug_run_ticks(100);
            done = !w->orders().queue(unit)->has_current();
        }
        EXPECT(done);   // the visited plane fills and the order completes
    };

    // Locate the covert (O'Malley gang 1, prominence 0) and one landmark
    // (prominence 255) HQ, both owned by NON-human gangs (Scene1 human =
    // gang 0 — preamble ground truth).
    const Cell* covert = nullptr;
    const Cell* landmark = nullptr;
    for (const Cell& c : w->grid()->cells()) {
        if (c.type != 2 || !c.premises) continue;
        if (c.premises->owner_gang == human) continue;
        if (c.premises->suspicion == 0)
            covert = &c;
        else if (!landmark)
            landmark = &c;
    }
    EXPECT(covert != nullptr);
    EXPECT(landmark != nullptr);
    if (!covert || !landmark) return;

    // (a) Covert HQ (authored 0) FIRST — before any weekly rollover can
    // run the launder-heat pass over the byte: a stealth-60 scout must
    // NOT reveal it (0 + 60 <= 60) ...
    EXPECT_EQ(covert->premises->suspicion, 0);   // pre-heat (fresh world)
    EXPECT(!covert->known_to(human));
    run_scout(u, covert->fine_col / 5u, covert->fine_row / 5u, 60);
    EXPECT_EQ(covert->premises->suspicion, 0);   // still pre-heat
    EXPECT(!covert->known_to(human));
    // ... and a stealth-61 scout DOES (0 + 61 > 60) — the strict > gate,
    // both ways around the boundary.
    run_scout(u, covert->fine_col / 5u, covert->fine_row / 5u, 61);
    EXPECT(covert->known_to(human));

    // (b) Landmark HQ (255): even a stealth-0 scout at the front door
    // spots it (255 + 0 > 60).
    EXPECT(!landmark->known_to(human));
    run_scout(u, landmark->fine_col / 5u, landmark->fine_row / 5u, 0);
    EXPECT(landmark->known_to(human));

    // (c) Ordinary unknown civilian business centre, the scout walks to
    // each unknown building of the area (0x4CE760 ph0 over 0x4D8950) and names it.
    std::uint32_t cbx = 0, cby = 0;
    const Cell* centre = nullptr;
    for (std::uint32_t by = 0; by < w->grid()->height() && !centre; ++by)
        for (std::uint32_t bx = 0; bx < w->grid()->width() && !centre; ++bx) {
            const Cell* m = centre_master(bx, by);
            if (!m || !m->is_business()) continue;
            if (m->racket_gang >= 0 || m->runner_gang >= 0 || m->premises)
                continue;
            if (m->known_to(human)) continue;
            centre = m;
            cbx = bx;
            cby = by;
        }
    EXPECT(centre != nullptr);
    if (!centre) return;
    const std::uint32_t cc = centre->fine_col, cr = centre->fine_row;
    EXPECT(!w->grid()->at(cc, cr)->known_to(human));
    run_scout(u, cbx, cby, 60);
    EXPECT(w->grid()->at(cc, cr)->known_to(human));
}

// ---- extort flip = teardown(old gang) + install(new gang + centre) -----
GOC_TEST(knownness_extort_flip_clear_and_reveal) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const Entity& e0 = all[u];
    const Cell* pick = nearest_unknown_biz(*w, e0.fine_col, e0.fine_row, human);
    EXPECT(pick != nullptr);
    if (!pick) return;
    auto& grid = const_cast<CityGrid&>(*w->grid());
    Cell* c = grid.at_mutable(pick->fine_col, pick->fine_row);
    // Stage a RIVAL racket with a losable contest: the occupier hates the
    // rival and fears the human (resistance(me) 0 vs resistance(them) 255).
    const int rival = (human + 1) & 3;
    c->racket_gang = static_cast<std::int8_t>(rival);
    c->racket_level = 1;
    c->known_mask |= static_cast<std::uint8_t>(1u << rival);   // marker seed
    c->occ_hostility[human] = 0;
    c->occ_fear[human] = 255;
    c->occ_hostility[rival] = 255;
    c->occ_fear[rival] = 0;
    // Park the extorter beside the shop and issue the order.
    all[u].fine_col = static_cast<std::uint16_t>(c->fine_col);
    all[u].fine_row = static_cast<std::uint16_t>(c->fine_row + 1);
    all[u].sub_x = 48;
    all[u].sub_y = 48;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    // 0x526570 (vt+0xB4) reveals the shop only: the block centre keeps its bit.
    const Cell* bc0 = w->grid()->at((c->fine_col / 5u) * 5u + 2u,
                                    (c->fine_row / 5u) * 5u + 2u);
    if (bc0 && (bc0->master_col != 0xFFFF || bc0->master_row != 0xFFFF))
        bc0 = w->grid()->at(bc0->master_col, bc0->master_row);
    const bool centre_known_before = bc0 && bc0->known_to(human);
    w->orders().assign(u, o);
    // Re-pin (gapmisc round 12): the Extort is over when it is no longer his current
    // order (a gang head then walks home, 0x4C3DD0's idle arm).
    bool done = false;
    for (int slice = 0; slice < 60 && !done; ++slice) {
        w->debug_run_ticks(50);
        const auto* cur = w->orders().queue(u)->current();
        done = !cur || cur->kind != goc::core::OrderKind::ExtortBusiness;
    }
    EXPECT(done);
    EXPECT_EQ(c->racket_gang, human);          // the racket flipped
    EXPECT(c->known_to(human));                // install arm reveals
    EXPECT(!c->known_to(rival));               // teardown arm clears
    // 0x526570 (cell vt+0xB4, @0x4DDB2B / @0x4DDDC4) reveals only the shop; the
    // block-centre reveal (@0x5260EA) is 0x525710's class-30 occupier arm.
    if (bc0 && bc0 != c) EXPECT_EQ(bc0->known_to(human), centre_known_before);
}

// ---- premises install/teardown + no-decay ------------------------------
GOC_TEST(knownness_premises_install_teardown_no_decay) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    // A civilian business master inside the Speakeasy LV band, unknown.
    auto& grid = const_cast<CityGrid&>(*w->grid());
    Cell* host = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0) continue;
        if (c.known_to(human)) continue;
        if (w->install_premises(c.fine_col, c.fine_row, 12, human, 500)) {
            host = &c;
            break;
        }
    }
    EXPECT(host != nullptr);
    if (!host) return;
    EXPECT(host->known_to(human));    // Install arm
    EXPECT(w->remove_premises(host->fine_col, host->fine_row));
    EXPECT(!host->known_to(human));   // Teardown arm (only clear path)
}

// ---- the weekly newspaper + the 11x11 rival suppression ----------------
GOC_TEST(knownness_newspaper_reveals_and_suppression) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const int rival = (human + 1) & 3;
    auto& grid = const_cast<CityGrid&>(*w->grid());

    // Rival-presence census at block resolution (units + markers) so venue
    // A sits clear of every rival and venue B sits beside a planted one.
    const int bw = static_cast<int>(grid.width());
    const int bh = static_cast<int>(grid.height());
    std::vector<std::uint8_t> near_rival(
        static_cast<std::size_t>(bw) * bh, 0);
    const auto mark = [&](int fc, int fr) {
        const int bc = fc / 5, br = fr / 5;
        for (int y = br - 6; y <= br + 6; ++y)
            for (int x = bc - 6; x <= bc + 6; ++x)
                if (x >= 0 && y >= 0 && x < bw && y < bh)
                    near_rival[static_cast<std::size_t>(y) * bw + x] = 1;
    };
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && e.on_map() && e.gang >= 0 &&
            e.gang != human &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31))
            mark(e.fine_col, e.fine_row);
    for (const Cell& c : grid.cells())
        if ((c.racket_gang >= 0 && c.racket_gang != human) ||
            (c.runner_gang >= 0 && c.runner_gang != human) ||
            (c.premises && c.premises->owner_gang >= 0 &&
             c.premises->owner_gang != human))
            mark(c.fine_col, c.fine_row);

    // Both venues start clear of EVERY rival presence (so the planted
    // marker below is the only suppressor in play — for the human's paper
    // it suppresses venue B, for the rival's own paper it does not).
    Cell* venue_a = nullptr;   // stays clear -> the paper names it
    Cell* venue_b = nullptr;   // gets a rival marker planted -> suppressed
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0) continue;
        if (c.known_to(human)) continue;
        const std::size_t bi =
            static_cast<std::size_t>(c.fine_row / 5) * bw + (c.fine_col / 5);
        if (near_rival[bi]) continue;
        if (!venue_a) { venue_a = &c; continue; }
        // Venue B at least 13 blocks from venue A so A stays clear of the
        // marker planted in B's block (11x11 suppression + margin).
        const int dbx = std::abs(static_cast<int>(c.fine_col / 5) -
                                 static_cast<int>(venue_a->fine_col / 5));
        const int dby = std::abs(static_cast<int>(c.fine_row / 5) -
                                 static_cast<int>(venue_a->fine_row / 5));
        if (std::max(dbx, dby) < 13) continue;
        venue_b = &c;
        break;
    }
    EXPECT(venue_a != nullptr);
    EXPECT(venue_b != nullptr);
    if (!venue_a || !venue_b) return;
    // Construction stories: both venues carry an active works machine.
    venue_a->works_state = 4;
    venue_a->works_weeks = 3;
    venue_b->works_state = 4;
    venue_b->works_weeks = 3;
    // Plant a rival racket marker in venue B's own block (a fresh rival
    // presence, not seeded through load — knownness untouched).
    Cell* guard_cell = nullptr;
    const std::uint32_t bbx = venue_b->fine_col / 5u,
                        bby = venue_b->fine_row / 5u;
    for (Cell& c : grid.cells_mutable()) {
        if (&c == venue_b || !c.is_business()) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.fine_col / 5u != bbx || c.fine_row / 5u != bby) continue;
        if (c.racket_gang >= 0) continue;
        c.racket_gang = static_cast<std::int8_t>(rival);
        c.racket_level = 1;
        guard_cell = &c;
        break;
    }
    if (!guard_cell) {
        // No second master in the block: park a rival unit there instead.
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        for (Entity& e : all)
            if (e.kind == EntityKind::Person && e.alive && e.gang == rival &&
                (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31)) {
                e.fine_col = static_cast<std::uint16_t>(venue_b->fine_col);
                e.fine_row = static_cast<std::uint16_t>(venue_b->fine_row + 1);
                break;
            }
    }

    // One weekly rollover (short week keeps the test cheap).
    w->set_ticks_per_week(64);
    for (int i = 0; i < 80 && w->week() == 0; ++i) w->advance(0.1);
    EXPECT_EQ(w->week(), 1u);
    EXPECT(venue_a->known_to(human));    // the paper names venue A
    EXPECT(!venue_b->known_to(human));   // rival within 5 blocks: suppressed
    EXPECT(venue_b->known_to(rival));    // the rival's own paper names it
}

// ---- interrogation of a held rival captive dumps the asset list --------
GOC_TEST(knownness_interrogation_dumps_victim_assets) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // The victim: a rival hood parked beside the captor; loyalty low enough
    // for the gate (max human intimidation > loyalty/4).
    const int rival = (human + 1) & 3;
    std::size_t v = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == rival &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 31)) {
            v = i;
            break;
        }
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    all[v].age_base = 255;   // 31 names, 15 sites at most (0x4A6C60)
    // 0x4D45B0 requires both at the hideout. Start the
    // seize out on its street so the pair can return before rollover.
    const auto& home = w->gangs()[static_cast<std::size_t>(human)];
    all[u].fine_col = static_cast<std::uint16_t>(home.hq_col);
    all[u].fine_row = static_cast<std::uint16_t>(home.hq_row / 5 * 5);
    all[v].fine_col = static_cast<std::uint16_t>(all[u].fine_col - 1);
    all[v].fine_row = all[u].fine_row;
    EXPECT(w->movement().walkable(all[u].fine_col, all[u].fine_row));
    EXPECT(w->movement().walkable(all[v].fine_col, all[v].fine_row));
    all[v].loyalty = 40;
    all[u].intimidation = 200;
    // The surround's contest (0x4E1790, vt+0x134 of a 28 / 31 victim, with an unarmed captor):
    // the victim breaks the hold when his Fists (+0xAD) + his +0x114 men's + (rand(0) & 0xF) >
    // the captor's + his men's + rand(0) % 16. Its draws are luck: round 10
    // the held victim's goal-12 Stop draws each animation loop in the surround (0x5D2740 case
    // 0xC), which moved them. The rule pinned here is the submit: a captor of Fists 255 against
    // a victim and crew of Fists 0 always holds him (v <= 15 < c).
    all[v].skills_aux[1] = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == v + 1 && all[i].gang == rival) all[i].skills_aux[1] = 0;
    all[u].skills_aux[1] = 255;
    // Rival assets the dump must cover (stage one far-away racket cell).
    auto& grid = const_cast<CityGrid&>(*w->grid());
    Cell* asset = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0) continue;
        if (c.known_to(human)) continue;
        c.racket_gang = static_cast<std::int8_t>(rival);
        c.racket_level = 1;
        asset = &c;
        break;
    }
    EXPECT(asset != nullptr);
    if (!asset) return;
    // Kidnap into REGISTERED custody: the order completes at the
    // hideout and the captive holds across the rollover for the prisoner
    // pass — no ransom demand (a treasury drain at custody would eliminate
    // the rival gang before the interrogation walk names its book).
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(v) + 1;
    o.target_id = all[v].id;
    w->orders().assign(u, o);
    // (merge 93): custody registers only after the grab's surround, the captor's
    // run to his ring spot and the Stop(0, 80, victim) under it (0x4D45B0), then
    // and the walk home; the in-flight entry exists from the seize. The week
    // rollover deletes every gang-list man's order (0x6CFB30 -> 0x460300 f.72-f.78), so a
    // grab still in flight there never registers: wait for the registered (held) record.
    const auto registered = [&] {
        for (const auto& a : w->orders().abductions())
            if (a.held) return true;
        return false;
    };
    for (int i = 0; i < 40 && !registered(); ++i)
        w->debug_run_ticks(25);
    EXPECT(!w->orders().abductions().empty());
    EXPECT(registered());
    // The weekly evaluation runs for every record (0x6CFB30).
    // Snapshot the victim roster BEFORE the rollover: the dump names the
    // members that exist at interrogation time (the same rollover's AI
    // recruit wave can add hoods AFTER the walk — those stay unknown, the
    // retail snapshot semantics).
    std::vector<std::size_t> roster0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == rival)
            roster0.push_back(i);
    // One rollover with the captive held -> the weekly interrogation walk.
    w->set_ticks_per_week(64);
    for (int i = 0; i < 80 && w->week() == 0; ++i) w->advance(0.1);
    EXPECT_EQ(w->week(), 1u);
    // 0x4A7A10 walks the record's own +0xC and +0x2C, the subset
    // 0x4A6C60 drew at capture from his +0x9D, not the whole book.
    EXPECT(!w->orders().abductions().empty());
    if (w->orders().abductions().empty()) return;
    const auto& ab = w->orders().abductions()[0];
    EXPECT(ab.talked);
    EXPECT(!ab.told_persons.empty());
    EXPECT(ab.told_persons.size() <= std::size_t{31});
    EXPECT(ab.told_cells.size() <= std::size_t{15});
    for (const std::uint32_t p1 : ab.told_persons) {
        EXPECT_EQ(all[p1 - 1].gang, rival);
        EXPECT(all[p1 - 1].identity_known_to(human));
    }
    for (const auto& c : ab.told_cells) {
        const Cell* cell = w->grid()->at(c.first, c.second);
        EXPECT(cell && cell->known_to(human));
    }
    (void)roster0;
    (void)asset;
}

// ---- GOCS v18 round-trip + the pre-v18 all-known-to-human default ----------
GOC_TEST(knownness_gocs_v18_roundtrip_and_prev18_default) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    auto& grid = const_cast<CityGrid&>(*w->grid());
    // Session mutations the round-trip must carry: a scouted business, a
    // TEARDOWN-cleared civic bit (the save list must be authoritative over
    // the scene rebuild's seeds), and a rival-known-only cell.
    Cell* scouted = nullptr;
    Cell* rival_known = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.known_mask) continue;
        if (!scouted) { scouted = &c; continue; }
        rival_known = &c;
        break;
    }
    Cell* civic = nullptr;
    for (Cell& c : grid.cells_mutable())
        if (c.type == 8) { civic = &c; break; }
    EXPECT(scouted && rival_known && civic);
    if (!scouted || !rival_known || !civic) return;
    scouted->known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(human));
    rival_known->known_mask = 0x4;
    civic->known_mask = 0x5;   // two teardown clears survived a session
    const std::uint32_t sc = scouted->fine_col, sr = scouted->fine_row;
    const std::uint32_t rc = rival_known->fine_col, rr = rival_known->fine_row;
    const std::uint32_t cc = civic->fine_col, cr = civic->fine_row;

    const std::string path =
        goctest::temp_fixture("goc_knownness_v18");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));

    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->grid()->at(sc, sr)->known_mask,
              static_cast<std::uint8_t>(1u << static_cast<unsigned>(human)));
    EXPECT_EQ(w2->grid()->at(rc, rr)->known_mask, 0x4);
    EXPECT_EQ(w2->grid()->at(cc, cr)->known_mask, 0x5);
    // Whole-plane equality: every cell's mask round-trips exactly.
    {
        const auto& a = w->grid()->cells();
        const auto& b = w2->grid()->cells();
        EXPECT_EQ(a.size(), b.size());
        std::size_t diff = 0;
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
            if (a[i].known_mask != b[i].known_mask) ++diff;
        EXPECT_EQ(diff, 0u);
    }

    // Pre-v18 default: rebuild the file AS a v17 image — truncate the v18
    // span (the final section: u32 count + 5 bytes per entry), stamp
    // version 17, restamp the body checksum — then load. Expect the
    // adjudicated default: every building/business master knows the HUMAN
    // bit; rival bits keep the scene seeds.
    {
        std::ifstream f(path, std::ios::binary);
        Bytes img{std::istreambuf_iterator<char>(f),
                  std::istreambuf_iterator<char>()};
        f.close();
        std::size_t nz = 0;
        for (const Cell& c : w->grid()->cells())
            if (c.known_mask != 0) ++nz;
        const std::size_t v18_bytes = 4 + 5 * nz;
        EXPECT(img.size() > v18_bytes + 12);
        img.resize(img.size() - v18_bytes);
        // Shared downgrade: excises the v24 header identity, stamps v17,
        // recomputes the body checksum over the shifted image.
        EXPECT(goctest::downgrade_gocs_image(img, 17));
        const std::string path17 =
            goctest::temp_fixture("goc_knownness_v17");
        std::ofstream out(path17, std::ios::binary);
        out.write(reinterpret_cast<const char*>(img.data()),
                  static_cast<std::streamsize>(img.size()));
        out.close();
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", path17));
        int masters = 0, human_known = 0;
        for (const Cell& c : w3->grid()->cells()) {
            if (c.type < 1 || c.type > 11) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            ++masters;
            if (c.known_to(human)) ++human_known;
        }
        EXPECT(masters > 0);
        EXPECT_EQ(masters, human_known);   // all-known-to-human default
        // Rival bits keep the seeds: the civic cell reads 0xF again (the
        // v17 image carries no clears).
        EXPECT_EQ(w3->grid()->at(cc, cr)->known_mask, 0xF);
        fs::remove(path17);
    }
    fs::remove(path);
}

// ---- identity writer 1: seed derivation + the arrival reveal rider ------
// A building reveal names its installed occupier. Week-0 seeds
// replay the model (a rival runner on a rival-known-only cell is identity-
// unknown to the human; own-gang knowledge is implied, never stored); a
// live goal-arrival at the building reveals cell AND occupier identity.
GOC_TEST(knownness_identity_seed_and_arrival_reveal) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const int rival = (human + 1) & 3;
    const std::size_t u = human_unit(*w);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    auto& grid = const_cast<CityGrid&>(*w->grid());
    // Stage a rival-RUN business (the install shape) on the free
    // human-unknown master NEAREST the human unit, bound to a live rival
    // hood — the deterministic fixture the arrival walk targets.
    std::size_t runner = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && runner == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == rival &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29))
            runner = i;
    EXPECT(runner != SIZE_MAX);
    if (runner == SIZE_MAX) return;
    Cell* host = nullptr;
    {
        const Cell* pick = nearest_unknown_biz(*w, all[u].fine_col,
                                               all[u].fine_row, human);
        EXPECT(pick != nullptr);
        if (!pick) return;
        host = grid.at_mutable(pick->fine_col, pick->fine_row);
    }
    host->runner_gang = static_cast<std::int8_t>(rival);
    host->runner_entity = static_cast<std::uint32_t>(runner) + 1;
    host->known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(rival));
    // Week-0 model: the runner's own gang knows him (implied, never
    // STORED); the human does not (his building is not human-known).
    EXPECT(!host->known_to(human));
    EXPECT(all[runner].identity_known_to(rival));
    EXPECT(!all[runner].identity_known_to(human));
    // The seed derivation replay (a fresh scene load would run it): only
    // CROSS-GANG bits ever store.
    {
        auto w2 = load_world("Scene1");   // untouched twin: pure seeds
        EXPECT(w2.has_value());
        if (!w2) return;
        for (const Entity& e : w2->entities().all()) {
            if (e.kind != EntityKind::Person || e.gang < 0 || e.gang > 3)
                continue;
            EXPECT_EQ(e.identity_known_mask &
                          static_cast<std::uint8_t>(
                              1u << static_cast<unsigned>(e.gang)),
                      0);
        }
    }
    // live: the human unit walks to the building — the goal arrival
    // reveals the cell AND names the occupier (the reveal's identity
    // rider; same walk shape as knownness_arrival_writer).
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    // Re-stage (merge 109 suite; round 6, site 2): the walker is a
    // class 28 / 31 gang head, whose GoTo exec 0x4CB870 ends a GoTo through 0x4C5D70 only with
    // 0x100 (kOrderNoDistract); a plain one becomes a Guard and stays current.
    { const auto& we = w->entities().all()[u];
      if (we.raw_tag == 28 || we.raw_tag == 31) o.flags = goc::core::kOrderNoDistract; }
    o.dest_col = host->fine_col;
    o.dest_row = host->fine_row;
    w->orders().clear(u);
    w->orders().assign(u, o);
    // Re-pin (gapmisc round 12): the GoTo is over when it is no longer his current
    // order (a gang head then walks home, 0x4C3DD0's idle arm).
    const auto goto_over = [&] {
        const auto* cur = w->orders().queue(u)->current();
        return !cur || cur->kind != goc::core::OrderKind::GoTo;
    };
    for (int slice = 0; slice < 600; ++slice) {
        w->debug_run_ticks(10);
        if (goto_over()) break;
    }
    EXPECT(goto_over());
    EXPECT(host->known_to(human));
    EXPECT(all[runner].identity_known_to(human));
}

// ---- identity writer 3: the racket passer-spot 1-in-7 (0x5A3E4D) -----------
// re-pin: the rider lives in the keeper's 0x5A3C90 record arm — a
// rival delivered from the keeper's mailbox who passes the stealth byte roll
// and is not yet a witness is recorded AND named to the racket owner 1 time
// in 7. The pure-hash chain (src id, keeper cell, heavy serial) is
// replicated here bit-for-bit (the v0.13.44 no-RNG-draw doctrine); each
// passer gets a fresh keeper so the 4-slot wrap never interferes.
GOC_TEST(knownness_identity_passer_spot_1in7) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    auto& grid = const_cast<CityGrid&>(*w->grid());
    Cell* site = nullptr;
    std::size_t site_i = 0;
    for (std::size_t i = 0; i < grid.cells().size(); ++i) {
        Cell& c = grid.cells_mutable()[i];
        if (!c.is_business() || c.premises || !c.occupied) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0) continue;
        c.racket_gang = static_cast<std::int8_t>(human);
        c.racket_level = 1;
        site = &c;
        site_i = i;
        break;
    }
    EXPECT(site != nullptr);
    if (!site) return;
    const int rival = (human + 1) & 3;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    const std::size_t first = ents.all().size();
    for (int k = 0; k < 32; ++k) {
        Entity e;
        e.id = 0xAA000000u + static_cast<std::uint32_t>(k) * 977u;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.source_section = 0xFF;
        e.gang = rival;
        e.stealth = 0;
        e.fine_col = site->fine_col;
        e.fine_row = site->fine_row;
        ents.add(e);
    }
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::WitnessSystem& ws = w->witnesses();
    const std::uint64_t serial = 4242;
    int named = 0, mismatches = 0, recorded = 0;
    std::vector<goc::core::WitnessPost> posts;
    for (std::size_t i = first; i < ents.all().size(); ++i) {
        goc::core::MarkerWitness m;
        ws.on_gangster_seen(m, site_i, *site, static_cast<std::uint32_t>(i + 1),
                            ents, gangs, serial, human, posts);
        const Entity& e = ents.all()[i];
        std::uint32_t h = 2166136261u;
        h = (h ^ e.id) * 16777619u;
        h = (h ^ static_cast<std::uint32_t>(site_i)) * 16777619u;
        h = (h ^ static_cast<std::uint32_t>(serial)) * 16777619u;
        h = (h ^ static_cast<std::uint32_t>(serial >> 32)) * 16777619u;
        const bool spotted = (h & 255u) > e.stealth;
        const bool one_in_7 =
            (((h ^ 0x9E3779B9u) ^ 0x1C5u) * 16777619u) % 7u == 0u;
        if (spotted) ++recorded;
        EXPECT_EQ(static_cast<int>(m.count), spotted ? 1 : 0);
        const bool is_named = e.identity_known_to(human);
        if (is_named != (spotted && one_in_7)) ++mismatches;
        if (is_named) ++named;
    }
    EXPECT_EQ(mismatches, 0);
    EXPECT(recorded > 24);
    EXPECT(named > 0);            // the 1-in-7 arm fired somewhere in 32
    EXPECT(named < 32);           // ... and it IS a fraction, not a flood
    std::printf("  passer-spot: %d of 32 named (%d recorded)\n", named, recorded);
}

// ---- the snitch purchase feeds the Kidnap gate ------
// The settlement, from the corpus: retail's info purchase 0x631FC0
// (Gang_RevealMembersToGang_InfoPurchase — writer 4) walks the
// target gang's member lists and calls Person_SetIdentityKnownToGang
// 0x4615A0 (person +0x84 |= (1<<buyer)<<8, thunk 0x4077C0) on members not
// yet known, stopping at the 0x6317B0 count field — the SAME person-
// identity bits the retail target-stage gate reads (tester 0x461600) and
// the recode's stage_person_ok mirrors. Person-identity ONLY — 0x631FC0
// never touches cell knownness, so a bought NAME is kidnap-eligible only
// where the hood is VISIBLE; locations still come from sightings (the
// round-12 o2 repro clicked the HQ CELL, where no named hood stood — the
// "no known person" deny was the visibility arm telling the truth).
// The recode wired this chain (world.cpp snitch_buy); this pins
// the JOIN end-to-end: the purchase makes EXACTLY the named hoods pass the
// Kidnap person gate, everyone else and every cell bit unchanged.
GOC_TEST(knownness_snitch_purchase_feeds_kidnap_person_gate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    EXPECT(human >= 0);
    if (human < 0) return;
    std::size_t rival = static_cast<std::size_t>((human + 1) & 3);
    for (std::size_t k = 1; k < 4; ++k) {   // A rival with list entries to name
        const std::size_t cand = static_cast<std::size_t>((human + static_cast<int>(k)) & 3);
        if (w->gang_list_sequence(static_cast<int>(cand)).size() >= 2) { rival = cand; break; }
    }
    // staging: stock Scene1 already shows the human every rival LIST entry (the unknown
    // people are the specialists / boss / employer-less men, which 0x632940 never walks), so
    // stage six list entries as unscouted. The check below is unchanged.
    {
        int staged = 0;
        auto& mut = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        for (const std::size_t i : w->gang_list_sequence(static_cast<int>(rival))) {
            if (staged == 6) break;
            mut[i].identity_known_mask &= static_cast<std::uint8_t>(~(1u << human));
            ++staged;
        }
    }
    // Kidnap IS a person-class verb (the gate the QA finding rode).
    EXPECT(goc::game::stage_target_class(goc::core::OrderKind::Kidnap) ==
           goc::game::StageTargetClass::Person);

    // Pre-state: the rival's identity-unknown members in STORE order (the
    // 0x631830 walk order = the reveal's naming order), plus a full
    // identity-mask + cell-knownness snapshot for the no-side-effects pin.
    const auto& all = w->entities().all();
    std::vector<std::size_t> unknown;   // The list walk's order (0x631830)
    for (const std::size_t i : w->gang_list_sequence(static_cast<int>(rival)))
        if (!all[i].identity_known_to(human)) unknown.push_back(i);
    EXPECT(unknown.size() >= 2);   // Scene1 rosters: boss + lieutenants + hoods
    std::vector<std::uint8_t> pre_mask(all.size());
    for (std::size_t i = 0; i < all.size(); ++i)
        pre_mask[i] = all[i].identity_known_mask;
    std::uint64_t pre_cells = 0;
    for (const Cell& c : w->grid()->cells()) pre_cells += c.known_mask;
    // Before the buy every unknown refuses the stage gate (an unscouted
    // hood looks like a civilian — the 0x70C6F1 arm).
    for (const std::size_t i : unknown)
        EXPECT(!goc::game::stage_person_ok(all[i], human));

    // The purchase is the selected city snitch's (a SpyPatrol spy) on the toggled colour
    // row; his info counts are the week's book-build snapshot (0x751230 L54), taken after the staging.
    EXPECT(!w->spy_patrol().spies().empty());
    if (w->spy_patrol().spies().empty()) return;
    w->snitch_fill_all();
    const std::uint32_t spy = w->spy_patrol().spies()[0].entity_index;
    const auto mask = static_cast<std::uint8_t>(1u << (w->gangs()[rival].colour_index & 3));
    const int named = w->snitch_buy(static_cast<std::size_t>(human), spy, mask, 0, {spy + 1, 0, 0});
    EXPECT(named > 0);
    EXPECT(named <= static_cast<int>(unknown.size()));
    if (named <= 0 || named > static_cast<int>(unknown.size())) return;

    // EXACTLY the first `named` of the walk order carry the buyer's bit and
    // pass the Kidnap person gate wherever visible; the tail stays refused
    // with its mask untouched.
    int visible_named = 0;
    for (std::size_t k = 0; k < unknown.size(); ++k) {
        const Entity& e = all[unknown[k]];
        if (k < static_cast<std::size_t>(named)) {
            EXPECT(e.identity_known_to(human));
            EXPECT_EQ(static_cast<int>(e.identity_known_mask),
                      static_cast<int>(pre_mask[unknown[k]] |
                                       (1u << static_cast<unsigned>(human))));
            if (e.on_map()) {
                ++visible_named;
                EXPECT(goc::game::stage_person_ok(e, human));
            }
        } else {
            EXPECT(!e.identity_known_to(human));
            EXPECT(!goc::game::stage_person_ok(e, human));
            EXPECT_EQ(static_cast<int>(e.identity_known_mask),
                      static_cast<int>(pre_mask[unknown[k]]));
        }
    }
    EXPECT(visible_named > 0);   // the eligibility claim is exercised
    // Nobody OUTSIDE the named set moved a bit (no rival-gang spill, no
    // own-gang or civilian writes)...
    int drifted = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool is_named =
            std::find(unknown.begin(), unknown.begin() + named, i) !=
            unknown.begin() + named;
        if (!is_named && all[i].identity_known_mask != pre_mask[i]) ++drifted;
    }
    EXPECT_EQ(drifted, 0);
    // ... and the purchase writes NO cell knownness (names are
    // not locations; sightings stay the map channel).
    std::uint64_t post_cells = 0;
    for (const Cell& c : w->grid()->cells()) post_cells += c.known_mask;
    EXPECT_EQ(pre_cells, post_cells);
    std::printf("  snitch: %d named of %zu unknown, %d visible -> "
                "kidnap-eligible\n",
                named, unknown.size(), visible_named);
}

// ---- GOCS v20 (a): identity round-trip + the pre-v20 default + refusals ----
GOC_TEST(knownness_identity_gocs_v20_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int human = human_gang(*w);
    const int rival = (human + 1) & 3;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // Exactly three authored entries (zero everything first so the sparse
    // list length is pinned for the corrupt-arm offsets below).
    for (Entity& e : all) e.identity_known_mask = 0;
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive) continue;
        if (all[i].gang != rival) continue;
        if (a == SIZE_MAX) { a = i; continue; }
        b = i;
        break;
    }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    const std::size_t c = human_unit(*w);
    EXPECT(c != SIZE_MAX);
    if (c == SIZE_MAX) return;
    all[a].identity_known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(human));
    all[b].identity_known_mask = 0xF & ~(1u << static_cast<unsigned>(rival));
    all[c].identity_known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(rival));
    const std::string path = goctest::temp_fixture("goc_knownness_v20");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));

    // v20 load: the saved list is authoritative — whole-store equality.
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    {
        const auto& b2 = w2->entities().all();
        EXPECT_EQ(all.size(), b2.size());
        std::size_t diff = 0;
        for (std::size_t i = 0; i < all.size() && i < b2.size(); ++i)
            if (all[i].identity_known_mask != b2[i].identity_known_mask)
                ++diff;
        EXPECT_EQ(diff, 0u);
        EXPECT(b2[a].identity_known_to(human));
        EXPECT(!b2[a].identity_known_to((human + 2) & 3));
    }

    // Pre-v20 default (a v19 restamp): every gang person reads
    // known-to-human; the authored cross-gang bits are gone (the file
    // carries none) and civilians stay bitless.
    {
        Bytes img;
        {
            std::ifstream f(path, std::ios::binary);
            img.assign(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
        }
        Bytes v19 = img;
        EXPECT(goctest::downgrade_gocs_image(v19, 19));
        const std::string path19 = goctest::temp_fixture("goc_knownness_v19i");
        {
            std::ofstream out(path19, std::ios::binary);
            out.write(reinterpret_cast<const char*>(v19.data()),
                      static_cast<std::streamsize>(v19.size()));
        }
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", path19));
        int gang_persons = 0, known = 0;
        for (const Entity& e : w3->entities().all()) {
            if (e.kind != EntityKind::Person || e.gang < 0) continue;
            ++gang_persons;
            if (e.identity_known_to(human)) ++known;
        }
        EXPECT(gang_persons > 0);
        EXPECT_EQ(gang_persons, known);   // all-known-to-human default
        fs::remove(path19);

        // Corrupt-fleet rows (the v20 identity section sits right after
        // the v19 speed byte; this file has NO squads and EXACTLY three
        // identity entries, so the tail is [count=3][3 x {idx1 u32, mask
        // u8}][next_id u32][pump u64][squads=0 u32] = 39 bytes, followed
        // by the v22 tail: 69 fixed bytes (mayor channels + race
        // block + audit/snitch stamps + employed-police books) + the
        // hire-pool tag array (u32 + one byte per candidate) + the
        // abduction action array (u32; none live here) + the
        // armory rows (4 x i32 per gang) + the graph-series ring (u32 +
        // u32 per entry + 36 bytes per sampled gang)).
        // Located with the writer's own section ruler (debug_save_section_ends,
        // measured from the image END so the header's scene name cancels) —
        // no per-tail byte sums: a new version rung, or one slotted in at
        // integration, needs no edit here.
        std::size_t img_n = 0, v19_end = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img_n))
            if (name == "v19") v19_end = end;
        EXPECT(v19_end > 0 && img_n >= v19_end);
        const std::size_t tail = img_n - v19_end;   // from the v20 section on
        EXPECT(img.size() > tail + 12);
        // (a) a zero index1 entry refuses.
        {
            Bytes bad = img;
            const std::size_t entry0 = bad.size() - tail + 4;
            std::memset(bad.data() + entry0, 0, 4);
            const std::uint32_t h2 = fnv1a32(bad.data() + 12, bad.size() - 12);
            std::memcpy(bad.data() + 8, &h2, 4);
            const std::string pbad = goctest::temp_fixture("goc_kn_v20bad1");
            {
                std::ofstream out(pbad, std::ios::binary);
                out.write(reinterpret_cast<const char*>(bad.data()),
                          static_cast<std::streamsize>(bad.size()));
            }
            auto w4 = load_world("Scene1");
            EXPECT(w4.has_value());
            if (!w4) return;
            EXPECT(!goc::core::load_world_state(*w4, "Scene1", pbad));
            fs::remove(pbad);
        }
        // (b) an oversize identity count refuses (truncation class).
        {
            Bytes bad = img;
            const std::uint32_t huge = 0x00FFFFFFu;
            std::memcpy(bad.data() + bad.size() - tail, &huge, 4);
            const std::uint32_t h2 = fnv1a32(bad.data() + 12, bad.size() - 12);
            std::memcpy(bad.data() + 8, &h2, 4);
            const std::string pbad = goctest::temp_fixture("goc_kn_v20bad2");
            {
                std::ofstream out(pbad, std::ios::binary);
                out.write(reinterpret_cast<const char*>(bad.data()),
                          static_cast<std::streamsize>(bad.size()));
            }
            auto w4 = load_world("Scene1");
            EXPECT(w4.has_value());
            if (!w4) return;
            EXPECT(!goc::core::load_world_state(*w4, "Scene1", pbad));
            fs::remove(pbad);
        }
    }
    fs::remove(path);
}
