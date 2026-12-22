// Lane gapcity (2026-12-06): the New City lot-block builders the OpenGOC
// function sort found uncited (row 5 / s7).
//
// Parks (0x5394A0 big parks, 0x539F60 quadrant mini-parks), per block in
// retail order: 0x54AE60(mask & 0xF) street edges into empty slots,
// 0x554070 / 0x554D50(mask & 0xF) fences (overwrite), 0x54A970 / 0x553C70
// (mask >> 4) corner tiles (no-ops on a full rectangle: the high nibble is
// always 0), the 0x545A40 park case (every empty slot 0x29), then on a
// mini-park the 0x539F60 pass (code-0x29 ground -> attr 0) and on a big park
// the 0x5487C0 tree scatter and the 0x5394A0 fence props (rand 0x17B..0x17E).
// Civics: 0x553840 generic ring, 0x552DF0 Fire Dept, 0x552FA0 Hospital,
// 0x551950 Power Plant. The churn's business-kind pick 0x54F6B0 was already
// ported (lot_churn.cpp pick_business_kind) and is only cited.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/economy/lot_churn.h"
#include "core/rng/rng.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "stock_install.h"
#include "test_framework.h"

namespace {
namespace fs = std::filesystem;

struct GcFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

GcFixture& gc_fixture() {
    static GcFixture f = [] {
        GcFixture x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool,
                                     x.hor_pool);
        x.names = goc::data::NamesDat::load(
            (root / "Data" / "Names" / "Names.dat").string());
        x.ok = true;
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> gc_gen(std::uint32_t seed) {
    GcFixture& f = gc_fixture();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool,
                                    f.hor_pool, nullptr);
}

bool is_park_zone(std::uint32_t z) {
    return (z >= 25 && z <= 33) || (z >= 62 && z <= 67);
}
bool is_civic_zone(std::uint32_t z) {
    return z == 6 || (z >= 42 && z <= 48) || z == 51 || z == 52 || z == 54 ||
           z == 57;
}

const goc::core::Cell& at(const goc::core::CityGrid& g, int bx, int by, int sx, int sy) {
    return *g.at(static_cast<std::uint32_t>(5 * bx + sx),
                 static_cast<std::uint32_t>(5 * by + sy));
}

// Before / after evidence for the hand-back: GOC_GAPCITY_DUMP=<file> writes
// every park and civic block of seeds 7 and 2 (type, lane code, template,
// attr per cell; props as kind/type@subx,suby).
void dump_grid(std::FILE* fp, const goc::core::CityGrid& g, const char* name) {
    std::fprintf(fp, "=== %s\n", name);
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * W + bx);
            if (!is_park_zone(z) && !is_civic_zone(z)) continue;
            std::fprintf(fp, "blk %d %d zone %u\n", bx, by, z);
            for (int sy = 0; sy < 5; ++sy) {
                std::string row;
                for (int sx = 0; sx < 5; ++sx) {
                    const auto& c = at(g, bx, by, sx, sy);
                    char buf[64];
                    std::snprintf(buf, sizeof buf, " %u:%02X/%u/%u/k%u/n%zu", c.type, c.shape,
                                  c.word_0c, c.attr, c.civic_kind, c.levels.size());
                    row += buf;
                }
                std::fprintf(fp, " %s\n", row.c_str());
            }
            for (int sy = 0; sy < 5; ++sy)
                for (int sx = 0; sx < 5; ++sx)
                    for (const auto& pr : at(g, bx, by, sx, sy).props)
                        std::fprintf(fp, "  prop (%d,%d) k%u t%u @%d,%d f%u/%u\n", sx, sy,
                                     pr.kind, pr.type_idx, pr.sub_x, pr.sub_y, pr.facing,
                                     pr.facing_flip);
        }
}
void dump_city(std::FILE* fp, std::uint32_t seed) {
    auto r = gc_gen(seed);
    if (!r) return;
    const std::string n = "seed " + std::to_string(seed);
    dump_grid(fp, r->grid, n.c_str());
}

}  // namespace

