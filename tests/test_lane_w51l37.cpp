// L37 (street_movement). Pins for:
//   The armed target gate 0x70C6D0 and the own-man select arm of 0x708470
//   the routed leg's stop clamp (0x5D2740)
//   the rotate pivot: plain map-point pick, no click cue, pointer hidden in the glide
//   the guard hand D[11] on a Stand order (0x5C8F80 @0x5CA2A8-0x5CA2E2)
//   the grey strip faces 106 / 109 and the 106 press gate
//   the chip glyph is the carried-weapon glyph (0x68EA80 on +0xC4)
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "core/entity/person_class.h"
#include "core/orders/orders.h"
#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/armed_orders.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/target_gate.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/fast_forward_lock.h"
#include "game/ui/order_box.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "game/ui/watch_windows.h"
#include "game/ui/world_strip.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;

namespace {

using goc::assets::Rgba;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::PickArmed;
using goc::game::PickIdle;
using goc::game::PickMode;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

// Scene1, week 1, the street camera on the human HQ (test_lane_u10's StreetRig, trimmed).
struct Rig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets, rooftop, city_plan};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit Rig(const char* tag) : book(tag) {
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
            }
    }
    bool usable() const { return ok && book.assets.winicons_bank && hq_col >= 0; }
    // 0x5C6010 reads the compose's hit-rect list; the rig composes so it holds what the
    // view drew for the world and camera as they stand now.
    goc::game::FrameContext frame() {
        goc::game::FrameContext fc{fb, cam, 1, sel};
        street.build_pick(fc);
        return fc;
    }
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
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1) continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    void stand_outdoors(std::size_t i, int n) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    void map_point(std::size_t i, float& sx, float& sy) const {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.world_to_screen(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h), sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
    }
    // A plain press on man `who` (stand him on flat cell n, centre him, press his body).
    void world_press(float x, float y) {
        goc::game::ui::ChipState chip;
        goc::game::ui::BizPopupWindow popup{
            *book.ctx, *book.wq, book.cues,
            [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
            book.st.roster};
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = x;
        in.click_y = in.mouse_y = y;
        auto fc = frame();
        street.world_click(fc, in, chip, popup, false);
    }
    bool select(std::size_t who, int n) {
        stand_outdoors(who, n);
        look_at(who);
        float px = 0.0f, py = 0.0f;
        map_point(who, px, py);
        world_press(px, py - 20.0f);
        return street.street_selection() == who;
    }
    // F1 armed on the box (Kill, 413) with `actor` selected.
    bool arm_kill(std::size_t /*actor: street list*/, PickMode& pick) {
        goc::platform::InputFrame in;
        const goc::game::ui::OrderBox& b = street.order_box();
        in.clicked = true;
        in.click_x = in.mouse_x = static_cast<float>(b.x() + 15);
        in.click_y = in.mouse_y = static_cast<float>(b.y() + 4 + 11);
        auto fc = frame();
        street.box_press(fc, in, pick, book.cmd, book.cues);
        return goc::game::armed_mode_of(pick) == 0;
    }
    void armed_press(float x, float y, PickMode& pick, std::size_t /*actor*/, bool ctrl = false,
                     bool dbl = false) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.ctrl = ctrl;
        in.click_x = in.mouse_x = x;
        in.click_y = in.mouse_y = y;
        auto fc = frame();
        street.armed_click(fc, in, pick, 1.0f, book.cmd, book.cues, dbl);
    }
    std::size_t rival_hood() const {
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && e.gang >= 0 &&
                e.gang != book.human())
                return i;
        }
        return SIZE_MAX;
    }
};

bool w37_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> w37_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// ---- -----------------------------------------------------------------------------

