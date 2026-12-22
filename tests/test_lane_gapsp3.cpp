// Lane gapsp3 round 1. Retail rules pinned here:
//  - 0x5DB940 L350: the man who dies calls vt+0x88(5, 2, 21, 0) = 0x5DD630(radius 5, mask 2, code 21,
//    latched): every person of class >= 0x10 on a street cell of the 11 x 11 square but the sender
//    gets (sender, 21) through vt+0x60 (a head's queue 0x4C9A20, the hood's / the civilian's single
//    slot 0x5A40C0, last writer wins). Played later by the receiver's drain; 0x4C9A60 case 21 is the
//    head's "a man died" look, the other classes have no arm for 21.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace fs = std::filesystem;

namespace {

bool gp3_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> gp3_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());
    return w;
}

auto& gp3_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

struct Gp3Cast {
    std::size_t v = SIZE_MAX;    // the victim hood
    std::size_t h = SIZE_MAX;    // his head
    std::size_t a = SIZE_MAX;    // a rival hood (the shooter)
    std::size_t ah = SIZE_MAX;   // the rival's head
    std::size_t mate = SIZE_MAX; // a second hood of the victim's head
    bool ok() const { return v != SIZE_MAX && h != SIZE_MAX && a != SIZE_MAX && ah != SIZE_MAX; }
};

bool gp3_free(World& w, int c, int r) { return w.movement().walkable(c, r); }

// Put entity i on the first free cell of the rings around (c, r).
bool gp3_put(World& w, std::size_t i, int c, int r) {
    auto& all = gp3_all(w);
    for (int radius = 0; radius <= 5; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!gp3_free(w, c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = all[i].sub_y = 48;
                return true;
            }
    return false;
}

// A victim hood with a live head (class 28) and a rival hood with a head of another gang, all on open
// street cells around (60, 60), no orders, the police moved off the scene, every other man of the two
// gangs sent to the far corner (the counts the head's arm reads are then the cast's alone).
Gp3Cast gp3_cast(World& w) {
    Gp3Cast c;
    auto& all = gp3_all(w);
    int gv = -1, ga = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang > 3) continue;
        if (e.head_index1 == 0 || e.head_index1 > all.size()) continue;
        const Entity& hd = all[e.head_index1 - 1];
        if (!hd.alive || hd.raw_tag != 28) continue;
        if (c.v == SIZE_MAX) {
            c.v = i;
            c.h = e.head_index1 - 1;
            gv = e.gang;
        } else if (e.gang != gv && c.a == SIZE_MAX) {
            c.a = i;
            c.ah = e.head_index1 - 1;
            ga = e.gang;
        }
    }
    if (!c.ok()) return c;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (i == c.v || i == c.h || i == c.a || i == c.ah) continue;
        const bool police = e.raw_tag >= 17 && e.raw_tag <= 20;
        const bool gang = e.gang == gv || e.gang == ga;
        if ((police || gang) && e.on_map()) {
            e.fine_col = 5;
            e.fine_row = 5;
        }
    }
    for (const std::size_t i : {c.v, c.h, c.a, c.ah}) w.orders().clear(i);
    gp3_put(w, c.v, 60, 60);
    gp3_put(w, c.h, all[c.v].fine_col, all[c.v].fine_row);
    gp3_put(w, c.a, all[c.v].fine_col + 2, all[c.v].fine_row);
    gp3_put(w, c.ah, all[c.a].fine_col, all[c.a].fine_row);
    for (const std::size_t i : {c.v, c.h, c.a, c.ah}) {
        all[i].arrested = false;
        all[i].aboard = false;
        all[i].weapon = 9;
        all[i].stealth = 255;
    }
    return c;
}

std::size_t gp3_tagged(World& w, int tag, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

}  // namespace