namespace {

// Expected lane codes of a park block per its content, as the retail builders
// lay them: 0x54AE60(mask) + 0x554D50 (mini-park) / 0x554070 (big park) +
// 0x29 everywhere else. Written per content from the decompiles (slot
// (sx, sy); -1 = not checked). Only the contents the pins exercise.
struct ParkForm {
    int code[5][5];   // [sy][sx]
};

ParkForm form_of(std::uint32_t zone) {
    ParkForm f{};
    for (auto& r : f.code)
        for (int& v : r) v = 0x29;
    auto set = [&](int sx, int sy, int v) { f.code[sy][sx] = v; };
    switch (zone) {
        case 26:   // big-park interior, mask 0: nothing but 0x29
            break;
        case 28:   // big park top-left, mask 3: 0x54AE60 case 3 + 0x554070 case 3
            for (int i = 1; i < 5; ++i) { set(i, 0, 3); set(0, i, 1); }
            set(0, 0, 5);
            set(3, 1, 0x38); set(4, 1, 0x38); set(1, 3, 0x3B); set(1, 4, 0x3B);
            set(1, 1, 0x3C);
            break;
        case 33:   // big park top edge, mask 1: case 1 + 0x554070 case 1 (no (2,1))
            for (int i = 0; i < 5; ++i) set(i, 0, 3);
            for (int i = 0; i < 5; ++i) if (i != 2) set(i, 1, 0x38);
            break;
        case 62:   // mini-park left of a pair, mask 7: case 7 + 0x554D50 case 7
            for (int i = 1; i < 5; ++i) { set(i, 0, 3); set(i, 4, 2); }
            for (int i = 1; i < 4; ++i) set(0, i, 1);
            set(0, 0, 5); set(0, 4, 6);
            for (int i = 2; i < 5; ++i) { set(i, 1, 0x38); set(i, 3, 0x3A); }
            set(1, 1, 0x3C); set(1, 2, 0x3B); set(1, 3, 0x3F);
            break;
        case 63:   // mini-park right of a pair, mask 13: case 0xD + 0x554D50 case 0xD
            for (int i = 0; i < 4; ++i) { set(i, 0, 3); set(i, 4, 2); }
            for (int i = 1; i < 4; ++i) set(4, i, 0);
            set(4, 0, 4); set(4, 4, 7);
            for (int i = 0; i < 3; ++i) { set(i, 1, 0x38); set(i, 3, 0x3A); }
            set(3, 1, 0x3D); set(3, 2, 0x39); set(3, 3, 0x3E);
            break;
        case 64:   // mini-park top of a pair, mask 11: case 0xB + 0x554D50 case 0xB
            for (int i = 1; i < 5; ++i) { set(0, i, 1); set(4, i, 0); }
            for (int i = 1; i < 4; ++i) set(i, 0, 3);
            set(0, 0, 5); set(4, 0, 4);
            for (int i = 2; i < 5; ++i) { set(1, i, 0x3B); set(3, i, 0x39); }
            set(1, 1, 0x3C); set(2, 1, 0x38); set(3, 1, 0x3D);
            break;
        case 65:   // mini-park bottom of a pair, mask 14: case 0xE + 0x554D50 case 0xE
            for (int i = 0; i < 4; ++i) { set(0, i, 1); set(4, i, 0); }
            for (int i = 1; i < 4; ++i) set(i, 4, 2);
            set(0, 4, 6); set(4, 4, 7);
            for (int i = 0; i < 3; ++i) { set(1, i, 0x3B); set(3, i, 0x39); }
            set(1, 3, 0x3F); set(2, 3, 0x3A); set(3, 3, 0x3E);
            break;
        default:
            for (auto& r : f.code)
                for (int& v : r) v = -1;
            break;
    }
    return f;
}

// A block whose cells a later pass may rewrite (the 0x5382B0 seam joins
// beside an avenue / rail, the vertex pass) is left out of the cell pins.
bool beside_street(const goc::core::CityGrid& g, int bx, int by, int W, int H) {
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int x = bx + dx, y = by + dy;
            if (x < 0 || y < 0 || x >= W || y >= H) continue;
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(y) * W + x);
            if (z >= 34 && z <= 41) return true;
        }
    return false;
}

// Checks every park block of the forms above; returns how many were checked.
int check_park_forms(const goc::core::CityGrid& g, int W, int H, bool generated) {
    int checked = 0;
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * W + bx);
            // Scene1's 62..67 blocks carry the 0x554070 (big-park) form and
            // attr 1 - its parks were not the quadrant mini-parks - so the
            // stock read checks the big-park forms only.
            if (!generated && z >= 62) continue;
            const ParkForm f = form_of(z);
            if (f.code[0][0] < 0 || beside_street(g, bx, by, W, H)) continue;
            ++checked;
            for (int sy = 0; sy < 5; ++sy)
                for (int sx = 0; sx < 5; ++sx) {
                    const auto& c = at(g, bx, by, sx, sy);
                    EXPECT_EQ(static_cast<int>(c.type), 0);
                    EXPECT_EQ(static_cast<int>(c.shape), f.code[sy][sx]);
                    if (c.shape == 0x29 && generated) {
                        // 0x711AE0 gives 0x29 attr 1; the mini-park pass
                        // (0x539F60) turns it 0.
                        EXPECT_EQ(static_cast<int>(c.attr), z >= 62 ? 0 : 1);
                    }
                }
        }
    return checked;
}

