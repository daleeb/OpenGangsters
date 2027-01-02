// The street selection list, the Order
// Box's re-layout restore, the Ground pages' planes
// Set Up's core leftovers ((1) / (4)) and the user's
// play report (Recruit on the own HQ). "U16".
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <variant>
#include <vector>

#include "core/economy/lot_churn.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/frame_context.h"
#include "game/pick_mode.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/order_box.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::PickArmed;
using goc::game::PickIdle;
using goc::game::PickMode;
using goc::game::SetupSites;
using goc::game::ui::OrderBox;
using goc::present::Camera;
using goc::present::Framebuffer;

// Scene1, week 1, the street camera near the human HQ (the StreetRig).
struct StreetRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets,
                                       rooftop, city_plan};
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup{
        *book.ctx, *book.wq, book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
        book.st.roster};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit StreetRig(const char* tag) : book(tag) {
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
    // 0x5C6010 reads the compose's hit-rect list - the rig composes (build_pick) so
    // the list holds what the view drew for the world and camera as they stand now.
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
        const CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const Cell* cell =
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
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h), sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
    }
    // A press on man `who`'s body (he must be drawn), with or without Ctrl.
    bool press_man(std::size_t who, bool ctrl) {
        float px = 0.0f, py = 0.0f;
        map_point(who, px, py);
        py -= 20.0f;
        goc::platform::InputFrame in;
        in.clicked = true;
        in.ctrl = ctrl;
        in.click_x = in.mouse_x = px;
        in.click_y = in.mouse_y = py;
        auto fc = frame();
        street.world_click(fc, in, chip, popup, false);
        return street.person_at(fc, px, py) == who;
    }
    bool in_list(std::size_t who) const {
        const auto l = street.street_selection_list();
        return std::find(l.begin(), l.end(), who) != l.end();
    }
    bool is_marked(std::size_t who) const {
        const auto l = street.street_marked();
        return std::find(l.begin(), l.end(), who) != l.end();
    }
};