GOC_TEST(w51_436_weapon_glyph_is_the_0x68EA80_table) {
    using namespace goc::game::ui;
    // 0x68EA80: person +0xC4 -> 1:25 2:26 3:24 4:28 9:27 10:23 11:29, default 32.
    EXPECT_EQ(weapon_glyph(1), 25);
    EXPECT_EQ(weapon_glyph(2), 26);
    EXPECT_EQ(weapon_glyph(3), 24);
    EXPECT_EQ(weapon_glyph(4), 28);
    EXPECT_EQ(weapon_glyph(9), 27);
    EXPECT_EQ(weapon_glyph(10), 23);
    EXPECT_EQ(weapon_glyph(11), 29);
    for (const int w : {0, 5, 6, 7, 8, 12, 255}) EXPECT_EQ(weapon_glyph(w), kGlyphNone);
    EXPECT_EQ(kGlyphNone, 32);
}

GOC_TEST(w51_436_chip_line_carries_his_gun_not_his_order) {
    Rig r("w37_436");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    std::string first, nick, sur;
    EXPECT(r.book.wq->person_triple(r.all()[hood], first, nick, sur));
    // Unarmed: no glyph at all, whatever his order.
    r.book.ent(hood).weapon = 0;
    r.street.clear_labels();
    r.street.show_label(hood);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    if (r.street.labels().empty()) return;
    EXPECT_EQ(r.street.labels()[0].line2, sur);
    // A pistol (9): glyph 27, then a tommy gun (3): glyph 24.
    r.book.ent(hood).weapon = 9;
    r.street.clear_labels();
    r.street.show_label(hood);
    EXPECT_EQ(r.street.labels()[0].line2, sur + ' ' + static_cast<char>(27));
    r.book.ent(hood).weapon = 3;
    r.street.clear_labels();
    r.street.show_label(hood);
    EXPECT_EQ(r.street.labels()[0].line2, sur + ' ' + static_cast<char>(24));
}

// ---- -----------------------------------------------------------------------------

GOC_TEST(w51_433_glide_hides_the_pointer) {
    using goc::game::ui::street_pointer_drawn;
    goc::core::Scheduler s;
    // 0x62D850: the whole pointer block sits under dword_80C3D8 (the cursor enable
    // the rotate press clears and the glide's arrival sets).
    EXPECT(street_pointer_drawn(true, s, false));
    EXPECT(!street_pointer_drawn(false, s, false));
    EXPECT(!street_pointer_drawn(false, s, true));
    EXPECT(goc::game::gliding(PickMode{goc::game::PickGlide{}}));
    EXPECT(!goc::game::gliding(PickMode{goc::game::PickRotate{}}));
}

GOC_TEST(w51_433_pivot_press_takes_the_ground_cell_and_plays_no_cue) {
    Rig r("w37_433");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(112, 92, fx, fy);
    r.cam.set_focus(fx, fy);
    PickMode pick = goc::game::PickRotate{};
    r.book.cues.rows.clear();
    // Scan for a press where the facade-aware pick and the plain ground inversion name
    // different 5x5 blocks (a press on a tall facade); fall back to the centre press.
    float px = 512.0f, py = 384.0f;
    for (float y = 200.0f; y < 600.0f; y += 8.0f)
        for (float x = 300.0f; x < 800.0f; x += 8.0f) {
            int pc = 0, pr = 0, gc = 0, gr = 0;
            auto fc = r.frame();
            if (!r.street.view->pick_cell(x, y, r.fb, r.cam, pc, pr)) continue;
            r.street.view->screen_to_fine(x, y, r.fb, r.cam, gc, gr);
            int b1c = 0, b1r = 0, b2c = 0, b2r = 0;
            goc::game::rotate_pivot_cell(pc, pr, b1c, b1r);
            goc::game::rotate_pivot_cell(gc, gr, b2c, b2r);
            (void)fc;
            if (b1c != b2c || b1r != b2r) {
                px = x;
                py = y;
                x = 1e9f;
                y = 1e9f;
            }
        }
    r.armed_press(px, py, pick, SIZE_MAX);
    EXPECT(std::holds_alternative<goc::game::PickGlide>(pick));
    EXPECT(r.book.cues.rows.empty());   // 0x709380 @0x70A0CB-0x70A1C9: no 0x739130
    if (!std::holds_alternative<goc::game::PickGlide>(pick)) return;
    int gc = 0, gr = 0, bc = 0, br = 0;
    r.street.view->screen_to_fine(px, py, r.fb, r.cam, gc, gr);
    goc::game::rotate_pivot_cell(gc, gr, bc, br);
    float tx = 0.0f, ty = 0.0f;
    IsoView::cell_centre_view(bc, br, tx, ty);
    const auto& g = std::get<goc::game::PickGlide>(pick);
    EXPECT_EQ(g.tx, static_cast<int>(tx) & ~3);
    EXPECT_EQ(g.ty, static_cast<int>(ty));
}