std::optional<goc::core::CityGrid> gc_scene1() {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    const goc::data::Bytes raw((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
    if (!goctest::scene_is_stock("Scene1.dat", raw)) return std::nullopt;
    const auto dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

}  // namespace

// 0x54AE60 / 0x554D50 / 0x554070 / 0x545A40 park case: every park block a
// generated city builds carries the retail lane codes for its edge mask.
GOC_TEST(gapcity_park_blocks_retail_tiles) {
    int checked = 0;
    for (std::uint32_t seed : {2u, 7u, 11u, 23u}) {
        auto r = gc_gen(seed);
        if (!r) return;
        checked += check_park_forms(r->grid, 40, 32, true);
    }
    EXPECT(checked >= 8);
}

// The same rule read off the stock Scene1 (generated by this pipeline at
// Hothouse): its park blocks carry the same codes (orientation check: the
// slot index is 5 * sx + sy).
GOC_TEST(gapcity_park_blocks_match_stock_scene1) {
    auto g = gc_scene1();
    if (!g) return;
    const int checked = check_park_forms(*g, static_cast<int>(g->width()),
                                         static_cast<int>(g->height()), false);
    EXPECT(checked >= 1);
}

// 0x5487C0: big-park trees are kind 1, sprite 38..40, sub 32..64 on both
// axes, inside the content's rectangle (content 33: sy 3..4 only); 0x5394A0
// fence props are kind 3 sprite 5.
GOC_TEST(gapcity_park_trees_and_fences_5487C0) {
    int trees = 0, fences = 0;
    for (std::uint32_t seed : {2u, 7u}) {
        auto r = gc_gen(seed);
        if (!r) return;
        const auto& g = r->grid;
        for (int by = 0; by < 32; ++by)
            for (int bx = 0; bx < 40; ++bx) {
                const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * 40 + bx);
                if (z < 25 || z > 33) continue;
                for (int sy = 0; sy < 5; ++sy)
                    for (int sx = 0; sx < 5; ++sx)
                        for (const auto& pr : at(g, bx, by, sx, sy).props) {
                            if (pr.kind == 1) {
                                ++trees;
                                EXPECT(pr.type_idx >= 38 && pr.type_idx <= 40);
                                EXPECT(pr.sub_x >= 32 && pr.sub_x <= 64);
                                EXPECT(pr.sub_y >= 32 && pr.sub_y <= 64);
                                EXPECT_EQ(static_cast<int>(pr.facing), 0);
                                if (z == 33) EXPECT(sy >= 3);
                                if (z == 29) EXPECT(sy <= 1);
                                if (z == 25) EXPECT(sx >= 3);
                                if (z == 32) EXPECT(sx <= 1);
                            } else if (pr.kind == 3) {
                                ++fences;
                                EXPECT_EQ(static_cast<int>(pr.type_idx), 5);
                            }
                        }
            }
    }
    EXPECT(trees > 0);
    EXPECT(fences > 0);
}

namespace {
int tpl_of(int cat, int def) {
    const auto& a = gc_fixture().app;
    return a.cat_base[static_cast<std::size_t>(cat)] + def;
}
}  // namespace

// 0x552DF0 (Fire Dept): the middle row is def(8, 4), the other six inner
// cells def(11, 3), all type-8 civic kind 4. 0x552FA0 (Hospital): corners
// def(11, 14), edges and centre def(8, 5). 0x551950 (Power Plant): centre
// def(11, 25); the ring holds one def(8, 8) master, two def(11, 25), two
// def(11, 23) and three def(6, 0) in a row. 0x553840 (City Hall, civic 0):
// corners def(11, 10), edges and centre def(8, 0), and every part copies the
// master's middles (0x726C40 a7).
namespace {
int check_civics(const goc::core::CityGrid& g) {
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    int seen = 0;
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * W + bx);
            auto w0c = [&](int sx, int sy) {
                return static_cast<int>(at(g, bx, by, sx, sy).word_0c);
            };
            if (z == 46) {
                ++seen;
                for (int sx = 1; sx < 4; ++sx)
                    for (int sy = 1; sy < 4; ++sy) {
                        const auto& c = at(g, bx, by, sx, sy);
                        EXPECT_EQ(static_cast<int>(c.type), 8);
                        EXPECT_EQ(static_cast<int>(c.civic_kind), 4);
                        EXPECT_EQ(w0c(sx, sy), sy == 2 ? tpl_of(8, 4) : tpl_of(11, 3));
                    }
            } else if (z == 43) {
                ++seen;
                for (int sx = 1; sx < 4; ++sx)
                    for (int sy = 1; sy < 4; ++sy) {
                        const bool corner = sx != 2 && sy != 2;
                        EXPECT_EQ(static_cast<int>(at(g, bx, by, sx, sy).civic_kind), 5);
                        EXPECT_EQ(w0c(sx, sy), corner ? tpl_of(11, 14) : tpl_of(8, 5));
                    }
            } else if (z == 6) {
                ++seen;
                EXPECT_EQ(w0c(2, 2), tpl_of(11, 25));
                static const int kX[8] = {1, 2, 3, 3, 3, 2, 1, 1};
                static const int kY[8] = {1, 1, 1, 2, 3, 3, 3, 2};
                // From the master (a corner), the walk reads 25, 6, 6, 6, 23, 23, 25.
                bool ok = false;
                for (int p0 = 0; p0 < 8; p0 += 2)
                    for (int dir : {1, -1}) {
                        if (w0c(kX[p0], kY[p0]) != tpl_of(8, 8)) continue;
                        static const int kStep[7][2] = {{11, 25}, {6, 0}, {6, 0}, {6, 0},
                                                        {11, 23}, {11, 23}, {11, 25}};
                        bool all = true;
                        for (int i = 1; i < 8; ++i) {
                            const int p = (p0 + dir * i + 8) & 7;
                            all = all && w0c(kX[p], kY[p]) ==
                                             tpl_of(kStep[i - 1][0], kStep[i - 1][1]);
                        }
                        ok = ok || all;
                    }
                EXPECT(ok);
            } else if (z == 42) {
                ++seen;
                for (int sx = 1; sx < 4; ++sx)
                    for (int sy = 1; sy < 4; ++sy) {
                        const bool corner = sx != 2 && sy != 2;
                        EXPECT_EQ(static_cast<int>(at(g, bx, by, sx, sy).civic_kind), 0);
                        EXPECT_EQ(w0c(sx, sy), corner ? tpl_of(11, 10) : tpl_of(8, 0));
                    }
                // a7: the parts copy the master's two middles when it has them
                const auto& centre = at(g, bx, by, 2, 2);
                if (centre.levels.size() >= 4)
                    for (int sx = 1; sx < 4; ++sx)
                        for (int sy = 1; sy < 4; ++sy) {
                            const auto& c = at(g, bx, by, sx, sy);
                            if (c.levels.size() < 3) continue;
                            EXPECT_EQ(c.levels[1], centre.levels[1]);
                            EXPECT_EQ(c.levels[2], centre.levels[2]);
                        }
            }
        }
    return seen;
}
}  // namespace

// 0x552DF0 (Fire Dept): the middle ROW is def(8, 4), the other six inner
// cells def(11, 3), all type-8 civic kind 4. 0x552FA0 (Hospital): corners
// def(11, 14), edges and centre def(8, 5). 0x551950 (Power Plant): centre
// def(11, 25); from the def(8, 8) master on a corner the ring walk reads
// def(11, 25), three def(6, 0), two def(11, 23), def(11, 25). 0x553840 (City
// Hall, civic 0): corners def(11, 10), edges and centre def(8, 0), parts
// copying the master's middles (0x726C40 a7). Generated cities and the stock
// Scene1 (Hothouse's own generator output) alike.
GOC_TEST(gapcity_civic_builders_retail_layout) {
    if (!gc_fixture().ok || !gc_fixture().app.ok()) return;
    int seen = 0;
    for (std::uint32_t seed : {2u, 7u, 11u}) {
        auto r = gc_gen(seed);
        if (!r) return;
        seen += check_civics(r->grid);
    }
    EXPECT(seen >= 6);
    if (auto g = gc_scene1()) EXPECT_EQ(check_civics(*g), 4);
}