bool skip(const StreetRig& r) {
    if (r.ok && r.book.assets.winicons_bank && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

// Two of the human's men standing outdoors side by side, centred.
bool two_men(StreetRig& r, std::size_t& a, std::size_t& b) {
    a = r.member(29);
    b = r.member(29, 1);
    if (a == SIZE_MAX || b == SIZE_MAX) return false;
    r.stand_outdoors(a, 0);
    r.stand_outdoors(b, 1);
    r.look_at(a);
    return true;
}

}  // namespace

// ---- -------------------------------------------------------------

// 0x708470: a plain press empties the list and selects the man; with
// Ctrl (byte_8FCC2D / byte_8FCCAD) the list is kept and 0x70C0D0(p, 0)
// toggles him in or out.
GOC_TEST(u16_ctrl_press_adds_and_toggles_men_in_the_street_list) {
    StreetRig r("u16_ctrl");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    EXPECT(r.in_list(a) && r.is_marked(a));
    EXPECT(r.press_man(b, true));   // Ctrl: added
    EXPECT(r.in_list(a) && r.in_list(b));
    EXPECT_EQ(r.street.street_selection_list().size(), std::size_t{2});
    EXPECT(r.press_man(a, true));   // Ctrl on a marked man: out
    EXPECT(!r.in_list(a) && r.in_list(b));
    EXPECT(r.press_man(a, false));  // plain: the list is just him
    EXPECT(r.in_list(a) && !r.in_list(b));
    EXPECT(r.street.order_box().open());
}

// 0x70DC10: the drag box's release toggles each of your men inside
// into the list and opens the Order Box at the mouse; without Ctrl the old
// selection goes first.
GOC_TEST(u16_drag_box_selects_every_man_inside_and_opens_the_box) {
    StreetRig r("u16_drag");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    const std::size_t c = r.member(28);
    if (c != SIZE_MAX) {   // a stale selection the drag must drop
        r.stand_outdoors(c, 6);
        if (r.press_man(c, false)) EXPECT(r.in_list(c));
    }
    auto fc = r.frame();
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    EXPECT(r.street.person_box(fc, a, ax0, ay0, ax1, ay1));
    EXPECT(r.street.person_box(fc, b, bx0, by0, bx1, by1));
    const float x0 = static_cast<float>(std::min(ax0, bx0) - 6);
    const float y0 = static_cast<float>(std::min(ay0, by0) - 6);
    const float x1 = static_cast<float>(std::max(ax1, bx1) + 6);
    const float y1 = static_cast<float>(std::max(ay1, by1) + 6);
    // The press at the box's corner (no person there): world_click anchors it.
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = x0;
    in.click_y = in.mouse_y = y0;
    in.lmb_down = true;
    EXPECT(r.street.person_at(fc, x0, y0) == SIZE_MAX);
    r.street.world_click(fc, in, r.chip, r.popup, false);
    in.clicked = false;
    in.mouse_x = x1;
    in.mouse_y = y1;
    r.street.box_track(fc, in, false);
    EXPECT(r.street.box_live());
    in.lmb_down = false;
    r.street.box_track(fc, in, false);
    EXPECT(r.in_list(a) && r.is_marked(a));
    EXPECT(r.in_list(b) && r.is_marked(b));
    // The stale man is dropped unless he stands wholly inside the box.
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    const bool c_inside = c != SIZE_MAX && r.street.person_box(fc, c, cx0, cy0, cx1, cy1) &&
                          static_cast<float>(cx0) >= x0 && static_cast<float>(cx1) < x1 &&
                          static_cast<float>(cy0) > y0 && static_cast<float>(cy1) < y1;
    if (c != SIZE_MAX && !c_inside) EXPECT(!r.in_list(c));
    EXPECT(r.street.order_box().open());
}

// The issue walks (0x70C780 / 0x70D2F0 / 0x70D680) hand the list to 0x6DA370, then each mark
// is cleared and the list kept. 417 Flee = the stop (0x70D680): kind 0, 2 | 0x10 | 0x100, the
// place (-1, -1). (teamsched round 8): both men under one head are one group
// (0x6DA6D0): their own orders are gone, the new leader holds the stop copy (0x80) with its place
// snapped from (-1, -1) and the other man is his squad. Was: each man's orders dropped.
GOC_TEST(u16_box_flee_stops_every_selected_man_and_keeps_the_list) {
    StreetRig r("u16_flee");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    const std::size_t head = r.member(28);
    EXPECT(head != SIZE_MAX);
    if (head == SIZE_MAX) return;
    r.book.ent(a).head_index1 = static_cast<std::uint32_t>(head) + 1;
    r.book.ent(b).head_index1 = static_cast<std::uint32_t>(head) + 1;
    EXPECT(r.press_man(a, false));
    EXPECT(r.press_man(b, true));
    for (const std::size_t m : {a, b}) {
        Order go;
        go.kind = OrderKind::GoTo;
        go.dest_col = r.all()[m].fine_col;
        go.dest_row = static_cast<std::uint16_t>(r.all()[m].fine_row + 3);
        r.book.world.orders().clear(m);
        r.book.world.orders().assign(m, go);
    }
    PickMode pick;
    const OrderBox& box = r.street.order_box();
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = static_cast<float>(box.x() + 15);
    in.click_y = in.mouse_y = static_cast<float>(box.y() + 4 + 22 * 4 + 11);   // 417
    auto fc = r.frame();
    EXPECT(r.street.box_press(fc, in, pick, r.book.cmd, r.book.cues));
    const std::size_t lo = std::min(a, b), hi = std::max(a, b);
    if (!r.book.world.planning()) {
        const goc::core::OrderQueue* hq = r.book.world.orders().queue(hi);
        EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::GoTo &&
               (hq->current()->flags & goc::core::kOrderCopy80) != 0 &&
               (hq->current()->flags & goc::core::kOrderNoDistract) != 0);
        EXPECT_EQ(r.all()[lo].squad_leader1, static_cast<std::uint32_t>(hi) + 1);
        const goc::core::OrderQueue* lq = r.book.world.orders().queue(lo);
        EXPECT(!lq || !lq->has_current() ||
               lq->current()->dest_row != static_cast<std::uint16_t>(r.all()[lo].fine_row + 3));
    }
    EXPECT(r.street.street_marked().empty());
    EXPECT_EQ(r.street.street_selection_list().size(), std::size_t{2});
    EXPECT(!box.open());
}

