// (user bug, 2026-11-12): the street view's person name labels.
// Retail keeps a LIST of labels on the street view (view +0x1D0 vector, one
// 16-byte record per labelled person) that only its triggers fill and that
// the 4000 ms deadline view +0x174 empties (0x709380 L119); the draw 0x70E160
// paints exactly that list. The recode painted one over every live member of
// the player's gang on every frame. "Street person labels".
#include "game/world_queries.h"
#include "game/ui/legend_windows.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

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

namespace {

using goc::assets::Rgba;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

// Scene1 at the start of week 1 with the street camera where the session
// parks it: on the human gang's HQ (app.cpp park_camera_at_hq).
struct LabelRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets,
                                       rooftop, city_plan};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit LabelRig(const char* tag) : book(tag) {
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
                cam.set_focus(static_cast<float>(sx + 48),
                              static_cast<float>(sy + 16));
            }
    }
    // 0x5C6010 reads the compose's hit-rect list - the rig composes (build_pick) so
    // the list holds what the view drew for the world and camera as they stand now.
    goc::game::FrameContext frame() {
        goc::game::FrameContext fc{fb, cam, 1, sel};
        street.build_pick(fc);
        return fc;
    }
    const std::vector<Entity>& all() const {
        return book.world.entities().all();
    }
    // The world render alone: what the street pass paints under any label.
    Framebuffer world_only() {
        Framebuffer ref;
        ref.w = fb.w;
        ref.h = fb.h;
        ref.px.assign(fb.px.size(), Rgba{0, 0, 0, 255});
        street.view->set_anim_time(book.world.sim_ticks());
        street.view->render(ref, cam);
        return ref;
    }
    // The human gang's live roster members whose cell projects into the
    // frame (the people the always-on pass labelled).
    int members_in_frame() const {
        const int h = book.human();
        int n = 0;
        for (const Entity& e : all()) {
            if (!e.alive || e.gang != h) continue;
            if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
            int sx = 0, sy = 0;
            IsoView::cell_to_iso(e.fine_col, e.fine_row, sx, sy);
            float px = 0.0f, py = 0.0f;
            cam.world_to_screen(static_cast<float>(sx), static_cast<float>(sy),
                                static_cast<float>(fb.w),
                                static_cast<float>(fb.h), px, py);
            if (px > 100 && px < fb.w - 100 && py > 100 && py < fb.h - 100) ++n;
        }
        return n;
    }
    // The first live human-gang person with `tag` (SIZE_MAX none).
    std::size_t member(int tag, std::size_t skip = 0) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == h &&
                e.raw_tag == tag && (tag != 28 || e.type_index == 31) && skip-- == 0)
                return i;   // A tag-28 member is a class-31 lieutenant (type 28 = a +0x1BC manager)
        }
        return SIZE_MAX;
    }
    // The n-th flat, single-level cell scanning outward from the HQ: open
    // ground, where the view draws a walker.
    bool flat_cell(int n, int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r)
                        continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1)
                        continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    // The nearest multi-level cell to the HQ: inside a building, where the
    // view draws no walker.
    bool built_cell(int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 0; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(rr));
                    if (!cell || cell->levels.size() <= 1) continue;
                    col = c;
                    row = rr;
                    return true;
                }
        return false;
    }
    // Stand entity `i` in the middle of the n-th flat cell.
    void stand_outdoors(std::size_t i, int n) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    // Retail's map point for a person (0x7380D0: x = wx + wy,
    // y = (wy - wx) / 2 - 48 against the scroll; the compose runs one row
    // above it, 0x5C5400 step 3), through this camera.
    void map_point(std::size_t i, float& sx, float& sy) const {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h),
                            sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy),
                      static_cast<float>((wy - wx) / 2 - 49));
    }
    bool labelled(std::size_t i) const {
        for (const auto& l : street.labels())
            if (l.ent == i) return true;
        return false;
    }
};

int differing(const Framebuffer& a, const Framebuffer& b) {
    int n = 0;
    for (std::size_t i = 0; i < a.px.size() && i < b.px.size(); ++i) {
        const Rgba& p = a.px[i];
        const Rgba& q = b.px[i];
        if (p.r != q.r || p.g != q.g || p.b != q.b) ++n;
    }
    return n;
}