// ---- -----------------------------------------------------------------------------

GOC_TEST(w51_392_gate_reads_only_the_class_and_the_marks_0x70C6D0) {
    using goc::game::ArmedGate;
    using goc::game::armed_target_gate;
    Entity t;
    t.kind = EntityKind::Person;
    const int hg = 1;
    // Class 16 (a civilian): no mark -> the deny sample (0x6ABA30).
    EXPECT(armed_target_gate(t, 16, hg) == ArmedGate::Deny);
    t.case_witness_mark = static_cast<std::uint8_t>(hg + 1);   // 0x5DDC60
    EXPECT(armed_target_gate(t, 16, hg) == ArmedGate::Issue);
    t.case_witness_mark = 1;   // another gang's witness mark
    EXPECT(armed_target_gate(t, 16, hg) == ArmedGate::Deny);
    t.case_witness_mark = 0;
    t.tip_marks = static_cast<std::uint8_t>(1u << hg);   // 0x5A4720
    EXPECT(armed_target_gate(t, 16, hg) == ArmedGate::Issue);
    t.tip_marks = 1u << 3;
    EXPECT(armed_target_gate(t, 16, hg) == ArmedGate::Deny);
    t.tip_marks = 0;
    EXPECT(armed_target_gate(t, 16, -1) == ArmedGate::Deny);
    // 0x10..0x24 issue without any further test (officers, judge, D.A., walkers, spies).
    for (const int c : {17, 20, 21, 22, 24, 25, 35, 36, 29, 31})
        EXPECT(armed_target_gate(t, c, hg) == ArmedGate::Issue);
    // A rival hood whose identity the human does not know is still a target.
    t.gang = 2;
    t.identity_known_mask = 0;
    EXPECT(armed_target_gate(t, 29, hg) == ArmedGate::Issue);
    // Anything else: nothing happens (no beep, no disarm).
    for (const int c : {8, 12, 15, 37, 0})
        EXPECT(armed_target_gate(t, c, hg) == ArmedGate::Ignore);
}

GOC_TEST(w51_392_armed_press_on_own_man_selects_him_and_stays_armed_0x708470) {
    Rig r("w37_392a");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29), b = r.member(29, 1);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    EXPECT(r.select(a, 0));
    PickMode pick;
    EXPECT(r.arm_kill(a, pick));
    r.book.cues.rows.clear();
    r.stand_outdoors(b, 2);
    r.look_at(b);
    float px = 0.0f, py = 0.0f;
    r.map_point(b, px, py);
    r.armed_press(px, py - 20.0f, pick, a);
    // selected (the list emptied first), the mode kept, the box open, no order.
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    EXPECT(r.street.order_box().open());
    const auto list = r.street.street_selection_list();
    EXPECT_EQ(list.size(), std::size_t{1});
    if (!list.empty()) EXPECT_EQ(list[0], b);
    EXPECT(r.book.cues.rows.empty());
    // Ctrl keeps the list and toggles: a again -> {b, a}; a third press on a toggles him off.
    r.stand_outdoors(a, 3);
    r.look_at(a);
    r.map_point(a, px, py);
    r.armed_press(px, py - 20.0f, pick, a, true);
    EXPECT_EQ(r.street.street_selection_list().size(), std::size_t{2});
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
}

GOC_TEST(w51_392_armed_press_on_the_listed_man_does_not_skip_him_and_empty_is_silent) {
    Rig r("w37_392b");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29);
    if (a == SIZE_MAX) return;
    EXPECT(r.select(a, 0));
    PickMode pick;
    EXPECT(r.arm_kill(a, pick));
    r.book.cues.rows.clear();
    // The press on the listed man himself: no lead skip - he is selected (toggled off by
    // 0x70C0D0 after the list was emptied: it is re-added), the mode stays.
    float px = 0.0f, py = 0.0f;
    r.look_at(a);
    r.map_point(a, px, py);
    r.armed_press(px, py - 20.0f, pick, a);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    EXPECT(r.book.cues.rows.empty());
    // Nothing under the press: silent (0x708470), the pick unchanged.
    r.armed_press(6.0f, 700.0f, pick, a);
    EXPECT(r.book.cues.rows.empty());
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
}