// The armed Go to (mode 3) hands the list to 0x6DA370 (0x70D2F0).
// (teamsched round 8): the two men under one head are one group - the new leader takes the
// order copy (0x80) and the other man is his squad - and a pool hood with no head (+0xBC == 0)
// gets nothing. During the planning halt every listed man books it (the recode's plan routing).
GOC_TEST(u16_armed_go_to_reaches_every_man_in_the_list) {
    StreetRig r("u16_goto");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    const std::size_t head = r.member(28);
    const std::size_t c = r.member(29, 2);
    EXPECT(head != SIZE_MAX && c != SIZE_MAX);
    if (head == SIZE_MAX || c == SIZE_MAX) return;
    r.book.ent(a).head_index1 = static_cast<std::uint32_t>(head) + 1;
    r.book.ent(b).head_index1 = static_cast<std::uint32_t>(head) + 1;
    r.book.ent(c).head_index1 = 0;
    r.stand_outdoors(c, 2);
    EXPECT(r.press_man(a, false));
    EXPECT(r.press_man(b, true));
    EXPECT(r.press_man(c, true));
    for (const std::size_t m : {a, b, c}) r.book.world.orders().clear(m);
    PickMode pick = PickArmed{3};
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = 6.0f;
    in.click_y = in.mouse_y = 400.0f;
    auto fc = r.frame();
    r.street.armed_click(fc, in, pick, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    if (r.book.world.planning()) {
        for (const std::size_t m : {a, b, c})
            EXPECT(r.book.world.week_plan(static_cast<std::size_t>(r.book.human()))
                       .count_for(static_cast<std::uint32_t>(m) + 1) > 0);
    } else {
        const std::size_t lo = std::min(a, b), hi = std::max(a, b);
        const goc::core::OrderQueue* hq = r.book.world.orders().queue(hi);
        EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::GoTo &&
               (hq->current()->flags & goc::core::kOrderCopy80) != 0);
        EXPECT_EQ(r.all()[lo].squad_leader1, static_cast<std::uint32_t>(hi) + 1);
        const goc::core::OrderQueue* cq = r.book.world.orders().queue(c);
        EXPECT(!cq || !cq->has_current());
    }
    EXPECT(r.street.street_marked().empty());
}

// ---- GitHub #20: the mark on a street order -----------------------------------

