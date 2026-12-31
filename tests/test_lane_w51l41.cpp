// L41 (street_movement-9 / street_movement-10): (ReturnToBase target, scatter gate,
// guard, no unarm), (the civilian errand's code / Stop machine, 0x5D2740), (the
// compose's pick list, 0x5CC720 / 0x5C6010 / 0x5C6080). See
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

using goc::assets::Rgba;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::CivilianDirector;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::MovementSystem;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

// ---- fixture (as W51L40's ArrivalFixture: a block town, one civilian, scripted draws).
struct CountRng : goc::core::IRng {
    goc::core::Msvc1998Rng inner;
    std::uint64_t draws = 0;
    bool armed = false;
    std::deque<std::uint32_t> script;
    std::uint64_t used = 0;
    explicit CountRng(std::uint32_t seed) : inner(seed) {}
    std::uint32_t next_u32() override {
        ++draws;
        if (armed && !script.empty()) {
            const std::uint32_t v = script.front();
            script.pop_front();
            ++used;
            return v;
        }
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

CityGrid town(std::uint32_t bw, std::uint32_t bh) {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            const int mx = c.fine_col % 5, my = c.fine_row % 5;
            const bool vx = mx == 0 || mx == 4, hy = my == 0 || my == 4;
            if (vx && hy) c.shape = static_cast<std::uint8_t>(mx == 4 ? (my == 0 ? 4 : 7) : (my == 0 ? 5 : 6));
            else if (vx) c.shape = static_cast<std::uint8_t>(mx == 4 ? 0 : 1);
            else if (hy) c.shape = static_cast<std::uint8_t>(my == 4 ? 2 : 3);
            else c.shape = 60;
            c.attr = c.shape == 60 ? 0 : 3;
            c.levels = {1};
            c.level_lifts = {0};
            c.land_value = 0;
            cells.push_back(c);
        }
    }
    return CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
}

Cell* put(CityGrid& g, int x, int y, std::uint8_t type) {
    Cell* c = g.at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    c->type = type;
    c->shape = 0xFF;
    c->attr = 0;
    c->word_0c = 0;
    return c;
}

struct ErrandFixture {
    CityGrid g = town(8, 8);
    MovementSystem mv;
    EntityStore es;
    CivilianDirector cd;
    goc::core::Msvc1998Rng mrng{77};
    CountRng drng{5};
    ErrandFixture() {
        put(g, 11, 16, 3)->order_flags = 0x40;
        put(g, 21, 26, 3);
        put(g, 31, 16, 3);
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.id = 0;
        e.fine_col = 11;
        e.fine_row = 16;
        e.sub_x = 48;
        e.sub_y = 48;
        es.add(e);
        mv.set_grid(&g);
        mv.bind(es);
        cd.bind(es, g, mv);
    }
    void step() {
        mv.tick(es, mrng, 1);
        cd.tick(es, mv, nullptr, drng, 1);
    }
    bool start_walk() {
        for (int t = 0; t < 40 && cd.walking_count() == 0; ++t) step();
        return cd.walking_count() == 1;
    }
    // Run until the walk's end tick (the director draws), return true when it did.
    bool run_to_arrival() {
        for (int t = 0; t < 6000; ++t) {
            mv.tick(es, mrng, 1);
            const std::uint64_t before = drng.draws;
            cd.tick(es, mv, nullptr, drng, 1);
            if (drng.draws != before) return true;
        }
        return false;
    }
};

}  // namespace

