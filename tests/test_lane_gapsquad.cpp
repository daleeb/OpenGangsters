// Lane gapsquad (OpenGOC gap sort s2 rows 3 / 4 / 7 / 10, 2026-12-06): retail-rule pins.
//  - 0x4E1D30, the gangster's vt+0xC4 (the tail goal's case-4 test for bits & 7 == 3, the
//    Kill / Assault pursuits): his own vt+0xC0 0x6F97A0 at the point, then the armed men of
//    his +0x114 list vote by theirs; true when no < yes (he counts as one yes).
//  - 0x4DA9D0's arrested arm 0x4DCC30: a class 28 / 31 man whose holder is gone is
//    let go home: bit 0x80 off for him and his +0x114 men, his order becomes a Return to base
//    to 0x6E1350's spot (the HQ spot, or a nearer type-10 premises of his gang).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::vector<goc::core::Entity>& ents(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// The first live person of raw tag `tag` standing on pavement, not in `skip`.
std::size_t find_tag(goc::core::World& w, int tag, const std::vector<std::size_t>& skip,
                     bool pavement = true) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        bool skipped = false;
        for (std::size_t k : skip) skipped = skipped || k == i;
        if (skipped) continue;
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.raw_tag != tag) continue;
        if (pavement && !w.movement().walkable(e.fine_col, e.fine_row)) continue;
        return i;
    }
    return SIZE_MAX;
}

void place(goc::core::Entity& e, int col, int row) {
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
}

}  // namespace

// 0x4E1D30 (gangster vt+0xC4) over 0x6F97A0 (vt+0xC0): the vote. The leader and the target
// stand on one cell (line clear, range 0); a man "near" stands with them, a man "far" 30
// cells off (out of the 8 bands). Unarmed men (+0xC4 weapon not 1 / 2 / 3 / 9 / 10) do not
// vote. A class-29 target is tested at his +0xBC head's point (0x5DF4C0).
GOC_TEST(gapsquad_squad_majority_c4_4E1D30) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = ents(w);
    const std::size_t L = find_tag(w, 28, {});
    EXPECT(L != SIZE_MAX);
    if (L == SIZE_MAX) return;
    std::vector<std::size_t> used{L};
    const std::size_t T = find_tag(w, 26, used, false);   // an accountant: his own point
    used.push_back(T);
    std::vector<std::size_t> men;
    for (int k = 0; k < 3; ++k) {
        const std::size_t m = find_tag(w, 29, used, false);
        if (m == SIZE_MAX) break;
        used.push_back(m);
        men.push_back(m);
    }
    EXPECT(T != SIZE_MAX && men.size() == 3);
    if (T == SIZE_MAX || men.size() != 3) return;
    const int c = all[L].fine_col, r = all[L].fine_row;
    // A far cell: same row 30 cells along, or back if off the map.
    const int fc = c + 30 < static_cast<int>(w.grid()->fine_width()) ? c + 30 : c - 30;
    place(all[L], c, r);
    place(all[T], c, r);
    all[T].raw_tag = 26;
    all[L].squad.clear();
    for (std::size_t m : men) all[L].squad.push_back(static_cast<std::uint32_t>(m) + 1);
    const auto set = [&](std::size_t m, bool near, std::uint8_t weapon) {
        place(all[m], near ? c : fc, r);
        all[m].weapon = weapon;
    };
    // Re-pin (carry r6, 4b): the leader's own vt+0xC0 is the hit-table band of his weapon
    // (0x6F97A0 -> 0x5A80A0), not a flat 7 cells: he carries a pistol here.
    all[L].weapon = 9;
    const auto vote = [&] { return w.orders().debug_squad_strong_c4(L, T, w.entities()); };
    // Alone in reach: true (yes 1, no 0).
    set(men[0], false, 0);
    set(men[1], false, 0);
    set(men[2], false, 0);
    EXPECT(vote());   // three unarmed men far off: no votes
    // Two armed men out of reach: yes 1, no 2 -> false.
    set(men[0], false, 9);
    set(men[1], false, 3);
    EXPECT(!vote());
    // One armed far, one armed near: yes 2, no 1 -> true.
    set(men[1], true, 3);
    EXPECT(vote());
    // One armed far, one unarmed near: yes 1, no 1 -> false (no < yes is strict).
    set(men[1], true, 0);
    EXPECT(!vote());
    // Every man near and armed: true; the leader out of reach himself: false at once.
    set(men[0], true, 9);
    set(men[1], true, 1);
    set(men[2], true, 10);
    EXPECT(vote());
    place(all[L], fc, r);
    EXPECT(!vote());
    place(all[L], c, r);
    // A class-29 target is tested at his +0xBC head: the head 30 cells off fails the vote even
    // with the hood himself on the leader's cell.
    all[T].raw_tag = 29;
    const std::size_t H = find_tag(w, 31, used, false);
    if (H != SIZE_MAX) {
        all[T].head_index1 = static_cast<std::uint32_t>(H) + 1;
        place(all[H], fc, r);
        EXPECT(!vote());
        place(all[H], c, r);
        EXPECT(vote());
    }
    all[L].squad.clear();
    std::printf("  0x4E1D30: armed men vote by 0x6F97A0, no < yes; class 29 at his +0xBC\n");
}