namespace {

// A rival lieutenant on the next street cell, in view, and the Kill / Assault / Tail / Go To of
// `mode` given to hood `a` by the real press. Returns the man who carries the order (SIZE_MAX none).
std::size_t gh20_street_order(StreetRig& r, int mode, std::size_t& target) {
    const std::size_t a = r.member(29);
    const std::size_t head = r.member(28);   // 0x6DA370: a hood with no head gets no order
    target = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size() && target == SIZE_MAX; ++i) {
        const Entity& e = r.all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 28 && e.gang >= 0 && e.gang < 4 &&
            e.gang != r.book.human())
            target = i;
    }
    EXPECT(a != SIZE_MAX && head != SIZE_MAX && target != SIZE_MAX);
    if (a == SIZE_MAX || head == SIZE_MAX || target == SIZE_MAX) return SIZE_MAX;
    if (r.book.world.planning()) r.book.world.begin_working_week();
    r.book.ent(a).head_index1 = static_cast<std::uint32_t>(head) + 1;
    for (std::size_t i = 0; i < r.all().size(); ++i) {   // nobody else of theirs, no police
        Entity& e = r.book.ent(i);
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag >= 17 && e.raw_tag <= 31) {
            e.fine_col = e.fine_row = 5;
            r.book.world.orders().clear(i);
        }
    }
    r.stand_outdoors(a, 0);
    r.stand_outdoors(target, 1);
    r.book.ent(a).weapon = r.book.ent(target).weapon = 9;
    r.book.ent(head).weapon = 9;   // a Kill asks for his head's gun
    r.look_at(target);
    r.street.debug_select(a);
    PickMode pick = PickArmed{mode};
    auto fc = r.frame();
    goc::platform::InputFrame in;
    in.clicked = true;
    if (mode == 3) {
        in.click_x = 6.0f;
        in.click_y = 400.0f;
    } else {
        r.map_point(target, in.click_x, in.click_y);
        in.click_y -= 20.0f;   // his body
    }
    in.mouse_x = in.click_x;
    in.mouse_y = in.click_y;
    r.street.armed_click(fc, in, pick, 1.0f, r.book.cmd, r.book.cues, mode != 3);
    EXPECT(std::holds_alternative<PickIdle>(pick));   // issued
    constexpr OrderKind kinds[4] = {OrderKind::KillPerson, OrderKind::AssaultPerson,
                                    OrderKind::TailPerson, OrderKind::GoTo};
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        if (r.all()[i].kind != EntityKind::Person || r.all()[i].gang != r.book.human()) continue;
        const goc::core::OrderQueue* q = r.book.world.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == kinds[mode] &&
            (q->current()->flags & goc::core::kOrderCopy80) != 0)
            return i;
    }
    return SIZE_MAX;
}

}  // namespace

// 0x70C780 @0x70CA65 (Kill), 0x70CB40 @0x70CE24 (Assault), 0x70CF00 @0x70D21F (Tail) and 0x70D2F0
// @0x70D5B0 (Go To) set bit 1 of the order; 0x6DA6D0 @0x6DBA9E copies it into the man's order +0xC.
GOC_TEST(gh20_every_street_order_is_marked_aggressive) {
    for (int mode = 0; mode < 4; ++mode) {
        StreetRig r("gh20_mark");
        if (skip(r)) return;
        std::size_t target = SIZE_MAX;
        const std::size_t man = gh20_street_order(r, mode, target);
        EXPECT(man != SIZE_MAX);
        if (man == SIZE_MAX) continue;
        const Order& o = *r.book.world.orders().queue(man)->current();
        EXPECT((o.flags & goc::core::kOrderAggressive) != 0);
        if (mode != 3) EXPECT_EQ(o.target_index1, static_cast<std::uint32_t>(target) + 1);
    }
}

// The report itself: one man sent by a street Kill, one armed target who fires back. 0x4CA9D0 case 4:
// an order of kind 26 counts 1, its mark takes 1, his wits (+0x80 > 0x20) take 1 more, and the byte
// under zero is cut to 3: 1 man + 1 + 3 - 1 target = 4, not under 3, so a man with no grudge stands
// (0x4C8520). Unmarked it was 1 and he ran (0x4CB790).
GOC_TEST(gh20_a_street_killer_stands_when_his_target_fires_back) {
    StreetRig r("gh20_stand");
    if (skip(r)) return;
    std::size_t target = SIZE_MAX;
    const std::size_t man = gh20_street_order(r, 0, target);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    goc::core::World& w = r.book.world;
    for (std::size_t i = 0; i < r.all().size(); ++i)   // his own crew stays away
        if (i != man && r.all()[i].kind == EntityKind::Person && r.all()[i].gang == r.book.human())
            r.book.ent(i).fine_col = r.book.ent(i).fine_row = 5;
    r.stand_outdoors(man, 0);
    Entity& e = r.book.ent(man);
    const std::size_t rival = static_cast<std::size_t>(r.all()[target].gang);
    e.weapon = 9;
    e.intelligence = 64;   // the lowest of a shipped hood type
    e.attitude_hostility[rival] = e.attitude_fear[rival] = 0;
    Order back;
    back.kind = OrderKind::Shoot;
    back.target_index1 = static_cast<std::uint32_t>(man) + 1;
    back.target_id = e.id;
    w.orders().set_order(target, back);
    for (std::size_t i = 0; i < r.all().size(); ++i)   // the cell index reads the new places
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive && r.all()[i].raw_tag == 16) {
            w.debug_street_look_ring(i);
            break;
        }
    const auto before = w.street_look_stats();
    w.person_message(man, target, 4);
    EXPECT_EQ(w.street_look_stats().event4, before.event4 + 1);
    EXPECT_EQ(w.street_look_stats().flees, before.flees);
    EXPECT_EQ(r.all()[man].flee_from1, 0u);
    // He stands on the spot with the Kill at hand, which is his Shoot goal already: 0x6F7360 leaves
    // him in it (vt+0xB4), so no new fight is counted here. gh20_the_odds_... counts those.
    const goc::core::OrderQueue* q = w.orders().queue(man);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::KillPerson &&
           q->current()->target_index1 == static_cast<std::uint32_t>(target) + 1);
}