bool skip(const LabelRig& r) {
    if (r.ok && r.book.assets.ui_font && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

}  // namespace

// The report: "when I start the week it starts showing my HQ ... my HQ shows
// big name plates". Nothing clicked, nothing selected, the pointer nowhere:
// the street pass paints the world and nothing else (the label list +0x1D0
// is empty until a trigger fills it; 0x70E160 returns on an empty list).
GOC_TEST(u1_no_person_label_at_week_start_over_the_hq) {
    LabelRig r("u1_weekstart");
    if (skip(r)) return;
    // The men are there (inside the HQ, undrawn) - the old pass labelled them.
    EXPECT(r.members_in_frame() > 0);
    const Framebuffer ref = r.world_only();
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT_EQ(differing(r.fb, ref), 0);
    EXPECT(r.street.labels().empty());
}

// The deadline: every trigger arms 4000 ms (view +0x174) and the update
// drops the whole list once it has passed (0x709380).
GOC_TEST(u1_labels_expire_together_after_4s) {
    LabelRig r("u1_expire");
    if (skip(r)) return;
    const std::size_t hood = r.member(29), lt = r.member(28);
    EXPECT(hood != SIZE_MAX && lt != SIZE_MAX);
    if (hood == SIZE_MAX || lt == SIZE_MAX) return;
    r.street.show_label(hood);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    r.street.tick_labels(3.0);
    // A later trigger re-arms the one deadline for both.
    r.street.show_label(lt);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    r.street.tick_labels(3.9);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    const Framebuffer ref = r.world_only();
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT(differing(r.fb, ref) > 0);   // the labels are on the frame
    r.street.tick_labels(0.2);
    EXPECT(r.street.labels().empty());
    r.street.draw(fc);
    EXPECT_EQ(differing(r.fb, ref), 0);
}

// The draw 0x70E160: left = x - (w >> 1), top = y - h - 40 from the
// person's map point (0x7380D0); the list is kept sorted by top.
GOC_TEST(u1_label_sits_40px_over_the_map_point) {
    LabelRig r("u1_place");
    if (skip(r)) return;
    const std::size_t a = r.member(29), b = r.member(28);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    r.stand_outdoors(a, 0);
    r.stand_outdoors(b, 3);
    r.look_at(a);
    // Pushed lower-on-screen first: the draw sorts by top.
    const bool a_lower = [&] {
        float ax = 0, ay = 0, bx = 0, by = 0;
        r.map_point(a, ax, ay);
        r.map_point(b, bx, by);
        return ay > by;
    }();
    r.street.show_label(a_lower ? a : b);
    r.street.show_label(a_lower ? b : a);
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    if (r.street.labels().size() != 2) return;
    EXPECT(r.street.labels()[0].y <= r.street.labels()[1].y);
    for (const auto& l : r.street.labels()) {
        float sx = 0.0f, sy = 0.0f;
        r.map_point(l.ent, sx, sy);
        EXPECT(l.w > 6 && l.h > 6);
        EXPECT_EQ(l.x, static_cast<int>(sx) - (l.w >> 1));
        EXPECT_EQ(l.y, static_cast<int>(sy) - l.h - 40);
    }
    // The chip is on the frame where the record says (its rule, palette 213).
    r.street.clear_labels();
    r.street.show_label(a);
    r.street.draw(fc);
    const auto& l0 = r.street.labels()[0];
    const Rgba rule = (*r.book.assets.pal)[213];
    const Rgba& edge =
        r.fb.px[static_cast<std::size_t>(l0.y) * r.fb.w + l0.x];
    EXPECT(edge.r == rule.r && edge.g == rule.g && edge.b == rule.b);
}

// T1 (0x708470): a press on a DRAWN person empties the list and
// labels him - anyone, not only the player's men - and the cell under him
// is not picked.
GOC_TEST(u1_press_on_a_drawn_person_labels_him) {
    LabelRig r("u1_press");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    // Someone who is not ours.
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive &&
            r.all()[i].gang != r.book.human() && !r.all()[i].aboard &&
            !r.all()[i].custody && r.all()[i].raw_tag != 21 &&
            r.all()[i].raw_tag != 22) {
            other = i;
            break;
        }
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    r.stand_outdoors(hood, 0);
    r.stand_outdoors(other, 4);
    r.look_at(hood);
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster);
    auto fc = r.frame();
    goc::platform::InputFrame in;
    float sx = 0.0f, sy = 0.0f;
    r.map_point(hood, sx, sy);
    in.clicked = true;
    in.click_x = sx;
    in.click_y = sy - 20.0f;   // his body, over the map point
    EXPECT_EQ(r.street.person_at(fc, in.click_x, in.click_y), hood);
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(hood));
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    EXPECT(!chip.active);     // the cell was not picked
    EXPECT(!r.sel.active);
    // A press on another person replaces it (empties the list).
    r.map_point(other, sx, sy);
    in.click_x = sx;
    in.click_y = sy - 20.0f;
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(other));
    // A press on open ground leaves the list to its deadline and goes to
    // the cell as before.
    in.click_x = sx + 300.0f;
    in.click_y = sy + 150.0f;
    EXPECT_EQ(r.street.person_at(fc, in.click_x, in.click_y), SIZE_MAX);
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT(r.labelled(other));
}