// 0x5DB940 L350: a man dies -> every gang head / hood / civilian within 5 cells on a street cell
// hears (him, 21) through its mailbox; the sender, a man 12 cells off and a man the die gate refuses
// (the Die returns false: nothing) hear nothing.
GOC_TEST(gapsp3_stim_a_dying_man_posts_code_21_to_every_person_within_5) {
    if (!gp3_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gp3_world();
    EXPECT(w.has_value());
    if (!w) return;
    const Gp3Cast c = gp3_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = gp3_all(*w);
    EXPECT(gp3_put(*w, c.ah, all[c.a].fine_col + 12, all[c.a].fine_row));   // out of the square
    const std::size_t civ = gp3_tagged(*w, 16);
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    EXPECT(gp3_put(*w, civ, all[c.a].fine_col - 2, all[c.a].fine_row));
    w->orders().clear(civ);
    w->debug_mail_post(civ, c.v, 0);   // a pending code 0 (the flee): the dying man's call overwrites it
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(civ)), 1);
    goc::core::DefaultRng rng(0x5DB9u);
    EXPECT(w->orders().die(c.a, w->entities_mutable(), rng));
    std::uint8_t code = 99;
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 1);                    // 0x4C9A20
    EXPECT_EQ(w->debug_mail_top(c.h, &code), static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(static_cast<int>(code), 21);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.v)), 1);                    // 0x5A40C0
    EXPECT_EQ(w->debug_mail_top(c.v, &code), static_cast<std::uint32_t>(c.a) + 1);
    EXPECT_EQ(static_cast<int>(code), 21);
    EXPECT_EQ(w->debug_mail_top(civ, &code), static_cast<std::uint32_t>(c.a) + 1);   // last writer
    EXPECT_EQ(static_cast<int>(code), 21);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.a)), 0);                    // the sender
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.ah)), 0);                   // out of range
    // a second Die of the same man (already falling): 0x5DB940's state guard returns first, no call
    w->debug_mail_drain(c.h);
    w->debug_mail_drain(c.v);
    w->orders().die(c.a, w->entities_mutable(), rng);
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
}