// 0x4DA9D0 0x4DCC30: the held class-28 man whose holder fell is let go home - not
// arrested, his squad man's bit 0x80 cleared, his order a Return to base to 0x6E1350's spot,
// copied to the squad (vt+0xC8 0x4D7B90).
GOC_TEST(gapsquad_released_captive_returns_to_base_4DA9D0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = ents(w);
    auto& mv = w.movement();
    const std::size_t sus = find_tag(w, 28, {});
    EXPECT(sus != SIZE_MAX);
    if (sus == SIZE_MAX) return;
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 17)
            cop = i;
    const std::size_t mate = find_tag(w, 29, {sus}, false);
    EXPECT(cop != SIZE_MAX);
    EXPECT(mate != SIZE_MAX);
    if (cop == SIZE_MAX || mate == SIZE_MAX) return;
    all[cop].fine_col = all[sus].fine_col;
    all[cop].fine_row = all[sus].fine_row;
    bool parked = false;
    for (int dy = -1; dy <= 1 && !parked; ++dy)
        for (int dx = -1; dx <= 1 && !parked; ++dx)
            if ((dx || dy) && mv.walkable(all[cop].fine_col + dx, all[cop].fine_row + dy)) {
                all[sus].fine_col = static_cast<std::uint16_t>(all[cop].fine_col + dx);
                all[sus].fine_row = static_cast<std::uint16_t>(all[cop].fine_row + dy);
                parked = true;
            }
    EXPECT(parked);
    w.orders().clear(sus);
    w.orders().clear(cop);
    goc::core::Order a;
    a.kind = goc::core::OrderKind::ArrestEscort;
    a.target_index1 = static_cast<std::uint32_t>(sus) + 1;
    a.target_id = all[sus].id;
    w.orders().assign(cop, a);
    w.debug_run_ticks(2);
    EXPECT(all[sus].arrested);
    EXPECT_EQ(all[sus].escort_officer, static_cast<std::uint32_t>(cop) + 1);
    if (!all[sus].arrested) return;
    // His squad man, held with him (bit 0x80 by the arrest's crew hold). Round 9:
    // the release clears bit 0x80 on his +0x114 list (0x4DA9D0, this[69]), which is the
    // crew list (head_index1 back-link, same gang), not the live squad: the man
    // is put on it as well as on the squad (vt+0xC8's copy below reads the squad).
    all[sus].squad = {static_cast<std::uint32_t>(mate) + 1};
    all[mate].squad_leader1 = static_cast<std::uint32_t>(sus) + 1;
    all[mate].head_index1 = static_cast<std::uint32_t>(sus) + 1;
    all[mate].gang = all[sus].gang;
    all[mate].arrested = true;
    // The holder falls.
    all[cop].alive = false;
    // 0x6E1350 from where he stands now: the HQ spot, then each type-10 premises of his gang.
    const int g = all[sus].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto dist = [&](int col, int row) {
        const double dx = 96.0 * (col - all[sus].fine_col) + (48 - all[sus].sub_x);
        const double dy = 96.0 * (row - all[sus].fine_row) + (48 - all[sus].sub_y);
        return static_cast<int>(std::sqrt(dx * dx + dy * dy));
    };
    int bc = w.gangs()[static_cast<std::size_t>(g)].hq_col;
    int br = w.gangs()[static_cast<std::size_t>(g)].hq_row;
    int best = bc >= 0 ? dist(bc, br) : INT32_MAX;
    for (const auto& cell : w.grid()->cells()) {
        if (cell.master_col != 0xFFFF || cell.master_row != 0xFFFF) continue;
        if (!cell.premises || cell.premises->ill_type != 10 || cell.premises->owner_gang != g)
            continue;
        const int d = dist(cell.fine_col, cell.fine_row);
        if (d < best) {
            best = d;
            bc = cell.fine_col;
            br = cell.fine_row;
        }
    }
    w.debug_run_ticks(1);
    EXPECT(!all[sus].arrested);
    EXPECT_EQ(all[sus].escort_officer, 0u);
    EXPECT(!all[mate].arrested);
    const goc::core::OrderQueue* q = w.orders().queue(sus);
    const goc::core::Order* o = q ? q->current() : nullptr;
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == goc::core::OrderKind::ReturnToBase);
    EXPECT_EQ(static_cast<int>(o->dest_col), bc);
    EXPECT_EQ(static_cast<int>(o->dest_row), br);
    const goc::core::OrderQueue* mq = w.orders().queue(mate);
    // vt+0xC8's copy: current, or under the member's park (run_squad_member's wait-forever
    // Stop when he reaches his leader in the same person update).
    bool copied = false;
    if (mq && mq->current() && mq->current()->kind == goc::core::OrderKind::ReturnToBase)
        copied = true;
    if (mq)
        for (const goc::core::Order& p : mq->pending())
            if (p.kind == goc::core::OrderKind::ReturnToBase) copied = true;
    EXPECT(copied);
    std::printf("  holder gone: released, Return to base (%d,%d) for him and his man\n", bc,
                br);
}