GOC_TEST(w51_392_marked_civilian_is_a_target_unmarked_beeps_0x70C6D0) {
    Rig r("w37_392c");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29);
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive &&
            r.all()[i].raw_tag == 16 && r.all()[i].gang < 0) {
            civ = i;
            break;
        }
    if (a == SIZE_MAX || civ == SIZE_MAX) {
        std::puts("  [skip] no civilian in the scene");
        return;
    }
    EXPECT(r.select(a, 0));
    PickMode pick;
    EXPECT(r.arm_kill(a, pick));
    r.stand_outdoors(civ, 2);
    r.look_at(civ);
    float px = 0.0f, py = 0.0f;
    r.map_point(civ, px, py);
    r.book.cues.rows.clear();
    r.armed_press(px, py - 20.0f, pick, a, false, true);   // the double click issues
    // Unmarked: the deny sample, still armed.
    EXPECT(!r.book.cues.rows.empty() && r.book.cues.rows[0] == rev3::UiCue::Invalid);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    // Marked by the D.A. bribe for this gang: issues (Click) and disarms.
    r.book.ent(civ).case_witness_mark = static_cast<std::uint8_t>(r.book.human() + 1);
    r.book.cues.rows.clear();
    r.armed_press(px, py - 20.0f, pick, a, false, true);   // the double click issues
    EXPECT(!r.book.cues.rows.empty() && r.book.cues.rows[0] == rev3::UiCue::Click);
    EXPECT(std::holds_alternative<PickIdle>(pick));
}

// ---- -----------------------------------------------------------------------------

// Merge 195: 0x4C3DD0's idle arm gives every orderless class 28 / 31 man of the
// city a walk-home order and a 0x296 draw, so the world's draws and crowds differ from before and the
// one staged flee (the threat one row south) can now meet a blocked cell and take the walk-goal
// ending (0x5D2740), not the straight run's end this test pins (L2339 / L2345). The
// staging therefore tries the four sides the threat can stand on, each in a fresh world, and pins
// the one-update gap on the first side whose flee ends as the straight run.
namespace {
struct W434Run {
    bool straight = false;   // the flee never took the walk goal
    bool saw_gap = false;
    bool hand_after = false;
};

bool w434_attempt(int dc, int dr) {
    auto w = w37_scene1();
    EXPECT(w.has_value());
    if (!w) return true;
    wire_app_people_bank(*w);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t civ = SIZE_MAX, thr = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        if (civ == SIZE_MAX && w->orders().queue(i)) civ = i;
        else if (thr == SIZE_MAX) thr = i;
        if (civ != SIZE_MAX && thr != SIZE_MAX) break;
    }
    EXPECT(civ != SIZE_MAX && thr != SIZE_MAX);
    if (civ == SIZE_MAX || thr == SIZE_MAX) return true;
    auto& orders = const_cast<goc::core::OrderSystem&>(w->orders());
    auto* q = const_cast<goc::core::OrderQueue*>(orders.queue(civ));
    Order o;
    // GuardPosition (0x1E): always the hand.
    o.kind = OrderKind::GuardPosition;
    q->replace_current(o);
    EXPECT(goc::game::ui::guard_hand(*w, civ));
    // Stand (4) with a Stop on top: the hand; no bout, no gap.
    o.kind = OrderKind::Stand;
    q->replace_current(o);
    EXPECT(goc::game::ui::guard_hand(*w, civ));
    EXPECT(!orders.bout_covers_stop(civ));
    EXPECT(!orders.stand_hand_gap(civ));
    // Any other order kind has none.
    o.kind = OrderKind::GoTo;
    q->replace_current(o);
    EXPECT(!goc::game::ui::guard_hand(*w, civ));
    // The flee preempts the parked Stand (no hand while goal 5 runs) and, when it ends, the
    // stack is empty for one update (0x5DBF30 emptied it, 0x6F22D0 re-parks): no hand, then
    // the hand again.
    o.kind = OrderKind::Stand;
    q->replace_current(o);
    all[thr].fine_col = static_cast<std::uint16_t>(all[civ].fine_col + dc);
    all[thr].fine_row = static_cast<std::uint16_t>(all[civ].fine_row + dr);
    w->reanchor_systems();
    EXPECT(orders.start_flee(civ, thr, const_cast<goc::core::EntityStore&>(w->entities()),
                             w->movement()));
    EXPECT(!goc::game::ui::guard_hand(*w, civ));
    W434Run run;
    run.straight = true;
    for (int t = 0; t < 600; ++t) {
        w->debug_run_ticks(1);
        if (all[civ].flee_walk) run.straight = false;
        if (all[civ].flee_from1 != 0) continue;
        if (orders.stand_hand_gap(civ)) {
            run.saw_gap = true;
            EXPECT(!goc::game::ui::guard_hand(*w, civ));
        } else if (run.saw_gap) {
            run.hand_after = goc::game::ui::guard_hand(*w, civ);
            break;
        }
    }
    if (!run.straight) return false;   // the walk-goal ending: try the next side
    EXPECT(run.saw_gap);
    EXPECT(run.hand_after);
    return true;
}
}  // namespace