// ---- the 0x707460 / 0x7073D0 pair -------------------------------

// The Rooftop replaces the street window (0x707B80: this[13] = 1); the new one
// restores the box and the armed mode while the list is not empty.
GOC_TEST(u16_view_swap_restores_the_box_and_the_armed_mode) {
    StreetRig r("u16_swap");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    const OrderBox& box = r.street.order_box();
    EXPECT(box.open());
    const int bx = box.x(), by = box.y();
    PickMode pick = PickArmed{2};
    goc::platform::InputFrame in;
    in.mouse_x = 300.0f;
    in.mouse_y = 300.0f;
    auto fc = r.frame();
    r.street.view_swap(fc, in, pick);   // still the street: nothing
    EXPECT_EQ(goc::game::armed_mode_of(pick), 2);
    r.rooftop.open(*r.book.world.grid(), 96 * r.hq_col, 96 * r.hq_row, r.fb.w, r.fb.h, 1, false);
    r.street.view_swap(fc, in, pick);   // 0x707460 + the window's death
    EXPECT(!box.open());
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(r.street.labels().empty());
    r.rooftop.close();
    r.street.view_swap(fc, in, pick);   // 0x7073D0
    EXPECT(box.open());
    EXPECT_EQ(box.x(), bx);
    EXPECT_EQ(box.y(), by);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 2);
    // An empty list: the new window keeps its ctor state (closed, -1).
    r.street.esc_block();
    pick = PickArmed{1};
    r.rooftop.open(*r.book.world.grid(), 96 * r.hq_col, 96 * r.hq_row, r.fb.w, r.fb.h, 1, false);
    r.street.view_swap(fc, in, pick);
    r.rooftop.close();
    r.street.view_swap(fc, in, pick);
    EXPECT(!box.open());
    EXPECT(std::holds_alternative<PickIdle>(pick));
}

// ---- the Ground pages' planes (0x5AB500) -------------------------------

namespace {

const Cell* master_of(const CityGrid& g, int x, int y) {
    const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = g.at(c->master_col, c->master_row);
    return c;
}

bool inner(const Cell& m) {
    const int cx = m.fine_col % 5, cy = m.fine_row % 5;
    return cx >= 1 && cx <= 3 && cy >= 1 && cy <= 3;
}

SetupSites planes(rev3::BookRig& b) {
    return goc::game::build_setup_sites(*b.world.grid(), b.world.entities().all(), b.human(),
                                        &b.world.movement().walk_quad_rows());
}

}  // namespace