// 0x5DD420 case 0 / mask 2: a building cell is not heard by the street broadcast (mask 2 reads
// street cells only), so a head standing inside a building hears no dying man.
GOC_TEST(gapsp3_stim_the_street_mask_skips_building_cells) {
    if (!gp3_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gp3_world();
    EXPECT(w.has_value());
    if (!w) return;
    const Gp3Cast c = gp3_cast(*w);
    EXPECT(c.ok());
    if (!c.ok()) return;
    auto& all = gp3_all(*w);
    EXPECT(gp3_put(*w, c.ah, all[c.a].fine_col + 12, all[c.a].fine_row));
    // move the head onto a building cell near the dying man
    const auto* grid = w->grid();
    bool put = false;
    for (int dy = -4; dy <= 4 && !put; ++dy)
        for (int dx = -4; dx <= 4 && !put; ++dx) {
            const auto* cell = grid ? grid->at(static_cast<std::uint32_t>(all[c.a].fine_col + dx),
                                               static_cast<std::uint32_t>(all[c.a].fine_row + dy))
                                    : nullptr;
            if (!cell || cell->type < 1 || cell->type > 11) continue;
            all[c.h].fine_col = static_cast<std::uint16_t>(all[c.a].fine_col + dx);
            all[c.h].fine_row = static_cast<std::uint16_t>(all[c.a].fine_row + dy);
            put = true;
        }
    EXPECT(put);
    if (!put) return;
    goc::core::DefaultRng rng(0x5DB9u);
    EXPECT(w->orders().die(c.a, w->entities_mutable(), rng));
    EXPECT_EQ(static_cast<int>(w->debug_mail_count(c.h)), 0);
}

// 0x5C4610: a type 6 / 7 / 8 cell is resolved to its compound's anchor,
// the least column then row of the block's nine inner cells of the same kind that pass the door test
// 0x60A510 (0x5C4950 / 0x5C4700 / 0x5C4A60), so every cell of one compound answers one anchor inside
// the block (or the block's far corner when none passes); a type-3 / 9 part answers its master; any
// other cell stays. Scene1 holds 144 warehouse cells (type 6).
GOC_TEST(gapsp3_compound_5c4610_resolves_6_7_8_to_one_anchor_a_block) {
    if (!gp3_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gp3_world();
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    int seen[12] = {};
    int moved[12] = {};
    int anchors = 0;
    int bad = 0;
    for (std::uint32_t r = 0; r < grid->fine_height(); ++r)
        for (std::uint32_t c = 0; c < grid->fine_width(); ++c) {
            const auto* cell = grid->at(c, r);
            if (!cell) continue;
            const auto res = w->debug_resolve_5c4610(static_cast<int>(c), static_cast<int>(r));
            if (cell->type == 3 || cell->type == 9) {
                const bool part = cell->master_col != 0xFFFF || cell->master_row != 0xFFFF;
                const int ec = part ? cell->master_col : static_cast<int>(c);
                const int er = part ? cell->master_row : static_cast<int>(r);
                if (res.first != ec || res.second != er) ++bad;
                continue;
            }
            if (cell->type != 6 && cell->type != 7 && cell->type != 8) {
                if (res.first != static_cast<int>(c) || res.second != static_cast<int>(r)) ++bad;
                continue;
            }
            ++seen[cell->type];
            const int bx = static_cast<int>(c) - static_cast<int>(c) % 5;
            const int by = static_cast<int>(r) - static_cast<int>(r) % 5;
            if (res.first != static_cast<int>(c) || res.second != static_cast<int>(r)) ++moved[cell->type];
            else ++anchors;
            const bool corner = res.first == bx + 5 && res.second == by + 5;
            const bool inner = res.first >= bx + 1 && res.first <= bx + 3 && res.second >= by + 1 &&
                               res.second <= by + 3;
            if (!corner && !inner) ++bad;
            if (inner) {   // the anchor is a cell of the same compound: the kind and type match
                const auto* a = grid->at(static_cast<std::uint32_t>(res.first),
                                         static_cast<std::uint32_t>(res.second));
                if (!a || a->type != cell->type) ++bad;
                // and every other cell of this compound (same block, type, kind) answers it too
                for (int dx = 1; dx <= 3; ++dx)
                    for (int dy = 1; dy <= 3; ++dy) {
                        const auto* o = grid->at(static_cast<std::uint32_t>(bx + dx),
                                                 static_cast<std::uint32_t>(by + dy));
                        if (!o || o->type != cell->type) continue;
                        const bool same = cell->type == 6 ||
                                          (cell->type == 7
                                               ? grid->charity_subkind(o->fine_col, o->fine_row) ==
                                                     grid->charity_subkind(cell->fine_col, cell->fine_row)
                                               : o->civic_kind == cell->civic_kind);
                        if (!same) continue;
                        const auto ro = w->debug_resolve_5c4610(bx + dx, by + dy);
                        if (ro != res) ++bad;
                    }
            }
        }
    std::printf("  type 6: %d cells (%d moved), 7: %d (%d), 8: %d (%d), anchors %d, bad %d\n", seen[6],
                moved[6], seen[7], moved[7], seen[8], moved[8], anchors, bad);
    EXPECT_EQ(bad, 0);
    EXPECT(seen[6] > 0);
    EXPECT(moved[6] > 0);   // a 3 x 3 warehouse block resolves most of its cells to one corner
}

// 0x584940 (the FBI detail's phase-1 gate): the dest goes through the whole 0x609CF0 -
// GetType 1..10, flag window 0x480 clear, then its rand(0x13) % 4 and a template side with a door onto
// pavement. The gate draws once past the front gate and not before; a booked site (window 0x80) or a
// street cell is refused with no draw.
GOC_TEST(gapsp3_ord_area_the_raid_dest_takes_the_whole_609cf0_gate) {
    if (!gp3_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = gp3_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    int col = -1, row = -1, street_c = -1, street_r = -1;
    for (std::uint32_t r = 0; r < grid->fine_height() && col < 0; ++r)
        for (std::uint32_t c = 0; c < grid->fine_width() && col < 0; ++c) {
            const auto* cell = grid->at(c, r);
            if (!cell) continue;
            if (cell->type == 0 && street_c < 0) { street_c = static_cast<int>(c); street_r = static_cast<int>(r); }
            if (cell->type >= 1 && cell->type <= 10 && (cell->order_flags & 0x480) == 0 && cell->works_state == 0 &&
                w->debug_site_has_door(static_cast<int>(c), static_cast<int>(r))) {
                col = static_cast<int>(c);
                row = static_cast<int>(r);
            }
        }
    EXPECT(col >= 0);
    EXPECT(street_c >= 0);
    if (col < 0 || street_c < 0) return;
    const std::uint64_t s0 = w->debug_rng_state();
    EXPECT(w->debug_raid_site_ok(col, row));
    EXPECT(w->debug_rng_state() != s0);   // the one rand(0x13) % 4
    // a street cell: refused at the front gate, no draw
    const std::uint64_t s1 = w->debug_rng_state();
    EXPECT(!w->debug_raid_site_ok(street_c, street_r));
    EXPECT(w->debug_rng_state() == s1);
    // the booked raze (window 0x80): refused with no draw
    goc::core::Cell* cm = grid->at_mutable(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    cm->order_flags = static_cast<std::uint16_t>(cm->order_flags | 0x80);
    EXPECT(!w->debug_raid_site_ok(col, row));
    EXPECT(w->debug_rng_state() == s1);
}