GOC_TEST(w51_434_guard_hand_on_a_stand_order_and_the_one_update_flee_gap) {
    if (!w37_install_present()) {
        std::puts("  (skipped: no install)");
        return;
    }
    static const int kSides[4][2] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}};
    bool pinned = false;
    for (const auto& sd : kSides)
        if (w434_attempt(sd[0], sd[1])) { pinned = true; break; }
    EXPECT(pinned);
}

// ---- -----------------------------------------------------------------------------

GOC_TEST(w51_435_grey_faces_read_the_fc_list_and_the_specialists) {
    if (!w37_install_present()) {
        std::puts("  (skipped: no install)");
        return;
    }
    auto w = w37_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    if (hg < 0) return;
    using goc::game::ui::strip_grey_face;
    const bool has_tabs = !goc::core::command_tabs(*w, hg, 1).empty();
    // With a lieutenant tab neither face is grey.
    if (has_tabs) {
        EXPECT(!strip_grey_face(*w, hg, 109));
        EXPECT(!strip_grey_face(*w, hg, 106));
    }
    // No local gang: nothing.
    EXPECT(!strip_grey_face(*w, -1, 106));
    EXPECT(!strip_grey_face(*w, hg, 100));
    // Take away every tab: 109 greys, and 106 with it unless a specialist exists.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (std::size_t i : goc::core::command_tabs(*w, hg, 64)) all[i].delisted = true, all[i].alive = false;
    EXPECT(goc::core::command_tabs(*w, hg, 1).empty());
    EXPECT(strip_grey_face(*w, hg, 109));
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[static_cast<std::size_t>(hg)]);
    const auto acc = gd.accountant_index1, att = gd.attorney_index1;
    gd.accountant_index1 = gd.attorney_index1 = 0;
    EXPECT(strip_grey_face(*w, hg, 106));
    gd.accountant_index1 = 5;
    EXPECT(!strip_grey_face(*w, hg, 106));
    EXPECT(strip_grey_face(*w, hg, 109));   // 109 does not look at the specialists
    gd.accountant_index1 = acc;
    gd.attorney_index1 = att;
}