// 1c.1 (0x5D2740 @0x5D285A-@0x5D286E): rand(0x285) & 7 == 0 sets code 2 and the update
// ENDS (goto LABEL_905: no gate, no vt+0x80). The next update runs case 2 (1d): rand(0x286) % 32
// + 16 as the Stop goal's count, code 0, then vt+0x80's rand(0x296); the Stop counts down and pops
// on the first update at frame 0 with count <= 0; the update after that rolls the errand.
GOC_TEST(w51l41_430_one_in_eight_ends_the_update_then_stands_0x5D2740) {
    ErrandFixture f;
    f.drng.armed = false;
    EXPECT(f.start_walk());
    f.drng.script = {8};
    f.drng.armed = true;
    EXPECT(f.run_to_arrival());
    EXPECT_EQ(f.drng.used, 1ull);   // rand(0x285) only
    auto p = f.cd.probe(0);
    EXPECT_EQ(static_cast<int>(p.code), 2);
    EXPECT_EQ(p.stop, -1);
    EXPECT(!p.walking);
    // The next update: the Stop goal's count and the vt+0x80 draw.
    f.drng.script = {5, 7};
    f.step();
    EXPECT_EQ(f.drng.used, 3ull);
    p = f.cd.probe(0);
    EXPECT_EQ(static_cast<int>(p.code), 0);
    EXPECT_EQ(p.stop, 5 % 32 + 16);
    // Counts down by the speed, pops at 0 (that update ends), the next one rolls the errand.
    int ticks = 0;
    while (f.cd.probe(0).stop >= 0 && ticks < 200) {
        f.step();
        ++ticks;
    }
    EXPECT(ticks >= 21 && ticks <= 23);   // 21 -> 0 over 21 updates, the pop on the next
    EXPECT_EQ(f.cd.walking_count(), 0u);
    f.step();
    EXPECT_EQ(f.cd.walking_count(), 1u);   // the errand, with no rest between
}

// 0x5D2740: a passed gate issues the entry walk with code 2.
// The first empty-stack update after entry rolls 0x286 and installs Stop.
GOC_TEST(w51l41_430_gate_pass_enters_then_stands_next_update_0x5D2740) {
    ErrandFixture f;
    EXPECT(f.start_walk());
    f.drng.script = {1, 0, 9};   // rand(0x285) & 7 != 0; the gate's start side; rand(0x296)
    f.drng.armed = true;
    EXPECT(f.run_to_arrival());
    EXPECT_EQ(f.drng.used, 3ull);
    auto p = f.cd.probe(0);
    EXPECT_EQ(static_cast<int>(p.code), 2);
    EXPECT_EQ(p.stop, -1);
    f.drng.script = {3, 3};
    EXPECT(f.mv.goto_active(0));
    EXPECT(f.run_to_arrival());
    EXPECT(!f.mv.goto_active(0));
    EXPECT_EQ(f.drng.used, 5ull);
    p = f.cd.probe(0);
    EXPECT_EQ(static_cast<int>(p.code), 0);
    EXPECT_EQ(p.stop, 3 % 32 + 16);
}

// 1i: a replenished civilian has code 0 and no Stop goal - his first update runs the
// errand, with no 16 + rand % 32 rest and no draw at the spawn beyond the placement's.
GOC_TEST(w51l41_430_replenished_civilian_errands_on_the_first_update) {
    ErrandFixture f;
    for (int t = 0; t < 40; ++t) f.step();   // the stock civilian is out and about
    const std::size_t before = f.cd.civilian_count();
    // Merge 55 (lane/w51l065): the replenish counts the live civilians + priests and takes
    // the vt+0xC init (0x5D1FB0); a no-op init leaves the director's building pick as the placement.
    int alive = 0;
    for (const auto& e : f.es.all())
        if (e.alive && ((e.kind == goc::core::EntityKind::Person && e.raw_tag == 16) ||
                        (e.kind == goc::core::EntityKind::Building && e.raw_tag == 24)))
            ++alive;
    f.cd.weekly_replenish(f.es, f.mv, f.drng, alive + 1, [](goc::core::Entity&) {});
    if (f.cd.civilian_count() == before) {
        std::puts("  [skip] the fixture city placed no new civilian");
        return;
    }
    const auto p = f.cd.probe(f.cd.civilian_count() - 1);
    EXPECT_EQ(static_cast<int>(p.code), 0);
    EXPECT_EQ(p.stop, -1);
    f.step();
    const auto q = f.cd.probe(f.cd.civilian_count() - 1);
    EXPECT(q.walking || q.stop >= 0 || q.code != 0);   // the errand ran: he is walking
    EXPECT(q.walking);
}