// A man the view does not draw has no hit-rect (0x5C6010 walks the compose's
// own list): the HQ's occupants are not pickable through its walls.
GOC_TEST(u1_a_man_indoors_is_not_pickable) {
    LabelRig r("u1_indoors");
    if (skip(r)) return;
    auto fc = r.frame();
    int indoors = 0;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.alive ||
            e.gang != r.book.human())
            continue;
        const goc::core::Cell* c = r.book.world.grid()->at(e.fine_col, e.fine_row);
        if (!c || c->levels.size() <= 1) continue;
        ++indoors;
        float sx = 0.0f, sy = 0.0f;
        r.map_point(i, sx, sy);
        int x0, y0, x1, y1;
        EXPECT(!r.street.person_box(fc, i, x0, y0, x1, y1));
        EXPECT(!r.street.person_click(fc, sx, sy - 20.0f) || !r.labelled(i));
    }
    EXPECT(indoors > 0);
    // Esc empties the list (0x709380).
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    r.street.show_label(hood);
    goc::platform::InputFrame in;
    in.escape = true;
    r.street.label_input(fc, goc::game::ActionFrame::route(in), in, false,
                         1.0 / 60.0);
    EXPECT(r.street.labels().empty());
}

// 0x70E340: line 1 is the forename (vt+0x70), line 2 the surname
// (vt+0x74) - for anyone, no rank word, no nickname; "%s %c" with the
// activity glyph only on the local gang's 28 / 29 / 31.
GOC_TEST(u1_label_reads_forename_over_surname) {
    LabelRig r("u1_lines");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive &&
            r.all()[i].gang < 0) {
            civ = i;
            break;
        }
    EXPECT(hood != SIZE_MAX && civ != SIZE_MAX);
    if (hood == SIZE_MAX || civ == SIZE_MAX) return;
    std::string first, nick, sur;
    EXPECT(r.book.wq->person_triple(r.all()[hood], first, nick, sur));
    r.street.show_label(hood);
    r.street.show_label(civ);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    if (r.street.labels().size() != 2) return;
    const auto& lh = r.street.labels()[0];
    EXPECT_EQ(lh.line1, first);
    EXPECT(lh.line1.find('"') == std::string::npos);
    // The glyph of the weapon he carries (0x68EA80 on +0xC4; none when unarmed).
    const unsigned char gl = goc::game::ui::weapon_glyph(r.all()[hood].weapon);
    EXPECT_EQ(lh.line2, gl == goc::game::ui::kGlyphNone
                            ? sur
                            : sur + ' ' + static_cast<char>(gl));
    EXPECT(r.book.wq->person_triple(r.all()[civ], first, nick, sur));
    const auto& lc = r.street.labels()[1];
    EXPECT_EQ(lc.line1, first);
    EXPECT_EQ(lc.line2, sur);   // not ours: no glyph
}