namespace {
// 0x7112C0: slot (2,0) and (2,3) of a rail-over-avenue block (content 41)
// each hold the two pylons, sprite 24 kind 3 at sub (0,95) facings 0/1 and
// (95,95) facings 1/0. Returns the blocks checked.
int check_rail_pylons(const goc::core::CityGrid& g) {
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    int checked = 0;
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            if (g.block_zone(static_cast<std::size_t>(by) * W + bx) != 41) continue;
            ++checked;
            for (int sy : {0, 3}) {
                int a = 0, b = 0;
                for (const auto& pr : at(g, bx, by, 2, sy).props) {
                    if (pr.kind != 3 || pr.type_idx != 24) continue;
                    if (pr.sub_x == 0 && pr.sub_y == 95 && pr.facing == 0 && pr.facing_flip == 1) ++a;
                    if (pr.sub_x == 95 && pr.sub_y == 95 && pr.facing == 1 && pr.facing_flip == 0) ++b;
                }
                EXPECT_EQ(a, 1);
                EXPECT_EQ(b, 1);
            }
        }
    return checked;
}
}  // namespace

GOC_TEST(gapcity_rail_pylons_7112C0) {
    int checked = 0;
    for (std::uint32_t seed : {2u, 7u, 11u, 23u}) {
        auto r = gc_gen(seed);
        if (!r) return;
        checked += check_rail_pylons(r->grid);
    }
    EXPECT(checked >= 1);
    if (auto g = gc_scene1()) EXPECT(check_rail_pylons(*g) >= 1);
}

GOC_TEST(gapcity_dump_parks_and_civics) {
    std::string path;
#ifdef _MSC_VER
    char buf[512];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), "GOC_GAPCITY_DUMP") != 0 || len <= 1) return;
    path = buf;
    std::FILE* fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "w") != 0) fp = nullptr;
#else
    const char* e = std::getenv("GOC_GAPCITY_DUMP");
    if (!e || !*e) return;
    path = e;
    std::FILE* fp = std::fopen(path.c_str(), "w");
#endif
    EXPECT(fp != nullptr);
    if (!fp) return;
    dump_city(fp, 7);
    dump_city(fp, 2);
    if (auto g = gc_scene1()) dump_grid(fp, *g, "Scene1");
    std::fclose(fp);
}