// GOCS v163: the code round-trips through a save.
GOC_TEST(savestate_w51l41_430_civ_code_round_trip) {
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(scene, std::ios::binary);
    if (!f) { std::puts("  (skipped: no install)"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    EXPECT(w.load(secs));
    for (int i = 0; i < 400; ++i) w.debug_run_ticks(1);
    const std::size_t n = w.civilians().civilian_count();
    std::vector<CivilianDirector::CivProbe> before;
    int nonzero = 0;
    for (std::size_t k = 0; k < n; ++k) {
        before.push_back(w.civilians().probe(k));
        if (before.back().code != 0) ++nonzero;
    }
    EXPECT(nonzero > 0);
    const std::string path = goctest::temp_fixture("goc_savestate_w51l41_430");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World w2;
    EXPECT(w2.load(secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", path));
    EXPECT_EQ(w2.civilians().civilian_count(), n);
    for (std::size_t k = 0; k < n && k < w2.civilians().civilian_count(); ++k) {
        const auto a = before[k], b = w2.civilians().probe(k);
        EXPECT_EQ(static_cast<int>(a.code), static_cast<int>(b.code));
        EXPECT_EQ(a.stop, b.stop);
        EXPECT_EQ(a.walking, b.walking);
    }
    EXPECT_EQ(goc::core::current_save_version(), 309u);   // merge 55: W51L41 v163, W51L29 v165, W51L46 v166, W51L30 v167, W51L47 v169, W51L51 v175, W51POLICE v181, W51L21B v184, W51L504 v186, W51SNITCH v187, W51L368 v189 (header), W51L28B v190, PR5CHIEF v191, PR4LASTWEEK v192, v193, GENCITYFBI v196, W51L500+GAPTRAFFIC v202; gapcity v204; people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    std::filesystem::remove(path);
}

// ---- on Scene1: the ReturnToBase target, the class gate, no unarm.
namespace {
std::optional<World> l41_scene1() {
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

std::size_t l41_ai_man(World& w, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != tag) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (!w.orders().queue(i)) continue;
        return i;
    }
    return SIZE_MAX;
}
}  // namespace

// 1a / 6: the exec reads the order's +0x14 (not the slot's anchor) and an idle walk home
// never calls SetWeapon (0x6F9970 is 0x4E0AB0's).
GOC_TEST(w51l41_428_return_to_base_reads_the_orders_target_and_keeps_the_gun) {
    auto w = l41_scene1();
    if (!w) { std::puts("  (skipped: no install)"); return; }
    const std::size_t m = l41_ai_man(*w, 28);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    all[m].weapon = 9;
    // A walkable street cell a few cells from him that is not his home.
    int tc = -1, tr = -1;
    for (int r = 4; r <= 8 && tc < 0; ++r)
        for (int dy = -r; dy <= r && tc < 0; ++dy)
            for (int dx = -r; dx <= r && tc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int c = all[m].fine_col + dx, rr = all[m].fine_row + dy;
                if (c > 0 && rr > 0 && w->movement().walkable(c, rr)) {
                    tc = c;
                    tr = rr;
                }
            }
    EXPECT(tc >= 0);
    if (tc < 0) return;
    Order o;
    o.kind = OrderKind::ReturnToBase;
    o.dest_col = static_cast<std::uint16_t>(tc);
    o.dest_row = static_cast<std::uint16_t>(tr);
    w->orders().assign(m, o);
    w->debug_tick_orders();
    const Order* cur = w->orders().queue(m)->current();
    EXPECT(cur != nullptr);
    if (!cur) return;
    EXPECT_EQ(static_cast<int>(cur->dest_col), tc);   // the order's target is kept
    EXPECT_EQ(static_cast<int>(cur->dest_row), tr);
    const auto probe = w->movement().walk_probe(m);
    EXPECT(probe.has_agent && probe.directed);
    EXPECT_EQ(probe.dest_col, tc);                    // and he walks to it, not to the anchor
    EXPECT_EQ(probe.dest_row, tr);
    EXPECT_EQ(static_cast<int>(w->entities().all()[m].weapon), 9);   // the gun stays
}

// 3: the scatter reads the class, not raw tags 26-28: a watched class-31 head scatters,
// and the phase is 1 afterwards.
GOC_TEST(w51l41_428_watched_class31_head_scatters_and_phase_is_one) {
    auto w = l41_scene1();
    if (!w) { std::puts("  (skipped: no install)"); return; }
    std::size_t m = SIZE_MAX;
    {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 31) continue;
            if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w->gangs().size()) continue;
            if (w->gangs()[static_cast<std::size_t>(e.gang)].human) continue;
            if (!w->orders().queue(i)) continue;
            m = i;
            break;
        }
    }
    if (m == SIZE_MAX) { std::puts("  [skip] no AI class-31 head with a queue in Scene1"); return; }
    EXPECT(w->set_watch_scatter(m, true));
    const int hc = w->entities().all()[m].fine_col, hr = w->entities().all()[m].fine_row;
    Order o;
    o.kind = OrderKind::ReturnToBase;
    o.dest_col = static_cast<std::uint16_t>(hc);
    o.dest_row = static_cast<std::uint16_t>(hr);
    w->orders().assign(m, o);
    w->debug_tick_orders();
    const Order* cur = w->orders().queue(m)->current();
    EXPECT(cur != nullptr);
    if (!cur) return;
    EXPECT_EQ(static_cast<int>(cur->phase()), 1);
    EXPECT(cur->dest_col != hc || cur->dest_row != hr);
}