// FIXES4 (player report "gangsters with no weapon still show a weapon icon"): the chip's glyph
// is the carried weapon (0x68EA80 on +0xC4, 0068EA80) - an unarmed man shows NO icon
// (retail's default arm returns 32 = space), an armed man shows his gun's frame. The old
// activity projection gave every idle man the frame-25 rifle art.
GOC_TEST(fixes4_unarmed_label_has_no_weapon_glyph) {
    LabelRig r("fixes4_unarmed");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    std::string first, nick, sur;
    EXPECT(r.book.wq->person_triple(r.all()[hood], first, nick, sur));
    const auto set_weapon = [&](std::uint8_t w) {
        r.book.world.entities_mutable().all_mutable()[hood].weapon = w;
        r.street.show_label(hood);
        return r.street.labels().empty() ? std::string() : r.street.labels().back().line2;
    };
    EXPECT_EQ(set_weapon(0), sur);                                  // unarmed: no glyph
    EXPECT_EQ(set_weapon(5), sur);                                  // 5-8: default arm
    EXPECT_EQ(set_weapon(1), sur + ' ' + static_cast<char>(25));    // rifle
    EXPECT_EQ(set_weapon(9), sur + ' ' + static_cast<char>(27));    // pistol
}

// T2 (0x709380): key n steps through lieutenant n and his team -
// the lieutenant himself only while he has an order - centres the view on
// the man, APPENDS his label and re-arms the deadline.
GOC_TEST(parity17_roster_and_legend_follow_the_authored_list) {
    LabelRig r("tabs_17");
    if (!r.ok) { goctest::skip("no install"); return; }
    auto& w = r.book.world;
    for (int n = 1; n <= 10; ++n) {
        const bool loaded = r.book.session->load_scene("Scene" + std::to_string(n));
        EXPECT(loaded);
        if (!loaded) continue;
        const auto tabs = goc::game::gang_roster(w);
        const auto& gd = w.scenario_extras().gang_detail.gangs[0];
        EXPECT_EQ(tabs.size(), gd.lieutenants_first);
        goc::game::ui::LegendWindows legend(r.book.assets);
        legend.sync(8, w, *r.book.wq, w.local_gang(), 768, 1);
        EXPECT_EQ(legend.lieutenant(), tabs.empty() ? 0 : tabs[0] + 1);
        goc::game::ui::StreetScreen street(w, *r.book.wq, r.book.assets, r.rooftop, r.city_plan);
        street.view = r.book.session->view.get();
        for (std::size_t i = 0; i < tabs.size(); ++i) {
            EXPECT_EQ(w.entities().all()[tabs[i]].id, gd.lieutenants[i].id);
            goc::core::Order o;
            o.kind = goc::core::OrderKind::Stand;
            w.orders().assign(tabs[i], o);
            EXPECT(street.team_key(static_cast<int>(i), r.cam));
            EXPECT(!street.labels().empty() && street.labels().back().ent == tabs[i]);
        }
        EXPECT(!street.team_key(static_cast<int>(tabs.size()), r.cam));
        if (tabs.size() >= 2) {
            auto& dead = r.book.ent(tabs[0]);
            dead.alive = false;
            dead.action = 13;
            dead.delisted = false;
            street.clear_labels();
            EXPECT(street.team_key(1, r.cam));
            EXPECT(!street.labels().empty() && street.labels().back().ent == tabs[1]);
        }
    }
}