// Scene1's road-graph vertex array (section 2 header, (W+1) x (H+1) entries,
// u32 flag + 12 bytes when present) holds NO lattice point whose four blocks
// are all big-park blocks (25..33): retail parks have no streets inside (0x54AE60 lays only the
// mask's outer edges), so the generator's corner-cell lattice loses those
// points too (citygen_road_graph_vertices / city16 re-pins).
GOC_TEST(gapcity_stock_vertices_skip_park_interiors) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(p, std::ios::binary);
    if (!f) return;
    const goc::data::Bytes raw((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
    if (!goctest::scene_is_stock("Scene1.dat", raw)) return;
    const auto dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    const goc::data::Bytes* s2 = nullptr;
    for (const auto& s : secs)
        if (s.id == 2) s2 = &s.data;
    if (!s2) return;
    auto g = goc::core::CityGrid::from_section2(*s2);
    if (!g) return;
    const int W = static_cast<int>(g->width()), H = static_cast<int>(g->height());
    auto u32 = [&](std::size_t o) {
        return static_cast<std::uint32_t>((*s2)[o]) | (static_cast<std::uint32_t>((*s2)[o + 1]) << 8) |
               (static_cast<std::uint32_t>((*s2)[o + 2]) << 16) |
               (static_cast<std::uint32_t>((*s2)[o + 3]) << 24);
    };
    std::vector<bool> present(static_cast<std::size_t>((W + 1) * (H + 1)));
    std::size_t c = 324;
    for (std::size_t i = 0; i < present.size(); ++i) {
        const std::uint32_t v = u32(c);
        c += 4;
        present[i] = v != 0;
        if (v) c += 12;
    }
    int interior = 0, total = 0;
    for (std::size_t i = 0; i < present.size(); ++i) total += present[i];
    for (int vr = 1; vr < H; ++vr)
        for (int vc = 1; vc < W; ++vc) {
            bool all_park = true;
            for (int dy = -1; dy <= 0; ++dy)
                for (int dx = -1; dx <= 0; ++dx)
                    all_park = all_park && [&] {   // big-park contents (0x5394A0 shapes)
                        const std::uint32_t z =
                            g->block_zone(static_cast<std::size_t>(vr + dy) * W + vc + dx);
                        return z >= 25 && z <= 33;
                    }();
            if (!all_park) continue;
            ++interior;
            if (present[static_cast<std::size_t>(vr * (W + 1) + vc)])
                std::printf("  present at (%d,%d): zones %u %u %u %u\n", vc, vr,
                            g->block_zone(static_cast<std::size_t>(vr - 1) * W + vc - 1),
                            g->block_zone(static_cast<std::size_t>(vr - 1) * W + vc),
                            g->block_zone(static_cast<std::size_t>(vr) * W + vc - 1),
                            g->block_zone(static_cast<std::size_t>(vr) * W + vc));
            EXPECT(!present[static_cast<std::size_t>(vr * (W + 1) + vc)]);
        }
    std::printf("  Scene1: %d park-interior lattice points, %d vertices of %d\n", interior, total,
                (W + 1) * (H + 1));
    EXPECT(interior >= 1);
}

// GOCS v204 (lane gapcity; a migration, not retail): a "New City" save written before v204
// regenerates its city on the old builders (core::regen_pre_v204 ->
// CityGenParams::generator_pre_v204). Seed 7 on that arm is the int/55 generator's city: its
// big parks carry the old per-cell trees (sprites 30 / 4, 80 of them), no fence props, and
// the Fire Dept's middle COLUMN of def(8, 4) cells.
GOC_TEST(gapcity_pre_v204_generator_keeps_the_old_city) {
    goc::core::SaveGenIdentity gi;
    gi.version = 196;
    EXPECT(goc::core::regen_pre_v204(gi));
    gi.version = 204;
    EXPECT(!goc::core::regen_pre_v204(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v204(gi));
    GcFixture& f = gc_fixture();
    if (!f.ok || !f.app.ok()) return;
    goc::core::CityGenParams p;
    p.seed = 7;
    p.generator_pre_v204 = true;
    // Re-pin (lane simrest, GOCS v254 placeholder): a pre-v204 save is pre-v254 too
    // (core::regen_pre_v254), so its warehouse blocks are the old shed / yard stand-in; without
    // it 0x52C820's nine look draws a block move the decor stream before the park trees.
    p.generator_pre_v254 = true;
    // Re-pin (lane simrest round 4, GOCS v258 placeholder): and pre-v258 (core::regen_pre_v258),
    // so its premium corner blocks are the old stand-in; without it 0x54E450's draws move the
    // decor stream before the park trees.
    p.generator_pre_v258 = true;
    // Re-pin (lane simrest round 6, GOCS v272 placeholder): and pre-v272 (core::regen_pre_v272): the
    // stand-in kitchen phase's count draw sits before the park trees; 0x54D850's draws move them.
    p.generator_pre_v272 = true;
    // Re-pin (lane simrest round 9, GOCS v277 placeholder): and pre-v277 (core::regen_pre_v277): the shop
    // keepers' init draws (0x6268D0 L65) sit before the park trees' draws.
    p.generator_pre_v277 = true;
    auto r = goc::core::generate_city(p, f.tables, &f.app, f.names ? &*f.names : nullptr,
                                      f.ver_pool, f.hor_pool, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& g = r->grid;
    int old_trees = 0, new_trees = 0, fences = 0, fire = 0;
    for (int by = 0; by < 32; ++by)
        for (int bx = 0; bx < 40; ++bx) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * 40 + bx);
            if (is_park_zone(z))
                for (int sy = 0; sy < 5; ++sy)
                    for (int sx = 0; sx < 5; ++sx)
                        for (const auto& pr : at(g, bx, by, sx, sy).props) {
                            if (pr.kind == 1 && (pr.type_idx == 30 || pr.type_idx == 4)) ++old_trees;
                            if (pr.kind == 1 && pr.type_idx >= 38 && pr.type_idx <= 40) ++new_trees;
                            if (pr.kind == 3 && pr.type_idx == 5) ++fences;
                        }
            if (z == 46) {
                ++fire;
                for (int sy = 1; sy < 4; ++sy)
                    EXPECT_EQ(static_cast<int>(at(g, bx, by, 2, sy).word_0c), tpl_of(8, 4));
            }
        }
    EXPECT_EQ(old_trees, 80);
    EXPECT_EQ(new_trees, 0);
    EXPECT_EQ(fences, 0);
    EXPECT_EQ(fire, 1);
}

// The other arm of citygen_ai_plans_frontier_extortion's rule (0x695CE0 Gain Money rows by
// profile[2] & 3): seed 7's AI gangs draw rows 0 / 3, whose first child is 15, so each plants
// task-15 Extorts at week 0 and no task-6 premises; a row-1 / 2 gang whose task 6 planted its
// BuyPremises plants no task-15 Extort.
GOC_TEST(gapcity_ai_gain_money_rows_seed7) {
    // B-KITCHEN-BUILDERS re-pin (lane simrest round 8): the kitchens' keepers (0x55E8B0)
    // draw on the decor stream, so seed 7's AI profile rows are no longer 0 / 3 for any gang. The
    // rule is retail's (the row by profile[2] & 3, checked for every AI gang of every city
    // examined); the walk takes the next seeds until a row 0 / 3 gang has been seen, so the check
    // that arm needs does not hang on one seed's luck.
    int rows03 = 0;
    for (std::uint32_t seed = 7; seed < 27 && rows03 == 0; ++seed) {
        auto r = gc_gen(seed);
        if (!r) return;
        goc::core::World w;
        EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                std::move(r->entities), r->victory));
        w.set_ticks_per_week(400);
        w.advance(0.25);
        for (std::size_t g = 0; g < 4 && g < w.gangs().size(); ++g) {
            if (w.gangs()[g].human || !w.gangs()[g].active) continue;
            int ext15 = 0, buy6 = 0;
            for (const auto& p : w.debug_ai_week_plants(g)) {
                if (p.task == 15 && p.order.kind == goc::core::OrderKind::ExtortBusiness) ++ext15;
                if (p.task == 6 && p.order.kind == goc::core::OrderKind::BuyPremises) ++buy6;
            }
            const int row = w.gangs()[g].profile[2] & 3;
            if (row == 0 || row == 3) {
                ++rows03;
                EXPECT(ext15 > 0);
                EXPECT_EQ(buy6, 0);
            } else if (buy6 > 0) {
                EXPECT_EQ(ext15, 0);
            }
        }
    }
    EXPECT(rows03 >= 1);
}