GOC_TEST(parity17_tagged_characters_drag_scroll_and_release) {
    Rig r("tags17");
    if (!r.usable()) { goctest::skip("no install"); return; }
    for (int scale : {1, 2}) {
        goc::game::FrameContext fc{r.fb, r.cam, scale, r.sel};
        goc::game::ui::WatchWindows ww{r.book.world, r.book.assets, *r.book.wq, r.book.session->view};
        EXPECT(ww.open_tag_list(scale));
        auto& t = ww.tags;
        ww.draw_instance(fc, 0);
        const float dx = 50.0f * scale, dy = 10.0f * scale;
        EXPECT_EQ(ww.hit_instance(fc, 0, t.x + dx, t.y + dy), 11);
        EXPECT(ww.click_instance(fc, 0, t.x + dx, t.y + dy));
        EXPECT(ww.locked() && ww.wins.empty());
        goc::platform::InputFrame in;
        in.lmb_down = true;
        in.mouse_x = 40.0f + dx;
        in.mouse_y = 32.0f + dy;
        ww.track(in, fc);
        EXPECT(t.x == 40 && t.y == 32);
        in.lmb_down = false;
        in.left_released = true;
        in.release_x = 60.0f + dx;
        in.release_y = 44.0f + dy;
        ww.track(in, fc);
        EXPECT(t.x == 60 && t.y == 44 && !ww.locked());
        ww.draw_instance(fc, 0);
        EXPECT(t.x == 60 && t.y == 44);
        t.rows.resize(120, "A gangster");
        t.row_ent.resize(120, 0);
        EXPECT(ww.scroll_tags(fc, t.x + dx, t.y + dy, 0.8f));
        EXPECT(t.first == 3 && t.visible > 0 && t.visible < 120);
        EXPECT(t.y + (t.ch + 25) * scale <= r.fb.h);
        EXPECT(ww.click_instance(fc, 0, t.x + dx, t.y + dy));
        in.release_x = 9999;
        in.release_y = -50;
        ww.track(in, fc);
        EXPECT(t.x + (t.cw + 8) * scale <= r.fb.w && t.y == 0);
        EXPECT(ww.click_instance(fc, 0, t.x + 10 * scale, t.y + dy));
        EXPECT(!t.open && !ww.locked());
    }
}

GOC_TEST(w51_435_tag_list_opens_only_with_a_fc_entry) {
    Rig r("w37_435");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const int hg = r.book.human();
    goc::game::ui::WatchWindows ww{r.book.world, r.book.assets, *r.book.wq, r.book.session->view};
    const bool has_tabs = !goc::core::command_tabs(r.book.world, hg, 1).empty();
    if (!has_tabs) return;
    // 0x709380: gang +0x108 != 0 opens the list.
    EXPECT(ww.open_tag_list(1));
    ww.tags.open = false;
    for (std::size_t i : goc::core::command_tabs(r.book.world, hg, 64)) {
        r.book.ent(i).alive = false;
        r.book.ent(i).delisted = true;
    }
    EXPECT(!ww.open_tag_list(1));   // boss and hoods alive, no +0xFC entry: nothing opens
}

// ---- -------------------------------------------------------------------

GOC_TEST(w51_397_single_press_labels_a_rival_and_the_double_click_issues_0x708470) {
    Rig r("w37_397a");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29), rival = r.rival_hood();
    if (a == SIZE_MAX || rival == SIZE_MAX) return;
    EXPECT(r.select(a, 0));
    PickMode pick;
    EXPECT(r.arm_kill(a, pick));
    r.stand_outdoors(rival, 2);
    r.look_at(rival);
    float px = 0.0f, py = 0.0f;
    r.map_point(rival, px, py);
    r.book.cues.rows.clear();
    r.street.clear_labels();
    // the first press only labels him: no order, no sound, still armed.
    r.armed_press(px, py - 20.0f, pick, a);
    EXPECT(r.book.cues.rows.empty());
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    // the double-click latch issues and disarms (0x70C6D0 -> 0x70DA90(0)).
    r.armed_press(px, py - 20.0f, pick, a, false, true);
    EXPECT(!r.book.cues.rows.empty() && r.book.cues.rows[0] == rev3::UiCue::Click);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(!r.street.order_box().open());
}