GOC_TEST(parity17_car_and_van_picks_resolve_boarded_people) {
    LabelRig r("occupants_17");
    if (!r.ok) { goctest::skip("no install"); return; }
    const auto who = r.member(29);
    EXPECT(who != SIZE_MAX);
    if (who == SIZE_MAX) return;
    for (const int tag : {12, 13}) {
        bool tested = false;
        for (std::size_t i = 0; i < r.all().size() && !tested; ++i) {
            auto& car = r.book.ent(i);
            if (car.kind != EntityKind::Vehicle || car.raw_tag != tag || !car.alive) continue;
            r.look_at(i);
            auto fc = r.frame();
            for (const auto& hit : r.street.pick_list()) {
                if (hit.ent != &car) continue;
                const float x = hit.x + hit.w / 2.0f, y = hit.y + hit.h / 2.0f;
                auto& rider = r.book.ent(who);
                car.driver_index1 = static_cast<std::uint32_t>(who + 1);
                rider.vehicle_index1 = static_cast<std::uint32_t>(i + 1);
                rider.aboard = true;
                if (r.street.person_at(fc, x, y) != who) continue;
                EXPECT(r.street.person_click(fc, x, y));
                EXPECT(r.labelled(who));
                rider.aboard = false;
                EXPECT(r.street.person_at(fc, x, y) != who);
                tested = true;
                break;
            }
        }
        EXPECT(tested);
    }
}

GOC_TEST(u1_team_key_steps_through_a_lieutenants_team) {
    LabelRig r("u1_teamkey");
    if (skip(r)) return;
    const auto tabs = goc::game::gang_roster(r.book.world);
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    const std::size_t lt = tabs.front();
    const std::size_t h0 = r.member(29), h1 = r.member(29, 1);
    EXPECT(lt != SIZE_MAX && h0 != SIZE_MAX && h1 != SIZE_MAX);
    if (lt == SIZE_MAX || h0 == SIZE_MAX || h1 == SIZE_MAX) return;
    const auto has_order = [&] {
        const goc::core::OrderQueue* q = r.book.world.orders().queue(lt);
        return q && q->current() != nullptr;
    };
    auto fc = r.frame();
    const double dt = 1.0 / 60.0;
    // Week start: the lieutenant has no order, so he is not in his own cycle
    //with nobody crewed under him the key does nothing.
    EXPECT(!has_order());
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].crew_leader_index1 == lt + 1)
            r.book.ent(i).crew_leader_index1 = 0;
    EXPECT(!r.street.team_key(0, r.cam));
    EXPECT(r.street.labels().empty());
    // Two hoods crewed under him, promoted in reverse storage order. One of
    // them inside a building.
    {
        int bc = -1, br = -1;
        EXPECT(r.built_cell(bc, br));
        r.book.ent(h0).fine_col = static_cast<std::uint16_t>(bc);
        r.book.ent(h0).fine_row = static_cast<std::uint16_t>(br);
    }
    r.book.ent(h0).crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    r.book.ent(h1).crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    EXPECT(!r.street.team_key(0, r.cam));   // neither hood leads a squad yet
    for (const auto idx : {h1, h0}) {
        auto& e = r.book.ent(idx);
        e.raw_tag = 28;
        e.type_index = 28;
        e.detached = e.delisted = false;
        r.book.world.remake_person(idx, 28);
    }
    const std::vector<std::size_t> cycle{h1, h0};
    int undrawn = 0;
    for (std::size_t step = 0; step <= cycle.size(); ++step) {
        const std::size_t who = cycle[step % cycle.size()];
        goc::platform::InputFrame in;
        in.text = "1";
        r.street.tick_labels(1.0);
        r.street.label_input(fc, goc::game::ActionFrame::route(in), in, false,
                             dt);
        EXPECT_EQ(r.street.labels().size(), step + 1);   // appended
        EXPECT(!r.street.labels().empty() &&
               r.street.labels().back().ent == who);
        EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
        // He is at the centre of the view, drawn or not.
        float sx = 0.0f, sy = 0.0f;
        r.map_point(who, sx, sy);
        EXPECT(sx > r.fb.w / 2 - 2 && sx < r.fb.w / 2 + 2);
        EXPECT(sy > r.fb.h / 2 - 2 && sy < r.fb.h / 2 + 2);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!r.street.person_box(fc, who, x0, y0, x1, y1)) ++undrawn;
    }
    // Unlike the press and the drag box, this trigger does not ask whether
    // the man is drawn (0x709380 has no such test): a team waiting
    // inside a building is centred on and labelled all the same.
    EXPECT(undrawn > 0);
    // Once the lieutenant has an order he joins the cycle as its index 0.
    // The index stands at 1 after the wrap above: hood, hood, then him.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Stand;
    r.book.world.orders().assign(lt, o);
    EXPECT(has_order());
    r.street.clear_labels();
    for (const std::size_t who : {cycle[0], cycle[1], lt, cycle[0]}) {
        EXPECT(r.street.team_key(0, r.cam));
        EXPECT(!r.street.labels().empty() &&
               r.street.labels().back().ent == who);
    }
    // A key past the lieutenant list does nothing (L171); the street's keys
    // and the book's roster rows are separate bindings of the same digits.
    const std::size_t before = r.street.labels().size();
    const int lts = static_cast<int>(tabs.size());
    if (lts < 8) EXPECT(!r.street.team_key(lts, r.cam));
    EXPECT(!r.street.team_key(8, r.cam));
    EXPECT_EQ(r.street.labels().size(), before);
    goc::platform::InputFrame in;
    in.text = "1";
    const goc::game::ActionFrame act = goc::game::ActionFrame::route(in);
    EXPECT(act.fired(goc::game::Action::TeamKey1, goc::game::kCtxStreet));
    EXPECT(!act.fired(goc::game::Action::TeamKey1, goc::game::kCtxBookPage));
    EXPECT(act.fired(goc::game::Action::RosterSlot1, goc::game::kCtxBookPage));
}