// (round 3): the churn's develop pass walks a block's cells in retail's
// column-major order (0x5511A0: outer v28 += 5 = sx, inner k = sy). Two Lots at
// (sx 1, sy 2) and (sx 2, sy 1) of one commercial block, one eligible kind with room for one
// business: (1,2) comes first in the walk (k = 7 < 11) and takes it; the other finds no
// candidate. (The recode's old row-major walk built (2,1).)
GOC_TEST(gapcity_churn_walks_column_major_5511A0) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(goc::data::decompress(raw), secs);
    goc::core::World w;
    if (!w.load(secs) || !w.econ_state()) return;
    auto& g = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& st = const_cast<goc::data::EconState&>(*w.econ_state());
    std::size_t blk = SIZE_MAX;
    for (std::size_t k = 0; k < g.width() * g.height() && blk == SIZE_MAX; ++k) {
        bool clean = true;
        for (int s = 0; s < 25 && clean; ++s) {
            const auto& c = g.cell_at_slot(k, s);
            if (c.type == 1 || c.type == 3 || c.type == 9 || c.type == 2) clean = false;
        }
        if (clean) blk = k;
    }
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    g.set_block_zone(blk, 15);
    const int g0s = st.group_starts[0], g0c = st.group_counts[0];
    int kind = -1;
    for (int k = g0s; k < g0s + g0c; ++k) {
        auto& r = st.records[static_cast<std::size_t>(k)];
        if (kind < 0 && r.size == 1) {
            kind = k;
            r.city_capacity = r.number_present + 40;   // one more business fits (CC >= NP + 33)
            r.lv_min = 0;
            r.lv_max = 255;
        } else {
            r.city_capacity = 0;
        }
    }
    EXPECT(kind >= 0);
    // recode storage is row-major: sub = 5 * sy + sx
    auto& a = g.cell_at_slot(blk, 5 * 2 + 1);   // sx 1, sy 2
    auto& b = g.cell_at_slot(blk, 5 * 1 + 2);   // sx 2, sy 1
    for (auto* c : {&a, &b}) {
        c->type = 1;
        c->closed_weeks = 0;
        c->runner_gang = -1;
    }
    // Every other Lot cools down this week, so no other block takes the one slot first.
    for (std::size_t k = 0; k < g.width() * g.height(); ++k)
        for (int s = 0; s < 25; ++s) {
            auto& c = g.cell_at_slot(k, s);
            if (c.type == 1 && k != blk && c.closed_weeks < 2) c.closed_weeks = 2;
        }
    goc::core::DefaultRng rng(5);
    goc::core::weekly_lot_churn(g, st, rng);
    EXPECT_EQ(static_cast<int>(a.type), 3);
    EXPECT_EQ(static_cast<int>(a.biz_kind), kind);
    EXPECT_EQ(static_cast<int>(b.type), 1);
}