GOC_TEST(w51_396_double_click_on_the_only_marked_man_watches_and_disarms_0x708470) {
    Rig r("w37_396a");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29);
    if (a == SIZE_MAX) return;
    std::size_t opened = SIZE_MAX;
    goc::game::ui::StreetHooks sh;
    sh.open_watch = [&](std::size_t e) { opened = e; };
    r.street.set_hooks(std::move(sh));
    // Press selects him (J) ... the latch then opens his window (M) and, he being the lone
    // marked man, empties the selection, closes the box and disarms.
    EXPECT(r.select(a, 0));
    PickMode pick;
    EXPECT(r.arm_kill(a, pick));
    r.look_at(a);
    float px = 0.0f, py = 0.0f;
    r.map_point(a, px, py);
    r.book.cues.rows.clear();
    r.armed_press(px, py - 20.0f, pick, a, true, true);   // Ctrl: keep the list, he toggles off
    // (toggled off by the Ctrl press: not marked any more -> the window only)
    EXPECT_EQ(opened, a);
    EXPECT(r.book.cues.rows.empty());   // no sound: 0x408BC0 is the swallow, not a cue
    opened = SIZE_MAX;
    r.armed_press(px, py - 20.0f, pick, a, false, true);   // no Ctrl: emptied, re-marked, lone
    EXPECT_EQ(opened, a);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(r.street.street_selection_list().empty());
    EXPECT(!r.street.order_box().open());
}

GOC_TEST(w51_396_label_press_opens_the_window_unarmed_and_issues_when_armed_0x708470_C3) {
    Rig r("w37_396b");
    if (!r.usable()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t a = r.member(29), rival = r.rival_hood();
    if (a == SIZE_MAX || rival == SIZE_MAX) return;
    std::size_t opened = SIZE_MAX;
    goc::game::ui::StreetHooks sh;
    sh.open_watch = [&](std::size_t e) { opened = e; };
    r.street.set_hooks(std::move(sh));
    r.stand_outdoors(rival, 2);
    r.look_at(rival);
    r.street.clear_labels();
    r.street.show_label(rival);
    auto fc = r.frame();
    r.street.draw(fc);   // paints the label and keeps its rect
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    if (r.street.labels().empty() || !r.street.labels()[0].painted) {
        std::puts("  [skip] label not painted");
        return;
    }
    const auto& l = r.street.labels()[0];
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = static_cast<float>(l.x + l.w / 2);
    in.click_y = in.mouse_y = static_cast<float>(l.y + l.h / 2);
    // Unarmed: a label press opens his window (mode -1 -> LABEL_43), no cue.
    PickMode pick = PickIdle{};
    r.book.cues.rows.clear();
    EXPECT(r.street.label_press(fc, in, pick, r.book.cmd, r.book.cues));
    EXPECT_EQ(opened, rival);
    EXPECT(r.book.cues.rows.empty());
    // A press outside every label is not a label press.
    in.click_x = 1.0f;
    in.click_y = 700.0f;
    EXPECT(!r.street.label_press(fc, in, pick, r.book.cmd, r.book.cues));
    // F1 armed with `a` selected: the rival (rank, another gang) is issued on, not watched.
    EXPECT(r.select(a, 0));
    r.stand_outdoors(rival, 2);
    r.look_at(rival);
    r.street.clear_labels();
    r.street.show_label(rival);
    auto fc2 = r.frame();
    r.street.draw(fc2);
    EXPECT(r.arm_kill(a, pick));
    opened = SIZE_MAX;
    const auto& l2 = r.street.labels()[0];
    in.click_x = static_cast<float>(l2.x + l2.w / 2);
    in.click_y = static_cast<float>(l2.y + l2.h / 2);
    r.book.cues.rows.clear();
    EXPECT(r.street.label_press(fc2, in, pick, r.book.cmd, r.book.cues));
    EXPECT_EQ(opened, SIZE_MAX);
    EXPECT(!r.book.cues.rows.empty() && r.book.cues.rows[0] == rev3::UiCue::Click);
    EXPECT(std::holds_alternative<PickIdle>(pick));
}

// ---- -----------------------------------------------------------------------------

// 0x5D2740: a stride that reaches or passes the goal's byte clamps onto it. A walker
// on an in-cell leg (stop byte 91) from sub 80 at speed 10's 20 px stride: the old step took
// him to sub 100 = the next cell; the clamp ends him on (c, r, 91).
GOC_TEST(w51_393_routed_leg_stop_clamps_across_the_cell_edge_0x5D2740) {
    if (!w37_install_present()) {
        std::puts("  (skipped: no install)");
        return;
    }
    auto w = w37_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& mv = w->movement();
    Entity cop;
    cop.id = 0xFFF0B393u;
    cop.kind = EntityKind::Person;
    cop.raw_tag = 17;
    cop.fine_col = 95;
    cop.fine_row = 51;
    cop.sub_x = 80;
    cop.sub_y = 48;
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    store.add(cop);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);
    EXPECT(mv.order_goto(pi, 95, 51));
    mv.set_dest_sub(pi, 91, 48);
    goc::core::Msvc1998Rng rng(9u);
    const auto& p = w->entities().all()[pi];
    bool left = false;
    for (int t = 0; t < 12; ++t) {
        mv.tick(store, rng, 10);
        if (p.fine_col != 95 || p.fine_row != 51) left = true;
    }
    std::printf("  walker at (%u,%u,%d,%d), left the cell %d\n", p.fine_col, p.fine_row, p.sub_x,
                p.sub_y, left ? 1 : 0);
    EXPECT(!left);
    EXPECT(p.fine_col == 95 && p.fine_row == 51 && p.sub_x == 91);
    mv.cancel_goto(pi);
}