// Go To +0x18C: walkable ground only (0x609060), never a building; Ambush
// +0x15C: every type 1..10 building of a block's inner 3x3 and no ground.
GOC_TEST(u16_go_to_lights_walkable_ground_and_ambush_every_building) {
    rev3::BookRig b("u16_goto_plane");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const CityGrid& g = *b.world.grid();
    const SetupSites s = planes(b);
    const auto& quads = b.world.movement().walk_quad_rows();
    int go = 0, amb = 0, bad_go = 0, bad_amb = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
            const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            const Cell* m = master_of(g, x, y);
            const bool walk = c && c->type == 0 && (c->attr & 1u) && c->shape != 54 &&
                              c->shape < quads.size() && quads[c->shape] != 0;
            const bool bld = m && m->type >= 1 && m->type <= 10 && inner(*m);
            go += s.go_to.test(x, y) ? 1 : 0;
            amb += s.ambush.test(x, y) ? 1 : 0;
            bad_go += s.go_to.test(x, y) != walk ? 1 : 0;
            bad_amb += s.ambush.test(x, y) != bld ? 1 : 0;
        }
    std::printf("  go to %d cells, ambush %d cells\n", go, amb);
    EXPECT(go > 0);
    EXPECT(amb > 0);
    EXPECT_EQ(bad_go, 0);
    EXPECT_EQ(bad_amb, 0);
    // Through the book's armed pick: a building cell is off Go To's plane.
    EXPECT(goc::game::ground_page_plane(s, 0x00) == &s.go_to);
    EXPECT(goc::game::ground_page_plane(s, 0x0F) == nullptr);   // Recruit: U11.1
}

// Adjust Protection +0x34C: protected by the human (racket), not held, order
// flag 8 clear. Patrol +0x16C: every building of a block holding a held or
// protected one. Explore +0x9C: types 1..9 the human does not know.
GOC_TEST(u16_adjust_patrol_explore_planes_follow_0x5AB500) {
    rev3::BookRig b("u16_adj_plane");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    const int h = b.human();
    // A plain business master in an inner 3x3 that nobody holds, far from the
    // human: protect it for the human.
    Cell* biz = nullptr;
    for (int y = 0; y < static_cast<int>(g.fine_height()) && !biz; ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()) && !biz; ++x) {
            Cell* c = g.at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (c && c->type == 3 && c->master_col == 0xFFFF && inner(*c) && c->runner_gang < 0 &&
                c->runner_entity == 0 && !c->premises && c->racket_gang < 0)
                biz = c;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    SetupSites s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));
    const bool patrol_before = s.patrol.test(biz->fine_col, biz->fine_row);
    biz->racket_gang = static_cast<std::int8_t>(h);
    s = planes(b);
    EXPECT(s.adjust.test(biz->fine_col, biz->fine_row));
    EXPECT(s.patrol.test(biz->fine_col, biz->fine_row));   // its block now passes
    std::printf("  patrol before the racket: %d\n", patrol_before ? 1 : 0);
    biz->order_flags = static_cast<std::uint8_t>(biz->order_flags | 8u);
    s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));   // vt+0x88 & 8
    biz->order_flags = static_cast<std::uint8_t>(biz->order_flags & ~8u);
    biz->runner_gang = static_cast<std::int8_t>(h);   // held: vt+0x5C
    s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));
    // Explore: unknown types 1..9 light, known ones and type 10 do not.
    int bad = 0, lit = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
            const Cell* m = master_of(g, x, y);
            const bool want = m && inner(*m) && m->type >= 1 && m->type <= 9 && !m->known_to(h);
            lit += s.explore.test(x, y) ? 1 : 0;
            bad += s.explore.test(x, y) != want ? 1 : 0;
        }
    EXPECT(lit > 0);
    EXPECT_EQ(bad, 0);
    // The HQ (held, known) is on neither the Explore nor the Adjust plane.
    for (const goc::core::GangDef& gd : b.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            EXPECT(!s.explore.test(gd.hq_col, gd.hq_row));
            EXPECT(!s.adjust.test(gd.hq_col, gd.hq_row));
            EXPECT(s.patrol.test(gd.hq_col, gd.hq_row) ||
                   master_of(g, gd.hq_col, gd.hq_row)->type > 10);
        }
}

// ---- ------------------------------------------------------------------