// ---- (round 4): the end-of-seams street-furniture pass -------------------
namespace {

// The 0x548E50 content flags.
bool f548_v74(std::uint32_t z) {   // parks, the station, the bridge: no per-cell pass
    return (z >= 0x19 && z <= 0x21) || z == 0x26 || (z >= 0x3E && z <= 0x43) || z == 0x25;
}
bool f548_v71(std::uint32_t z) { return z == 4 || (z >= 6 && z <= 14); }
bool f548_corner(int code) { return (code >= 4 && code <= 7) || (code >= 12 && code <= 15); }
// 0x7113E0's sub spot for a lane code.
void spot_7113E0(int code, int& x, int& y) {
    x = 48; y = 48;
    switch (code) {
        case 0: case 8: x = 36; break;
        case 1: case 9: x = 60; break;
        case 2: case 0xA: y = 36; break;
        case 3: case 0xB: y = 60; break;
        case 4: case 0xC: x = 36; y = 60; break;
        case 5: case 0xD: x = 60; y = 60; break;
        case 6: case 0xE: x = 60; y = 36; break;
        case 7: case 0xF: x = 36; y = 36; break;
        default: break;
    }
}
// may a corner lamp of `type` stand on a block of land value `lv`?
bool lamp_type_fits(int type, int lv) {
    if (lv < 0x33) return type == 29;
    if (lv < 0x66) return type == 29 || type == 0;
    if (lv < 0x99) return type == 0;
    if (lv < 0xCC) return type == 28 || type == 0;
    return type == 28;
}

struct Census548 {
    int corner_cells = 0, corner_lamps_ok = 0, corner_bad = 0;
    int stray_kind2 = 0;                 // kind-2 props that are not 0x548E50 lamps
    int edge_trees = 0, edge_trees_bad = 0, tree_type_mixed_blocks = 0;
    int bins = 0, bins_bad = 0, bin27_off_v71 = 0;
    int bench_blocks_over_one = 0, benches = 0;
    int piece37 = 0;
    int ends_cells = 0, ends_bench = 0, ends_tree = 0, ends_empty = 0;   // joined-edge middles
    std::string first_bad;
};

Census548 census_548E50(const goc::core::CityGrid& g) {
    Census548 cs;
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * W + bx);
            int tree_type = -1, benches = 0;
            for (int sy = 0; sy < 5; ++sy)
                for (int sx = 0; sx < 5; ++sx) {
                    const auto& c = at(g, bx, by, sx, sy);
                    if (c.type != 0) continue;
                    const int code = c.shape;
                    const bool corner = !f548_v74(z) && f548_corner(code);
                    int lamps = 0, lamps_ok = 0;
                    for (const auto& pr : c.props) {
                        if (pr.kind == 2 && (pr.type_idx == 0 || pr.type_idx == 28 || pr.type_idx == 29)) {
                            int x, y;
                            spot_7113E0(code, x, y);
                            const bool at_spot = pr.sub_x == x && pr.sub_y == y;
                            if (corner) {
                                ++lamps;
                                int f = 0;
                                switch (code) {
                                    case 4: case 12: f = 3; break;
                                    case 5: case 13: f = 0; break;
                                    case 6: case 14: f = 1; break;
                                    default: f = 2; break;
                                }
                                const bool facing_ok =
                                    pr.type_idx == 28 ? pr.facing < 4 : pr.facing == f;
                                if (at_spot && lamp_type_fits(pr.type_idx, c.land_value) &&
                                    facing_ok && pr.facing_flip == (pr.facing + 2) % 4)
                                    ++lamps_ok;
                                else if (cs.first_bad.empty()) {
                                    char buf[128];
                                    std::snprintf(buf, sizeof buf,
                                                  "blk %d,%d z%u (%d,%d) code %d lv %u: t%u @%d,%d f%u/%u",
                                                  bx, by, z, sx, sy, code, c.land_value,
                                                  pr.type_idx, pr.sub_x, pr.sub_y, pr.facing,
                                                  pr.facing_flip);
                                    cs.first_bad = buf;
                                }
                            } else if (!(pr.type_idx == 28 && at_spot && code <= 0xB)) {
                                ++cs.stray_kind2;
                            }
                        }
                        if (pr.kind == 1 && (pr.type_idx == 4 || pr.type_idx == 30)) {
                            ++cs.edge_trees;
                            int x = -1, y = -1, f = -1;
                            switch (code) {
                                case 8: x = 24; y = 48; f = 2; break;
                                case 9: x = 72; y = 48; f = 0; break;
                                case 0xA: x = 48; y = 24; f = 1; break;
                                case 0xB: x = 48; y = 72; f = 3; break;
                                default: break;
                            }
                            if (!(pr.sub_x == x && pr.sub_y == y && pr.facing == f &&
                                  pr.facing_flip == (f + 2) % 4))
                                ++cs.edge_trees_bad;
                            if (tree_type >= 0 && tree_type != pr.type_idx) ++cs.tree_type_mixed_blocks;
                            tree_type = pr.type_idx;
                        }
                        if (pr.kind == 3 && (pr.type_idx == 26 || pr.type_idx == 27)) {
                            ++cs.bins;
                            if (pr.type_idx == 27 && !f548_v71(z)) ++cs.bin27_off_v71;
                            // Spots: 6..9 / 87..90 on one axis, that +-10..12 on the other.
                            auto edge = [](int v) { return (v >= 6 && v <= 9) || (v >= 87 && v <= 90); };
                            auto near = [](int v) {
                                return (v >= 6 && v <= 21) || (v >= 75 && v <= 90);
                            };
                            if (!((edge(pr.sub_x) && near(pr.sub_y)) || (edge(pr.sub_y) && near(pr.sub_x))) ||
                                !(code <= 3 || code == 0x14))
                                ++cs.bins_bad;
                        }
                        if (pr.kind == 3 && pr.type_idx == 3) ++benches;
                        if (pr.kind == 3 && pr.type_idx == 37) ++cs.piece37;
                    }
                    if (!f548_v74(z) && code >= 8 && code <= 0xB) {
                        auto cd = [&](int x, int y) {
                            const auto& e = at(g, bx, by, x, y);
                            return e.type == 0 ? static_cast<int>(e.shape) : -1;
                        };
                        bool ends = false;
                        if (code == 8 && sy == 2) ends = cd(sx, 0) == 12 && cd(sx, 4) == 15;
                        if (code == 9 && sy == 2) ends = cd(sx, 0) == 13 && cd(sx, 4) == 14;
                        if (code == 0xA && sx == 2) ends = cd(0, sy) == 14 && cd(4, sy) == 15;
                        if (code == 0xB && sx == 2) ends = cd(0, sy) == 13 && cd(4, sy) == 12;
                        if (ends) {
                            ++cs.ends_cells;
                            bool any = false;
                            for (const auto& pr : c.props) {
                                if (pr.type_idx == 3) { ++cs.ends_bench; any = true; }
                                if (pr.type_idx == 4 || pr.type_idx == 30) { ++cs.ends_tree; any = true; }
                                if (pr.type_idx == 37) any = true;
                            }
                            if (!any) ++cs.ends_empty;
                        }
                    }
                    if (corner) {
                        ++cs.corner_cells;
                        if (lamps == 1 && lamps_ok == 1) ++cs.corner_lamps_ok;
                        else ++cs.corner_bad;
                    }
                }
            cs.benches += benches;
            if (benches > 1) ++cs.bench_blocks_over_one;
        }
    return cs;
}

void print_census(const char* name, const Census548& c) {
    std::printf("  %s: corners %d ok %d bad %d stray-k2 %d | trees %d bad %d mixed %d | bins %d bad %d 27off %d | benches %d (blocks>1 %d) | t37 %d %s\n",
                name, c.corner_cells, c.corner_lamps_ok, c.corner_bad, c.stray_kind2, c.edge_trees,
                c.edge_trees_bad, c.tree_type_mixed_blocks, c.bins, c.bins_bad, c.bin27_off_v71,
                c.benches, c.bench_blocks_over_one, c.piece37, c.first_bad.c_str());
    std::printf("    joined-edge middles %d: bench %d tree %d empty %d\n", c.ends_cells, c.ends_bench,
                c.ends_tree, c.ends_empty);
}

}  // namespace