// ---- the compose's pick list.
namespace {
struct PickRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets, rooftop, city_plan};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit PickRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        if (!ok) return;
        street.view = book.session->view.get();
        for (const goc::core::GangDef& g : book.world.gangs())
            if (g.human && g.hq_col >= 0) {
                hq_col = g.hq_col;
                hq_row = g.hq_row;
                int sx = 0, sy = 0;
                IsoView::cell_to_iso(g.hq_col, g.hq_row, sx, sy);
                cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
            }
    }
    goc::game::FrameContext frame() { return {fb, cam, 1, sel}; }
    const std::vector<Entity>& all() const { return book.world.entities().all(); }
    std::size_t member(int tag, std::size_t skip = 0) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == tag &&
                skip-- == 0)
                return i;
        }
        return SIZE_MAX;
    }
    bool flat_cell(int n, int& col, int& row) const {
        const CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const Cell* cell = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1) continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    void stand(std::size_t i, int n, int sub_x, int sub_y) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = static_cast<std::int8_t>(sub_x);
        e.sub_y = static_cast<std::int8_t>(sub_y);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
    }
    std::vector<std::size_t> hits_of(std::size_t ent) const {
        std::vector<std::size_t> idx;
        if (ent >= all().size()) return idx;
        const auto& list = street.pick_list();
        for (std::size_t k = 0; k < list.size(); ++k)
            if (list[k].ent == &all()[ent]) idx.push_back(k);
        return idx;
    }
};
bool no_install(const PickRig& r) {
    if (r.ok && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}
}  // namespace

// 0x5CC720 f.440-f.454 / 0x5C6010: one rect per drawn layer, in the frame, a man's layers
// consecutive, and the lookup returns the first listed rect holding the point.
GOC_TEST(w51l41_432_one_rect_per_layer_front_first_first_hit_wins) {
    PickRig r("w51l41_432_a");
    if (no_install(r)) return;
    const std::size_t a = r.member(29), b = r.member(29, 1);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    r.stand(a, 0, 48, 30);
    r.stand(b, 0, 48, 60);
    r.look_at(a);
    auto fc = r.frame();
    r.street.build_pick(fc);
    const auto ha = r.hits_of(a), hb = r.hits_of(b);
    EXPECT(!ha.empty());
    EXPECT(!hb.empty());
    if (ha.empty() || hb.empty()) return;
    for (const auto k : ha) {
        const auto& h = r.street.pick_list()[k];
        EXPECT(h.w > 0 && h.h > 0 && h.x >= 0 && h.y >= 0 && h.x + h.w <= r.fb.w &&
               h.y + h.h <= r.fb.h);
    }
    // Consecutive layers per man.
    EXPECT_EQ(ha.back() - ha.front() + 1, ha.size());
    EXPECT_EQ(hb.back() - hb.front() + 1, hb.size());
    // A vehicle can now be the frontmost rectangle. Find visible person
    // pixels independently, including shared edges and overlapping layers.
    const auto& list = r.street.pick_list();
    const auto check_pixel = [&](int x, int y) {
        for (const auto& h : list) {
            if (x < h.x || y < h.y || x >= h.x + h.w || y >= h.y + h.h) continue;
            if (!h.ent || h.ent->kind != goc::core::EntityKind::Person) return false;
            const auto who = r.street.person_at(fc, static_cast<float>(x), static_cast<float>(y));
            EXPECT(who < r.all().size() && &r.all()[who] == h.ent);
            return true;
        }
        EXPECT(r.street.person_at(fc, static_cast<float>(x), static_cast<float>(y)) == SIZE_MAX);
        return false;
    };
    bool visible = false;
    for (const auto& h : list) {
        if (!h.ent || h.ent->kind != goc::core::EntityKind::Person) continue;
        visible |= check_pixel(h.x, h.y);
        visible |= check_pixel(h.x + h.w - 1, h.y + h.h - 1);
        check_pixel(h.x + h.w, h.y);
        check_pixel(h.x, h.y + h.h);
    }
    EXPECT(visible);
}