// (4) 0x5AB25E-0x5AB271: the Business strip's Buy item is covered exactly when
// the +0xFC mask is empty (its list count is that arm's own).
GOC_TEST(u16_buy_item_cover_follows_the_buy_mask) {
    SetupSites s;
    s.buy.reset(10, 10);
    // S37: 0x5AB220 @0x5AB34F covers Guard when +0x1AC is empty; give it content so
    // this checks only the Buy mask.
    s.guard.reset(10, 10);
    s.guard.set(1, 1);
    goc::game::StripCover c = goc::game::strip_cover_of(s);
    EXPECT(c.buy_covered);
    EXPECT(goc::game::strip_item_covered(c, 0, goc::game::kStripItemBuy));
    s.buy.set(3, 4);
    c = goc::game::strip_cover_of(s);
    EXPECT(!c.buy_covered);
    EXPECT(!goc::game::strip_item_covered(c, 0, goc::game::kStripItemBuy));
    EXPECT(!goc::game::strip_item_covered(c, 1, goc::game::kStripItemBuy));   // other strips
}

// (1) 0x557AF0's raze keeps the owner, whose install (0x525710 case 0x1E ->
// 0x5256E0) sets the known bit: the held Lots are known to their holder.
GOC_TEST(u16_shut_down_lots_are_known_to_their_holder) {
    rev3::BookRig b("u16_raze");
    if (!b.load() || !b.world.econ_state()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    const int h = b.human();
    std::size_t ci = SIZE_MAX;
    for (std::size_t i = 0; i < g.cells().size() && ci == SIZE_MAX; ++i) {
        const Cell& c = g.cells()[i];
        if (c.type == 3 && c.master_col == 0xFFFF && !c.premises) ci = i;
    }
    EXPECT(ci != SIZE_MAX);
    if (ci == SIZE_MAX) return;
    const std::uint16_t col = g.cells()[ci].fine_col, row = g.cells()[ci].fine_row;
    g.cells_mutable()[ci].runner_gang = static_cast<std::int8_t>(h);
    EXPECT(goc::core::demolish_for_shutdown(
        g, const_cast<goc::data::EconState&>(*b.world.econ_state()), ci, h));
    const Cell* lot = g.at(col, row);
    EXPECT(lot && lot->type == 1);
    EXPECT(lot && lot->runner_gang == h);
    EXPECT(lot && lot->known_to(h));
}

// ---- The play report: Recruit on the own HQ ---------------------------------------

// Retail's Recruit planes (0x5AB500 @0x5AE4D2 / 0x5AE6C7 / 0x5AE8B9) are built
// from building kinds (type 3 of kind 57 / 91 / 124 or the Exchange for hoods;
// 0 / 67; 70 or the Courthouse) with no ownership test. The human HQ's cells
// (the front converted to Builders / Trade Union / Tattoo / Perfume and the
// type-2 Office) carry none of them, so no class lights or takes the HQ.
GOC_TEST(u16_recruit_never_lights_or_takes_the_own_hq) {
    rev3::BookRig b("u16_hq_recruit");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const CityGrid& g = *b.world.grid();
    const int h = b.human();
    int hbx = -1, hby = -1;
    for (const goc::core::GangDef& gd : b.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            hbx = gd.hq_col / 5;
            hby = gd.hq_row / 5;
        }
    EXPECT(hbx >= 0);
    int hq_cells = 0;
    for (int y = 5 * hby; hby >= 0 && y < 5 * hby + 5; ++y)
        for (int x = 5 * hbx; x < 5 * hbx + 5; ++x) {
            const Cell* m = master_of(g, x, y);
            if (!m) continue;
            const bool hq = m->runner_gang == h ||
                            (m->premises && m->premises->owner_gang == h &&
                             m->premises->ill_type == 10);
            if (!hq) continue;
            ++hq_cells;
            for (const int cls : {29, 26, 27})
                EXPECT(!goc::game::pick_cell_ok(g, x, y, h, OrderKind::Recruit, cls));
        }
    std::printf("  human HQ cells tested: %d\n", hq_cells);
    EXPECT(hq_cells > 0);
}