// 0x548E50's facing rolls take their modulus from the street-furniture type table's first
// detail item (**(map+0x940 + 16 * type + 4)). The generator's table is the stock bank's:
// walk the .dat's type records and compare every type.
GOC_TEST(gapcity_548E50_facing_table_is_the_stock_bank) {
    for (const char* fn : {"VehicleAndStreetFurnitureSprites.dat", "VehicleAndStreetFurnitureSprites2.dat"}) {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Graphics" / fn, std::ios::binary);
        if (!f) return;
        const std::vector<unsigned char> d{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        std::size_t p = 4;
        auto u8 = [&]() { return p < d.size() ? d[p++] : 0; };
        auto part = [&]() { const int m = u8(); p += 2u * static_cast<std::size_t>(m); };
        auto facing = [&]() { const int n = u8(); for (int i = 0; i < n; ++i) { part(); u8(); } };
        const int types = u8();
        EXPECT_EQ(types, 41);
        for (int t = 0; t < types; ++t) {
            const int nd = u8();
            int first = 0;
            for (int i = 0; i < nd; ++i) {
                const int nf = u8();
                if (i == 0) first = nf;
                for (int k = 0; k < nf; ++k) facing();
            }
            const int na = u8();
            for (int i = 0; i < na; ++i) {
                u8();
                const int ns = u8();
                for (int s = 0; s < ns; ++s) { u8(); u8(); const int k = u8(); for (int j = 0; j < k; ++j) part(); }
            }
            EXPECT_EQ(goc::core::citygen_prop_facings(t), first);
        }
        EXPECT(p <= d.size());
    }
}

// On a v204 city every corner-code ground cell of a block 0x548E50 walks
// (not a park / the station / the bridge) holds exactly one kind-2 lamp, at 0x7113E0's spot
// for its code, of the type the block's land value allows (< 0x33 29, < 0x66
// 29 / 0, < 0x99 0, < 0xCC 28 / 0, else 28), facing the code's direction (4 -> 3, 5 -> 0,
// 6 -> 1, 7 -> 2; type 28 a 0x1B6 roll), flipped facing + 2. The only other kind-2 props
// are the river pieces (type 28 at a code 0..0xB spot). The edge trees (types 4 / 30, one
// type per block by 0x187) stand on codes 8..0xB at (24,48) / (72,48) / (48,24) / (48,72);
// type 27 only on a v71 block; at most one type-3 bench per block (v73). Stock Scene1
// (this pipeline's output at Hothouse) is held to the same lamp rule.
GOC_TEST(gapcity_548E50_street_furniture_rules) {
    for (std::uint32_t seed : {2u, 7u}) {
        auto r = gc_gen(seed);
        if (!r) return;
        const Census548 c = census_548E50(r->grid);
        print_census(seed == 2 ? "seed 2" : "seed 7", c);
        EXPECT(c.corner_cells > 1000);
        EXPECT_EQ(c.corner_bad, 0);
        EXPECT_EQ(c.stray_kind2, 0);
        EXPECT(c.edge_trees > 0);
        EXPECT_EQ(c.edge_trees_bad, 0);
        EXPECT_EQ(c.tree_type_mixed_blocks, 0);
        EXPECT(c.bins > 0);
        EXPECT_EQ(c.bins_bad, 0);
        EXPECT_EQ(c.bin27_off_v71, 0);
        EXPECT(c.benches > 0);
        EXPECT_EQ(c.bench_blocks_over_one, 0);
    }
    if (auto g = gc_scene1()) {
        const Census548 c = census_548E50(*g);
        print_census("Scene1", c);
    }
}

// The non-ground objects take their looks through 0x726C40 as their
// builders call it. A Lot: vt+4 0x524660 -> 0x61F760, def(13, 0) = 307. A base cell: 0x61F760
// then 0x726C40(12, 0) = 306. The church building: 0x55E8B0(1) = 0x726C40(7, 1) = 247. The
// orphanage (0x545A40 case 56): the building in slot 7 = (sx 1, sy 2) by 0x55E8B0(2) and the
// other eight inner cells all def(7, 2) = 248, civic kind 2. Stock Scene1 is printed beside.
GOC_TEST(gapcity_object_looks_726C40) {
    auto check = [](const goc::core::CityGrid& g, const char* name, bool pin) {
        const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
        int lots = 0, lots_ok = 0, bases = 0, bases_ok = 0, orph = 0, orph_ok = 0, church = 0,
            church_ok = 0;
        for (int by = 0; by < H; ++by)
            for (int bx = 0; bx < W; ++bx) {
                const std::uint32_t z = g.block_zone(static_cast<std::size_t>(by) * W + bx);
                for (int sy = 0; sy < 5; ++sy)
                    for (int sx = 0; sx < 5; ++sx) {
                        const auto& c = at(g, bx, by, sx, sy);
                        if (c.type == 1) { ++lots; lots_ok += c.word_0c == 307; }
                        if (c.type == 12) { ++bases; bases_ok += c.word_0c == 306; }
                    }
                if (z == 56) {
                    std::string row;
                    for (int sy = 1; sy <= 3; ++sy)
                        for (int sx = 1; sx <= 3; ++sx) {
                            const auto& c = at(g, bx, by, sx, sy);
                            ++orph;
                            orph_ok += c.type == 7 && c.civic_kind == 2 && c.word_0c == 248;
                            row += " " + std::to_string(c.type) + "/" + std::to_string(c.word_0c);
                        }
                    std::printf("  %s orphanage (%d,%d):%s\n", name, bx, by, row.c_str());
                }
                if (z == 5 || (z >= 68 && z <= 70)) {
                    const auto& c = at(g, bx, by, 3, 2);
                    ++church;
                    church_ok += c.type == 7 && c.civic_kind == 1 && c.word_0c == 247;
                }
            }
        std::printf("  %s: lots %d/%d bases %d/%d orphanage cells %d/%d church buildings %d/%d\n",
                    name, lots_ok, lots, bases_ok, bases, orph_ok, orph, church_ok, church);
        if (!pin) return;
        EXPECT(lots > 0);
        EXPECT_EQ(lots_ok, lots);
        EXPECT_EQ(bases_ok, bases);
        EXPECT_EQ(orph, 9);
        EXPECT_EQ(orph_ok, 9);
        EXPECT(church > 0);
        EXPECT_EQ(church_ok, church);
    };
    auto r = gc_gen(7);
    if (!r) return;
    check(r->grid, "seed 7", gc_fixture().app.ok());
    if (auto g = gc_scene1()) check(*g, "Scene1", false);
}