GOC_TEST(ext_tag_list_specialists_then_ordered_heads_68C450) {
    Rig r("ext_tags");
    if (!r.usable()) { std::puts("  SKIP: no scene"); return; }
    auto& w = r.book.world;
    const int h = r.book.human();
    const auto tabs = goc::core::command_tabs(w, h);
    EXPECT(h >= 0 && !tabs.empty());
    if (h < 0 || tabs.empty()) return;
    const auto& gang = w.gangs()[static_cast<std::size_t>(h)];
    const auto a = gang.accountant_index1, b = gang.attorney_index1;
    const auto lt = static_cast<std::uint32_t>(tabs.front() + 1);
    const auto boss = w.designated_boss_index1(static_cast<std::size_t>(h));
    EXPECT(a && b && boss);
    if (!a || !b || !boss) return;
    Order o;
    o.kind = OrderKind::Stand;
    for (const auto id : {boss, lt, b, a}) w.orders().assign(id - 1, o);
    goc::game::ui::WatchWindows ww{w, r.book.assets, *r.book.wq, r.book.session->view};
    EXPECT(ww.open_tag_list(1));
    const auto& ids = ww.tags.row_ent;
    EXPECT(ids.size() >= 3);
    if (ids.size() < 3) return;
    EXPECT_EQ(ids[0], a);
    EXPECT_EQ(ids[1], b);
    EXPECT_EQ(ids[2], lt);
    EXPECT(std::find(ids.begin(), ids.end(), boss) == ids.end());
    ww.tags.mode = 0;
    ww.populate_tags();
    EXPECT(ids.size() >= 6);
    if (ids.size() < 6) return;
    EXPECT(ids[0] == a && ids[1] == a && ids[2] == b && ids[3] == b);
    EXPECT(ids[4] == lt && ids[5] == lt);
    // Two +0x1C0 appends in reverse store order. +0x114 is independent.
    auto& people = w.entities_mutable().all_mutable();
    std::vector<std::size_t> heads;
    for (std::size_t i = 0; i < people.size() && heads.size() < 2; ++i)
        if (people[i].gang == h && people[i].raw_tag == 29 && people[i].alive &&
            !people[i].delisted && !people[i].detached) heads.push_back(i);
    EXPECT_EQ(heads.size(), 2u);
    if (heads.size() < 2) return;
    for (auto i : {heads[1], heads[0]}) {
        people[i].raw_tag = 28;
        people[i].type_index = 28;
        people[i].crew_leader_index1 = lt;
        people[i].head_index1 = 0;
        w.remake_person(i, 28);
        w.orders().assign(i, o);
    }
    ww.tags.mode = 1;
    ww.populate_tags();
    const auto first = std::find(ids.begin(), ids.end(), heads[1] + 1);
    const auto second = std::find(ids.begin(), ids.end(), heads[0] + 1);
    EXPECT(second != ids.end() && first < second);
}