// T3 (0x709380 0x70DC10): a held, moved press drags a box; its
// release labels every drawn person wholly inside - at most 30 - after
// emptying the list unless Ctrl is held. No box while an order mode is armed.
GOC_TEST(u1_drag_box_labels_the_people_inside) {
    LabelRig r("u1_box");
    if (skip(r)) return;
    // 35 people on one open cell, one more elsewhere.
    std::vector<std::size_t> crowd;
    std::size_t apart = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag == 21 ||
            e.raw_tag == 22)
            continue;
        if (crowd.size() < 35)
            crowd.push_back(i);
        else if (apart == SIZE_MAX)
            apart = i;
    }
    EXPECT_EQ(crowd.size(), std::size_t{35});
    EXPECT(apart != SIZE_MAX);
    if (crowd.size() != 35 || apart == SIZE_MAX) return;
    for (std::size_t i : crowd) r.stand_outdoors(i, 0);
    r.stand_outdoors(apart, 6);
    r.look_at(crowd[0]);
    auto fc = r.frame();
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    EXPECT(r.street.person_box(fc, crowd[0], x0, y0, x1, y1));
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;
    EXPECT(r.street.person_box(fc, apart, ax0, ay0, ax1, ay1));
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster);
    const goc::game::ActionFrame none;
    const double dt = 1.0 / 60.0;
    const auto drag = [&](float fx, float fy, float tx, float ty, bool ctrl,
                          bool armed) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = fx;
        in.click_y = in.mouse_y = fy;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT(!r.street.box_live());   // held, not moved
        in.clicked = false;
        in.mouse_x = tx;
        in.mouse_y = ty;
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT_EQ(r.street.box_live(), !armed);
        in.lmb_down = false;
        in.ctrl = ctrl;
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT(!r.street.box_live());
    };
    // Round the crowd: 30 of the 35, and not the man who stands apart.
    drag(static_cast<float>(x0 - 6), static_cast<float>(y0 - 6),
         static_cast<float>(x1 + 6), static_cast<float>(y1 + 6), false, false);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(goc::game::ui::kLabelBoxCap));
    EXPECT(!r.labelled(apart));
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    // A box that only cuts through a body labels nobody and, without Ctrl,
    // empties the list.
    // Re-pin (0x5C6080 L-walk): a man is collected when ANY ONE of his layer rects lies wholly
    // inside the box, so "cuts through him" means through every layer rect: the right edge goes at
    // the leftmost layer's right edge (a rect must end strictly inside, x0 + w < box x1).
    int cut_x = ax1;
    for (const auto& h : r.street.pick_list())
        if (h.ent == &r.all()[apart]) cut_x = std::min(cut_x, h.x + h.w);
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(cut_x), static_cast<float>(ay1 + 6), false, false);
    EXPECT(r.street.labels().empty());
    // Round the man apart; then, with Ctrl, round the crowd: his stays.
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(ax1 + 6), static_cast<float>(ay1 + 6), false, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(apart));
    drag(static_cast<float>(x0 - 6), static_cast<float>(y0 - 6),
         static_cast<float>(x1 + 6), static_cast<float>(y1 + 6), true, false);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(1 + goc::game::ui::kLabelBoxCap));
    EXPECT(r.labelled(apart));
    // An armed order mode owns the pointer: no box, the list untouched.
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(ax1 + 6), static_cast<float>(ay1 + 6), false, true);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(1 + goc::game::ui::kLabelBoxCap));
}