// 0x5CC720 f.187-f.190: a dead man (and one in custody) appends nothing.
GOC_TEST(w51l41_432_dead_and_custody_men_have_no_rect) {
    PickRig r("w51l41_432_b");
    if (no_install(r)) return;
    const std::size_t a = r.member(29);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    r.stand(a, 0, 48, 48);
    r.look_at(a);
    auto fc = r.frame();
    r.street.build_pick(fc);
    EXPECT(!r.hits_of(a).empty());
    r.book.ent(a).alive = false;
    r.street.build_pick(fc);
    EXPECT(r.hits_of(a).empty());
    r.book.ent(a).alive = true;
    r.book.ent(a).custody = true;
    r.street.build_pick(fc);
    EXPECT(r.hits_of(a).empty());
}

// 0x5C6080 / 0x70DC10: a man is collected when ANY ONE of his layer rects lies wholly inside the
// box (strict on the top / right / bottom edges), and he is listed once.
GOC_TEST(w51l41_432_drag_box_takes_a_man_with_one_layer_inside) {
    PickRig r("w51l41_432_c");
    if (no_install(r)) return;
    const std::size_t a = r.member(29);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    r.stand(a, 0, 48, 48);
    r.look_at(a);
    auto fc = r.frame();
    r.street.build_pick(fc);
    const auto ha = r.hits_of(a);
    EXPECT(!ha.empty());
    if (ha.empty()) return;
    // The smallest of his layer rects, boxed tightly: it fits where the whole body does not.
    std::size_t best = ha.front();
    for (const auto k : ha) {
        const auto& h = r.street.pick_list()[k];
        const auto& bh = r.street.pick_list()[best];
        if (h.w * h.h < bh.w * bh.h) best = k;
    }
    const auto h = r.street.pick_list()[best];
    int ux0 = 0, uy0 = 0, ux1 = 0, uy1 = 0;
    EXPECT(r.street.person_box(fc, a, ux0, uy0, ux1, uy1));
    const bool one_layer_only = (h.x + h.w < ux1) || (h.y + h.h < uy1) || h.x > ux0 || h.y > uy0;
    if (!one_layer_only) { std::puts("  [skip] a single-layer body here"); return; }
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster);
    const goc::game::ActionFrame none;
    goc::platform::InputFrame in;
    const float fx = static_cast<float>(h.x - 1), fy = static_cast<float>(h.y - 1);
    const float tx = static_cast<float>(h.x + h.w + 1), ty = static_cast<float>(h.y + h.h + 1);
    in.clicked = true;
    in.click_x = in.mouse_x = fx;
    in.click_y = in.mouse_y = fy;
    in.lmb_down = true;
    r.street.world_click(fc, in, chip, popup, false);
    r.street.label_input(fc, none, in, false, 1.0 / 60.0);
    in.clicked = false;
    in.mouse_x = tx;
    in.mouse_y = ty;
    r.street.label_input(fc, none, in, false, 1.0 / 60.0);
    in.lmb_down = false;
    r.street.label_input(fc, none, in, false, 1.0 / 60.0);
    int n = 0;
    for (const auto& l : r.street.labels())
        if (l.ent == a) ++n;
    EXPECT_EQ(n, 1);
}