// The press and the drag box take their people from the compose's hit-rect
// list (0x5C6010 / 0x5C6080 over map+0x25D4, one rect per sprite the compose
// drew): a man indoors and a man riding in a car have none.
GOC_TEST(u1_press_and_box_skip_men_indoors_and_aboard) {
    LabelRig r("u1_undrawn");
    if (skip(r)) return;
    const std::size_t walker = r.member(29), rider = r.member(29, 1);
    std::size_t inside = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.on_map() || i == walker ||
            i == rider)
            continue;
        const goc::core::Cell* c =
            r.book.world.grid()->at(e.fine_col, e.fine_row);
        if (c && c->levels.size() > 1) {
            inside = i;
            break;
        }
    }
    EXPECT(walker != SIZE_MAX && rider != SIZE_MAX && inside != SIZE_MAX);
    if (walker == SIZE_MAX || rider == SIZE_MAX || inside == SIZE_MAX) return;
    // The walker and the rider share an open cell; the rider is in a car.
    r.stand_outdoors(walker, 0);
    r.stand_outdoors(rider, 0);
    r.book.ent(rider).aboard = true;
    r.look_at(walker);
    auto fc = r.frame();
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, ux0 = 0, uy0 = 0, ux1 = 0, uy1 = 0;
    EXPECT(r.street.person_box(fc, walker, x0, y0, x1, y1));
    EXPECT(!r.street.person_box(fc, rider, ux0, uy0, ux1, uy1));
    EXPECT(!r.street.person_box(fc, inside, ux0, uy0, ux1, uy1));
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster);
    const goc::game::ActionFrame none;
    const auto drag = [&](float fx, float fy, float tx, float ty) {
        goc::platform::InputFrame in;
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
    };
    // A press on the shared spot takes the walker, never the rider.
    float sx = 0.0f, sy = 0.0f;
    r.map_point(rider, sx, sy);
    EXPECT_EQ(r.street.person_at(fc, sx, sy - 20.0f), walker);
    // A box round both labels the walker only.
    drag(static_cast<float>(x0 - 8), static_cast<float>(y0 - 8),
         static_cast<float>(x1 + 8), static_cast<float>(y1 + 8));
    EXPECT(r.labelled(walker));
    EXPECT(!r.labelled(rider));
    // A press on the walker that drifts 1 px before the release is a press,
    // not a drag (retail's pointer moves in 2-px steps, 0x765550): his label
    // stays. Two px is a drag, and its empty box takes the label away.
    {
        r.map_point(walker, sx, sy);
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = sx;
        in.click_y = in.mouse_y = sy - 20.0f;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT_EQ(r.street.labels().size(), std::size_t{1});
        in.clicked = false;
        in.mouse_x += 1.0f;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(!r.street.box_live());
        in.lmb_down = false;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(r.labelled(walker));
        in.clicked = true;
        in.mouse_x = in.click_x;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        in.clicked = false;
        in.mouse_x += 2.0f;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(r.street.box_live());
        in.lmb_down = false;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(!r.labelled(walker));
    }
    // A box round where the man indoors stands labels nobody for him, and a
    // press there does not find him.
    r.look_at(inside);
    r.map_point(inside, sx, sy);
    EXPECT(r.street.person_at(fc, sx, sy - 20.0f) != inside);
    drag(sx - 40.0f, sy - 70.0f, sx + 40.0f, sy + 30.0f);
    EXPECT(!r.labelled(inside));
}

// The armed verbs' person pick (0x708470 hands the sprite under the press to
// ArmedOrder_IssueOnTarget 0x70C6D0): the man under the pointer is the
// target. The old pick measured 22 px about cell_to_iso + (48, 16) - a point
// some 80 px down-left of where he is drawn - so a press on him was denied.
GOC_TEST(u1_armed_click_targets_the_man_under_the_press) {
    LabelRig r("u1_armed");
    if (skip(r)) return;
    const std::size_t actor = r.member(29);
    // The target is a rival hood (your own men are selected by the press, 0x708470
    // never handed to 0x70C6D0).
    std::size_t target = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const auto& e = r.all()[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.raw_tag == 29 &&
            e.gang >= 0 && e.gang != r.book.human()) {
            target = i;
            break;
        }
    }
    EXPECT(actor != SIZE_MAX && target != SIZE_MAX);
    if (actor == SIZE_MAX || target == SIZE_MAX) return;
    r.stand_outdoors(target, 0);
    r.look_at(target);
    auto fc = r.frame();
    goc::game::PickMode pick = goc::game::PickArmed{0};   // F1: kill
    // Re-pin: the issue goes to the street selection list only (0x70C780 L128), no
    // roster fallback - the man is on the list first (0x70C0D0).
    r.street.debug_select(actor);
    goc::platform::InputFrame in;
    float sx = 0.0f, sy = 0.0f;
    r.map_point(target, sx, sy);
    in.clicked = true;
    in.click_x = sx;
    in.click_y = sy - 20.0f;   // his body
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, 1.0f, r.book.cmd, r.book.cues, true);   // The double click issues
    EXPECT_EQ(r.book.cues.rows.size(), std::size_t{1});
    EXPECT(!r.book.cues.rows.empty() &&
           r.book.cues.rows[0] == rev3::UiCue::Click);   // issued
    // The old pick point is empty road, 0x708470 returns silently (no beep).
    pick = goc::game::PickArmed{0};   // retail 0x70C6D0 -> 0x70DA90(0): the issue disarmed; re-arm
    in.click_x = sx - 48.0f;
    in.click_y = sy + 65.0f;
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(r.book.cues.rows.empty());
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
}

// GitHub #12: 0x708EA0: a press on any shop names its trade at once, known or not; "Unknown" is for an illegal business
// (type 2) the gang has not found out about.
GOC_TEST(g12_a_shop_nobody_visited_shows_its_trade) {
    LabelRig r("g12_label");
    if (skip(r)) return;
    auto& w = r.book.world;
    const auto& g = *w.grid();
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](const goc::core::Entity&) -> const goc::assets::Sprite* { return nullptr; }, r.book.st.roster);
    for (auto& e : const_cast<goc::core::EntityStore&>(w.entities()).all_mutable())
        if (e.kind == EntityKind::Person) e.custody = true;   // nobody in front of the houses
    int shops = 0, unknown = 0;
    for (const auto& c : g.cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.known_to(r.book.human()) || shops >= 5) continue;
        float fx = 0.0f, fy = 0.0f;
        goc::game::ui::RooftopWindow::world_to_focus(96 * c.fine_col + 48, 96 * c.fine_row + 48, fx, fy);
        r.cam.set_focus(fx, fy);
        auto fc = r.frame();
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = static_cast<float>(fc.fb.w) / 2.0f;
        in.click_y = static_cast<float>(fc.fb.h) / 2.0f;
        chip = {};
        r.street.world_click(fc, in, chip, popup, false);
        if (!chip.active) continue;
        const auto* m = goc::game::resolve_master(g, *g.at(static_cast<std::uint32_t>(chip.fc), static_cast<std::uint32_t>(chip.fr)));
        if (!m || m->type != 3 || m->known_to(r.book.human()) || r.book.wq->biz_ours(m)) continue;
        ++shops;
        unknown += chip.label == "Unknown";
        EXPECT_EQ(chip.label, r.book.wq->cell_get_name(*m));
    }
    std::printf("  %d shops pressed\n", shops);
    EXPECT(shops > 0 && unknown == 0);
}
