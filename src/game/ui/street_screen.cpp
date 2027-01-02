// The StreetScreen (see street_screen.h). Moved verbatim from
// run()'s PLAYING branch; byte-exact (golden).
#include "game/ui/street_screen.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/entity/person_class.h"
#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/armed_orders.h"
#include "game/cell_info.h"
#include "game/playing_tables.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/biz_popup.h"
#include "game/ui/street_overlays.h"
#include "game/ui/ui_cues.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/hud_style.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/world_strip.h"
#include "game/world_queries.h"
#include "core/entity/crew_list.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using assets::Rgba;

bool guard_hand(const core::World& w, std::size_t gi) {
    const core::OrderQueue* q = w.orders().queue(gi);
    const core::Order* co = q ? q->current() : nullptr;
    if (!co) return false;
    if (co->kind == core::OrderKind::GuardPosition) return true;
    // Carry r12: goal 5 (the flee's straight run) on top of the stack is no Stop: no hand while he
    // runs (the flee no longer preempts the queue with a GoTo that hid the Stand).
    const auto& all = w.entities().all();
    if (gi < all.size() && all[gi].flee_from1 != 0) return false;
    return co->kind == core::OrderKind::Stand && !w.orders().bout_covers_stop(gi) &&
           !w.orders().stand_hand_gap(gi);
}

void StreetScreen::feed_markers(const std::vector<std::size_t>& roster,
                                int roster_sel) const {
    // §5.5 selection hook (render the staged one-liner): the
    // clipboard's selected roster unit carries the pulse ring in the
    // world view; a dead/empty roster clears the selection.
    std::vector<std::uint32_t> ring_ids;
    // The men marked on the street (+0x84 bit
    // 0x1000) carry it instead. A list whose marks an issue cleared shows
    // none; the roster unit rings only while the street list is empty (the
    // recode's book fallback for the armed verbs).
    for (const std::size_t m : street_marked())
        ring_ids.push_back(world_.entities().all()[m].id);
    if (ring_ids.empty() && street_selection() == SIZE_MAX && !roster.empty()) {
        const auto& all = world_.entities().all();
        const std::size_t si =
            roster[static_cast<std::size_t>(std::clamp(
                roster_sel, 0, static_cast<int>(roster.size()) - 1))];
        if (si < all.size() && all[si].alive && all[si].id != 0)
            ring_ids.push_back(all[si].id);
    }
    view->set_selection(ring_ids);
    // The D[11] hand (0x5C8F80 @0x5CA26D-0x5CA2E2): a live local-gang man whose order
    // kind is GuardPosition (0x1E), or Stand (4) with a Stop on top of his goal stack. The
    // recode's Stand order is the squad member's park (a Stop, 0x6F22D0 @0x6F6236); the goal
    // above it is stated by the bout (goal 13: no hand, except in the get-up Stop) and by
    // the one-update gap after a flee (stack emptied by 0x5DBF30, re-parked at the next update).
    std::vector<std::uint32_t> guard_ids;
    const int lg = human_gang_idx(world_);
    const auto& gall = world_.entities().all();
    for (std::size_t gi = 0; gi < gall.size() && lg >= 0; ++gi) {
        const auto& ge = gall[gi];
        if (ge.kind != core::EntityKind::Person || !ge.alive ||
            ge.gang != lg || ge.id == 0)
            continue;
        if (guard_hand(world_, gi)) guard_ids.push_back(ge.id);
    }
    view->set_guard_markers(guard_ids);
    view->set_idle_clock(world_.movement().actions(), world_.sim_ticks() / 2, world_.scheduler().tick_scale());
    view->set_gang_rows(gang_rows(world_));   // The rings' map+0x214
    view->set_local_gang(world_.local_gang());
}

void StreetScreen::clamp_camera(FrameContext& fc) const {
    // Retail clamps every street scroll write on one rule only: the map
    // point under the client centre (0x737FD0) stays on the map rectangle
    // this[75..78] (0x7079B0 drag pan, 0x7078E0, 0x7090C0 centre-on; the
    // bounds from the ctor 0x706E30). Dropped the first stage of
    // R3 (Camera::clamp_focus, the whole viewport kept inside the
    // map's projected extent box): no retail writer clamps the viewport, and
    // 0x7090C0, which its comment cited, clamps the map point. So the screen
    // centre may reach the map's corner, half the screen over the void (the
    // compose leaves it unpainted; 0x5C5B00 fills palette 0, black).
    // The focus is written back only when it clamped (retail re-centres
    // only then); the scroll x of a re-centre keeps & ~3 against the
    // client width (the screen less the 4 + 4 px side frame), in world px.
    present::Camera& cam = fc.cam;
    if (world_.grid()) {
        float cfx = cam.x(), cfy = cam.y();
        const float z = cam.zoom() > 0.0f ? cam.zoom() : 1.0f;
        const int client_w = static_cast<int>(
            static_cast<float>(fc.fb.w - 8 * fc.wnd_scale) / z);
        if (present::IsoView::clamp_focus_to_grid(
                cfx, cfy, static_cast<int>(world_.grid()->fine_width()),
                static_cast<int>(world_.grid()->fine_height()), client_w))
            cam.set_focus(cfx, cfy);
    }
}

void StreetScreen::draw(FrameContext& fc) {
    present::Framebuffer& fb = fc.fb;
    const present::Camera& cam = fc.cam;
    const int kWndScale = fc.wnd_scale;
    // The post-compose hook 0x401866 =
    // 0x5C5B00 zero-fills every street tile the compose left
    // unpainted (coverage 512) — palette index 0, game.pal (0,0,0).
    // The recode clears the whole frame to it before compose (the
    // same observable result); the Rooftop / City Plan keep the shell colour.
    fb.clear((rooftop_.active() || city_plan_.active()) ? kBg
                                                         : Rgba{0, 0, 0, 255});
    if (city_plan_.active() && world_.grid()) {
        // The City Plan replaces the street render (0x4EE5B0).
        city_plan_.gang_rows = gang_rows(world_);   // map+0x214
        city_plan_.entities = &world_.entities().all();
        city_plan_.gangs = &world_.gangs();
        city_plan_.civic = world_.civic_moods();
        city_plan_.legends.sync(city_plan_.layers, world_, wq_, human_gang_idx(world_), fb.h, kWndScale);
        city_plan_.lt_blocks = world_.lieutenant_area(city_plan_.legends.lieutenant());
        city_plan_.econ = world_.economics_table();
        city_plan_.draw(fb, kWndScale, *world_.grid(), human_gang_idx(world_));
        city_plan_.legends.draw(fb, kWndScale);
    } else if (rooftop_.active() && world_.grid()) {
        // The Rooftop replaces the street render (0x756FE0).
        rooftop_.legends.sync(rooftop_.layers, world_, wq_, human_gang_idx(world_),
                              fb.h, kWndScale);
        rooftop_.lt_blocks =
            world_.lieutenant_area(rooftop_.legends.lieutenant());
        rooftop_.gang_rows = gang_rows(world_);   // map+0x214
        rooftop_.gangs = &world_.gangs();
        rooftop_.civic = world_.civic_moods();
        rooftop_.econ = world_.economics_table();   // A mod may bring its own
        rooftop_.draw(fb, kWndScale, *world_.grid(),
                      &world_.entities().all(), human_gang_idx(world_),
                      !world_.planning());   // B
        rooftop_.legends.draw(fb, kWndScale);
    } else {
        // / / (fixR app one-liner): feed the view timebase so
        // junction signals phase-step and the goods train + trams move.
        view->set_anim_time(world_.sim_ticks());
        render_pick(fb, cam);
        // The flip badge, right after the compose (0x7074E0)
        // : the client starts at (4, title + strip) and the draw hands
        // the badge the OUTER window width (0x738490), the whole frame here.
        if (cam.flipped())
            draw_flip_badge(fb, assets_, kWndScale, 4 * kWndScale,
                            WorldStripWindow::kBandH * kWndScale, fb.w);
        draw_person_chips(fc);
        // The Order Box after the label list, before the drag box
        // (0x7074E0), with its hover caption.
        box_scale_ = kWndScale;
        box_.size_from(assets_, kWndScale);
        if (box_.open()) {   // B107: the picture may have shrunk since it opened
            const OrderBox::Rect c = street_client(fc);
            box_.place(std::max(c.l, std::min(box_.x(), c.r - box_.w())),
                       std::max(c.t, std::min(box_.y(), c.b - box_.h())));
        }
        box_.draw(fb, assets_, kWndScale, box_mode_);
        if (box_hover_ != 0 && box_hover_t_ >= 0.4)
            box_.draw_caption(fb, assets_, kWndScale, box_hover_);
        draw_box(fc);
    }
}

// ---- the person labels --------------------------------

namespace {

// A person's map point (0x7380D0: x = wx + wy, y = (wy - wx) / 2 - 48 against
// the scroll) in the view's world frame: IsoView::cell_to_view, the one
// helper. It is the compose's plot point for him (0x5C8F80 as
// IsoView::draw_person plots it) lifted kPlotToMapPoint px, but for the
// half-pixel: the plot floors (subY - subX) >> 1, 0x7380D0 truncates.
void person_map_world(const core::Entity& e, float& wx, float& wy) {
    present::IsoView::cell_to_view(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                   wx, wy);
}

// 0x70E340: line 1 = person vt+0x70, line 2 = vt+0x74 - the forename
// and the surname (0x5A3A10 / 0x5A3A40 on every mobile vtable; the gang byte
// they are passed is unused), for anyone. Line 2 carries "%s %c" with the
// weapon glyph (0x68EA80 on +0xC4) only for tags 28 / 29 / 31 of the local gang.
void label_lines(const WorldQueries& wq,
                 const core::Entity& e, int local_gang, bool command, std::string& l1,
                 std::string& l2) {
    std::string nick;
    // The designated boss reads his command strings (0x6DE960 / 0x6DE970 on his
    // entity) like everyone; the gang name is no longer split.
    if (!wq.person_triple(e, l1, nick, l2)) {
        l1.clear();          // no name pools (asset-less rigs)
        l2 = "Unknown";
    }
    // 0x70E340 compares 1Ch / 1Fh / 1Dh (@0x70E39F-@0x70E3A7): the
    // gang's command (class 30, the designated boss here: `command`) has no glyph.
    if ((e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) && !command &&
        local_gang >= 0 && e.gang == local_gang) {
        // 0x68EA80 reads the carried weapon (+0xC4), not an activity.
        const unsigned char gl = weapon_glyph(e.weapon);
        if (gl != kGlyphNone) {
            l2 += ' ';
            l2 += static_cast<char>(gl);
        }
    }
}

}  // namespace

void StreetScreen::map_point(const FrameContext& fc, const core::Entity& e,
                             float& sx, float& sy) const {
    float wx = 0.0f, wy = 0.0f;
    person_map_world(e, wx, wy);
    // A flipped view mirrors the point about the focus (Camera).
    fc.cam.world_to_screen(wx, wy, static_cast<float>(fc.fb.w),
                           static_cast<float>(fc.fb.h), sx, sy);
}

void StreetScreen::show_label(std::size_t ent) {
    const auto& all = world_.entities().all();
    if (ent >= all.size() || all[ent].kind != core::EntityKind::Person)
        return;
    PersonLabel l;
    l.ent = ent;
    l.id = all[ent].id;
    label_lines(wq_, all[ent], human_gang_idx(world_),
                is_gang(all[ent].gang) &&
                    world_.designated_boss_index1(static_cast<std::size_t>(all[ent].gang)) ==
                        ent + 1,
                l.line1, l.line2);
    labels_.push_back(std::move(l));
    labels_left_ = kLabelSeconds;   // this[93] = GetTickCount() + 4000
}

void StreetScreen::clear_labels() { labels_.clear(); }

void StreetScreen::tick_labels(double dt) {
    // 0x709380: `this[93] < GetTickCount()` drops every record.
    if (labels_.empty()) return;
    labels_left_ -= dt;
    if (labels_left_ < 0.0) clear_labels();
}

std::size_t StreetScreen::pick_index(const present::PickHit& h) const {
    const auto& all = world_.entities().all();
    if (!h.ent || all.empty() || h.ent < all.data() || h.ent >= all.data() + all.size())
        return SIZE_MAX;
    return static_cast<std::size_t>(h.ent - all.data());
}

void StreetScreen::build_pick(const FrameContext& fc) {
    // The compose's own pass (rebuildPick = 1, 0x5C5400 f.64-f.74), into a scratch frame: the
    // list is what the view drew. The app's draw() fills it the same way every frame.
    present::Framebuffer scratch;
    scratch.w = fc.fb.w;
    scratch.h = fc.fb.h;
    scratch.px.assign(fc.fb.px.size(), Rgba{0, 0, 0, 255});
    render_pick(scratch, fc.cam);
}

void StreetScreen::render_pick(present::Framebuffer& fb, const present::Camera& cam) {
    // 0x7074E0 f.53-f.63 composes with rebuildPick 1 (0x5C5400 empties the vector);
    // each blit with an owner appends its rect (0x5CC720). The recode paints back to front, so
    // the list is reversed to retail's front-to-back order (a man's layers m-1 .. 0).
    pick_.clear();
    view->set_pick_sink(&pick_);
    view->render(fb, cam);
    view->set_pick_sink(nullptr);
    std::reverse(pick_.begin(), pick_.end());
}

bool StreetScreen::person_box(const FrameContext&, std::size_t ent, int& x0, int& y0,
                              int& x1, int& y1) const {
    // The union of one man's layer rects (a debug / test query; the pick and the drag test
    // each read the single rects).
    bool any = false;
    for (const present::PickHit& h : pick_) {
        if (pick_index(h) != ent) continue;
        if (!any) {
            x0 = h.x; y0 = h.y; x1 = h.x + h.w; y1 = h.y + h.h;
            any = true;
        } else {
            x0 = std::min(x0, h.x); y0 = std::min(y0, h.y);
            x1 = std::max(x1, h.x + h.w); y1 = std::max(y1, h.y + h.h);
        }
    }
    return any;
}

std::size_t StreetScreen::person_at(const FrameContext&, float x, float y,
                                    std::size_t skip) const {
    // 0x5C6010 L-walk: begin to end, the first rect with x0 <= px < x0 + w and y0 <= py < y0 + h
    // (half-open) wins; the list is the compose's front-to-back one.
    for (const present::PickHit& h : pick_) {
        if (x < static_cast<float>(h.x) || x >= static_cast<float>(h.x + h.w) ||
            y < static_cast<float>(h.y) || y >= static_cast<float>(h.y + h.h))
            continue;
        const std::size_t i = pick_index(h);
        if (i == SIZE_MAX || i == skip) continue;
        const auto& all = world_.entities().all();
        const auto& owner = all[i];
        if (owner.kind != core::EntityKind::Vehicle) return i;
        // 0x708973: the first eligible rider. A reserved seat on a vehicle the
        // man is still walking towards is not an occupant. Empty cars occlude.
        const auto eligible = [&](std::size_t p) {
            if (p >= all.size() || p == skip) return false;
            const auto& e = all[p];
            return e.kind == core::EntityKind::Person && e.raw_tag >= 16 && e.raw_tag <= 36 &&
                   e.aboard && e.vehicle_index1 == i + 1;
        };
        if (owner.driver_index1 && eligible(owner.driver_index1 - 1)) return owner.driver_index1 - 1;
        for (std::size_t p = 0; p < all.size(); ++p)
            if (eligible(p)) return p;
        return SIZE_MAX;
    }
    return SIZE_MAX;
}

bool StreetScreen::own_live_rank_man(std::size_t who) const {
    // 0x708470: class 26..31 (0x712D30), life-state 0 (+0x24 & 0x38000000: dead /
    // falling / burning / held), and the local gang (+0x84 & 0x1F == the command's gang byte).
    const auto& all = world_.entities().all();
    if (who >= all.size()) return false;
    const core::Entity& e = all[who];
    const int hg = human_gang_idx(world_);
    core::GangCommands cmds{};
    for (std::size_t g = 0; g < world_.gang_slots(); ++g) cmds[g] = world_.designated_boss_index1(g);
    const int cls = core::person_class(e, static_cast<std::uint32_t>(who) + 1, &cmds);
    return e.kind == core::EntityKind::Person && e.alive && !e.custody && !e.falling &&
           !e.burning && hg >= 0 && e.gang == hg && cls >= 26 && cls <= 31;
}

void StreetScreen::select_press(const FrameContext& fc, std::size_t who, float x, float y,
                                bool ctrl) {
    // 0x708470 (the select arm, whatever the armed mode): Ctrl held skips the
    // clear, else the list is emptied; 0x70C0D0(him, 0) toggles him; 0x70DA90(1) opens the
    // Order Box at the press (the armed mode this[120] is kept).
    if (!ctrl) select_empty();
    select_toggle(who);
    box_scale_ = fc.wnd_scale;
    box_.size_from(assets_, fc.wnd_scale);
    box_.open_at(static_cast<int>(x), static_cast<int>(y), street_client(fc),
                 hooks_.clock_rect ? hooks_.clock_rect() : OrderBox::ClockRect{}, fc.fb.w);
}

bool StreetScreen::person_click(const FrameContext& fc, float x, float y, bool ctrl,
                                bool dbl) {
    // 0x708470. The sprite under the press (0x5C6010), the list emptied
    //Your own live rank man selected, then one label for him whoever
    // he is or, on the double-click latch, his watch window.
    // person_at resolves a car or van to its occupant before this point.
    if (rooftop_.active() || city_plan_.active()) return false;
    const std::size_t who = person_at(fc, x, y);
    if (who == SIZE_MAX) return false;
    // One of your men (tag 0x1A..0x1F, 0x712D30; alive;
    // the local gang). Without Ctrl (byte_8FCC2D / byte_8FCCAD
    // = DIK 0x1D / 0x9D, left and right Ctrl; U10.1's "Shift / Ctrl" was
    // wrong) the selection is emptied first (each mark cleared,
    // the list freed); then 0x70C0D0(him, 0) toggles him (tags 28 / 29 / 31,
    // not arrested, not dead) and the Order Box opens at the press
    // (0x70DA90(1)), before his label.
    clear_labels();
    if (own_live_rank_man(who)) select_press(fc, who, x, y, ctrl);
    if (dbl) {
        PickMode none = PickIdle{};   // unarmed: nothing to disarm, the box closes (0x70DA90(0))
        watch_person(who, none);
        return true;
    }
    show_label(who);
    return true;
}

bool StreetScreen::team_key(int n, present::Camera& cam) {
    // 0x709560 indexes the book list before checking life or a current order.
    if (n < 0 || n >= 8) return false;
    const auto tabs = gang_roster(world_);
    if (static_cast<std::size_t>(n) >= tabs.size()) return false;
    const auto lead = tabs[static_cast<std::size_t>(n)];
    const auto& all = world_.entities().all();
    const auto team = core::ordered_squad_heads(all, lead);
    // the lieutenant himself counts only while he is not dead
    // and has a current order (person +0x54).
    const core::OrderQueue* q = world_.orders().queue(lead);
    const bool lead_in = all[lead].alive && !all[lead].falling && !all[lead].burning && q && q->current() != nullptr;
    const int count = static_cast<int>(team.size()) + (lead_in ? 1 : 0);
    if (count == 0) return false;
    int& cyc = team_cycle_[n];
    if (cyc >= count) cyc = 0;   // L219
    const std::size_t who =
        lead_in ? (cyc == 0 ? lead : team[static_cast<std::size_t>(cyc - 1)])
                : team[static_cast<std::size_t>(cyc)];
    // vt+0x74 centres the view on his map point - drawn or not.
    float wx = 0.0f, wy = 0.0f;
    person_map_world(all[who], wx, wy);
    cam.set_focus(wx, wy);
    // his label is APPENDED, the deadline re-armed, the index
    // stepped.
    show_label(who);
    ++cyc;
    return true;
}

void StreetScreen::box_track(const FrameContext& fc,
                             const platform::InputFrame& in, bool armed) {
    // Under the fast-forward lock 0x709380 returns at L591, before
    // this block: the drag box neither grows nor drops (it resumes after).
    if (input_lock_) return;
    // 0x709380. Held and moved (0x62F820), no order mode armed
    // (this[120] == -1): the box runs from the press point to the pointer.
    if (in.lmb_down && box_armed_ && !armed && !rooftop_.active() &&
        !city_plan_.active()) {
        // "Moved" is retail's pointer step: the mouse thread adds 2 px per
        // DirectInput count (0x765550 `+ 2 * dx`), so its smallest drag is
        // 2 px. A 1-px drift of a finer pointer during a press is not one -
        // it would empty the list the press just filled.
        if (std::fabs(in.mouse_x - box_x0_) >= 2.0f ||
            std::fabs(in.mouse_y - box_y0_) >= 2.0f)
            box_live_ = true;
        box_x1_ = in.mouse_x;
        box_y1_ = in.mouse_y;
        return;
    }
    const bool released = box_live_ && !in.lmb_down;
    box_armed_ = box_armed_ && in.lmb_down;
    box_live_ = false;
    if (!released) return;
    // 0x70DC10.: without Ctrl the label list is emptied, then the
    // selection (each mark cleared, the list freed) and 0x70DA90(0) closes
    // the Order Box.
    if (!in.ctrl) {
        clear_labels();
        select_empty();
        box_.close();
    }
    const float bx0 = std::min(box_x0_, box_x1_);
    const float bx1 = std::max(box_x0_, box_x1_);
    const float by0 = std::min(box_y0_, box_y1_);
    const float by1 = std::max(box_y0_, box_y1_);
    // 0x5C6080: the hit-rects wholly inside the box; L200: at most 30.
    const auto& all = world_.entities().all();
    const int hg = human_gang_idx(world_);
    std::vector<std::size_t> toggled;   // the drag's own list (v52..v53)
    // 0x5C6080: walk the rects in order, keep one wholly inside the box, append its man unless he
    // is the last one appended (a man's layers are consecutive, so he lands once).
    std::vector<std::size_t> inside;
    for (const present::PickHit& h : pick_) {
        if (static_cast<float>(h.x) < bx0 || static_cast<float>(h.x + h.w) >= bx1 ||
            static_cast<float>(h.y) <= by0 || static_cast<float>(h.y + h.h) >= by1)
            continue;
        const std::size_t i = pick_index(h);
        if (i == SIZE_MAX || world_.entities().all()[i].kind != core::EntityKind::Person) continue;
        if (!inside.empty() && inside.back() == i) continue;
        inside.push_back(i);
    }
    int hits = 0;
    for (std::size_t k = 0; k < inside.size() && hits < kLabelBoxCap; ++k) {
        const std::size_t i = inside[k];
        show_label(i);
        ++hits;
        // A man of tag 0x1A..0x1F (0x712D30), not
        // 26 / 27, of the local gang: toggled once per drag (0x70C0D0(p, 0);
        // it takes only 28 / 29 / 31, live, not arrested), and the Order Box
        // opens at the mouse (0x70DA90(1)) - the drag's end point.
        const core::Entity& e = all[i];
        if (hg < 0 || e.gang != hg || e.raw_tag < 0x1A || e.raw_tag > 0x1F ||
            e.raw_tag == 26 || e.raw_tag == 27)
            continue;
        if (std::find(toggled.begin(), toggled.end(), i) == toggled.end()) {
            select_toggle(i);
            toggled.push_back(i);
        }
        box_scale_ = fc.wnd_scale;
        box_.size_from(assets_, fc.wnd_scale);
        box_.open_at(static_cast<int>(in.mouse_x), static_cast<int>(in.mouse_y),
                     street_client(fc),
                     hooks_.clock_rect ? hooks_.clock_rect() : OrderBox::ClockRect{},
                     fc.fb.w);
    }
}

void StreetScreen::draw_box(FrameContext& fc) const {
    // 0x7074E0: the box, 1 px, palette 255 (0x5D0430).
    if (!box_live_ || !assets_.pal) return;
    const int x0 = static_cast<int>(std::min(box_x0_, box_x1_));
    const int x1 = static_cast<int>(std::max(box_x0_, box_x1_));
    const int y0 = static_cast<int>(std::min(box_y0_, box_y1_));
    const int y1 = static_cast<int>(std::max(box_y0_, box_y1_));
    outline_rect(fc.fb, x0, y0, x1 - x0 + 1, y1 - y0 + 1, 1,
                 (*assets_.pal)[255]);
}

void StreetScreen::label_input(const FrameContext& fc, const ActionFrame& act,
                               const platform::InputFrame& in, bool armed,
                               double dt) {
    // 0x709380 in its own order: the deadline first (L119), then the keys.
    tick_labels(dt);
    for (const ActionEvent& e : act.events()) {
        // Esc empties the list (with the armed mode and the
        // selection, which the Esc ladder owns here).
        if (e.action == Action::Cancel) clear_labels();
        if (!(e.ctx & kCtxStreet)) continue;
        const int n = static_cast<int>(e.action) -
                      static_cast<int>(Action::TeamKey1);
        if (n >= 0 && n < 8 && !rooftop_.active() && !city_plan_.active())
            team_key(n, fc.cam);
    }
    box_track(fc, in, armed);
}

void StreetScreen::draw_person_chips(FrameContext& fc) {
    // 0x70E160 (from the street draw 0x7074E0 L77): the label LIST, nothing
    // else - it returns at once on an empty one. Per record: the person's
    // map point (0x7380D0), left = x - (w >> 1), top = y - h - 40; then the
    // records sorted by top, painted, and their rects kept for the press
    // test. The chip is HUD-scaled like the tooltip chip family; the 40 px
    // lift is a view distance and rides the street zoom.
    if (labels_.empty()) return;
    present::Framebuffer& fb = fc.fb;
    const int kWndScale = fc.wnd_scale;
    const auto& ui_font = assets_.ui_font;
    const auto& pal = assets_.pal;
    const auto& all = world_.entities().all();
    // A record whose person is gone (the slot reused or emptied) drops out.
    std::erase_if(labels_, [&](const PersonLabel& l) {
        return l.ent >= all.size() || all[l.ent].id != l.id ||
               all[l.ent].kind != core::EntityKind::Person;
    });
    const float cs = static_cast<float>(kWndScale);
    const int lh = ui_font ? ui_font->line_height(cs) : 8 * kWndScale;
    const auto width = [&](const std::string& t) {
        return ui_font ? ui_font->text_width(t, cs)
                       : static_cast<int>(t.size()) * 6 * kWndScale;
    };
    for (PersonLabel& l : labels_) {
        l.painted = false;   // Only a rect the last draw painted takes a press
        float sx = 0.0f, sy = 0.0f;
        map_point(fc, all[l.ent], sx, sy);
        const int w1 = width(l.line1), w2 = width(l.line2);
        l.w = chip_w(w1, w2);
        l.h = 2 * lh + 6 * kWndScale;
        l.x = static_cast<int>(sx) - (l.w >> 1);
        l.y = static_cast<int>(sy) - l.h -
              static_cast<int>(static_cast<float>(kLabelLift) * fc.cam.zoom());
    }
    // 0x70E160: ascending top (the lower label paints over).
    std::stable_sort(labels_.begin(), labels_.end(),
                     [](const PersonLabel& a, const PersonLabel& b) {
                         return a.y < b.y;
                     });
    // Street tier only (retail's street zoom is fixed).
    if (!(ui_font && pal) || fc.cam.zoom() < 0.75f) return;
    const Rgba cbg = (*pal)[253], crule = (*pal)[213], cink = (*pal)[134];
    for (const PersonLabel& l : labels_) {
        if (l.x > fb.w || l.y > fb.h || l.x + l.w < 0 || l.y + l.h < 0)
            continue;
        const int w1 = width(l.line1), w2 = width(l.line2);
        const_cast<PersonLabel&>(l).painted = true;
        fill_rect_alpha(fb, l.x, l.y, l.w, l.h, cbg, 235);
        outline_rect(fb, l.x, l.y, l.w, l.h, 1, crule);
        // The wider line centres (0x70E340's split).
        const int x1 = w1 <= w2 ? l.x + (l.w - w1 - 6) / 2 + 3 : l.x + 3;
        const int x2 = w1 <= w2 ? l.x + 3 : l.x + (l.w - w2 - 6) / 2 + 3;
        ui_font->draw(fb, x1, l.y + 3, l.line1, cink, cs);
        ui_font->draw(fb, x2, l.y + 3 + lh, l.line2, cink, cs);
    }
}

// ---- input (part 2: moved verbatim from run()) ------------------------

std::size_t StreetScreen::selected_unit(const std::vector<std::size_t>& roster,
                                        int roster_sel) const {
    // The recode's "current selection" = the roster-selected unit
    // (the pulse-ring unit; the book command bar issues to the same
    // slot). The retail issue verbs walk the selection DROPPING dead
    // (0x38000000) / arrested (0x80) members first — the recode
    // equivalent resolves to SIZE_MAX and the armed click issues
    // nothing (silently, the retail empty-selection walk).
    // The man selected on the street first (the
    // list's first live man; the issue verbs walk the whole list).
    const std::size_t first = street_selection();
    if (first != SIZE_MAX) return first;
    if (roster.empty()) return SIZE_MAX;
    const std::size_t ei = roster[static_cast<std::size_t>(
        std::clamp(roster_sel, 0, static_cast<int>(roster.size()) - 1))];
    const auto& all = world_.entities().all();
    if (ei >= all.size()) return SIZE_MAX;
    const core::Entity& e = all[ei];
    if (!e.alive || e.arrested || e.custody) return SIZE_MAX;
    return ei;
}

void StreetScreen::arm_keys(const ActionFrame& act, PickMode& pick,
                            SimCommands& cmd, UiCues& cues) {
    // No right-press disarm - retail has no +0x1E0 writer on a right
    // press (the drag 0x736740 / 0x7079B0 leave the mode and the Order Box).
    // F1-F4 arm modes 0-3, End = mode 4 (STOP: issued immediately,
    // then auto-disarm — §2.2's per-frame issue + reset, so no
    // persistent mode-4 state exists here). Arming is unconditional
    // like the retail +0x1E0 write. Keys gate on the book like every
    // street-view key; the retail F5-F8 reader keys sit with the
    // reader.
    for (const ActionEvent& e : act.events()) {
        if (!(e.ctx & kCtxStreet)) continue;
        int m = -1;
        if (e.action == Action::ArmMode0) m = 0;
        if (e.action == Action::ArmMode1) m = 1;
        if (e.action == Action::ArmMode2) m = 2;
        if (e.action == Action::ArmMode3) m = 3;
        if (m >= 0) {
            pick = PickArmed{m};
            // The armed state shows as the retail target cursor
            // (Sprites.spr fr 21-24).
            std::printf("[armed] mode %d (%s) armed\n", m,
                        kArmedOrderModes[m].name);
        } else if (e.action == Action::StopSelection) {
            stop_selection(pick, cmd, cues);
        }
    }
}

void StreetScreen::stop_selection(PickMode& pick, SimCommands& cmd,
                                  UiCues& cues) {
    // End / 417 set mode 4; the update's then runs 0x4092B9 and
    // 0x70DA90(0) - the mode replaced and the box closed. Issued at once
    // here (retail: the next update).
    disarm(pick);
    // ArmedOrder_StopSelection 0x70D680: the dead / arrested men leave the
    // list, the stop goes to the rest, then every mark is
    // cleared and the list kept.
    const std::vector<std::size_t> men = issue_targets();
    if (!men.empty()) {
        const int hgi = human_gang_idx(world_);
        const std::size_t hg =
            hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
        // 0x70D680 -> 0x6DA370 -> 0x6DA6D0: the stop is a kind-0 dispatch, acked per head (the
        // ack reads the heads before the dispatch remakes them). (teamsched
        // round 8): the list goes as one command (SimCommands::street_stop). Was: each man's
        // orders dropped (stop_unit per man).
        cmd.street_ack(static_cast<std::uint32_t>(hg), men, core::OrderKind::GoTo);
        StreetStopCmd sc;
        sc.gang = static_cast<std::uint32_t>(hg);
        for (const std::size_t m : men) sc.men.push_back(static_cast<std::uint32_t>(m));
        cmd.street_stop(sc);
        std::printf("[armed] stop -> %zu men\n", men.size());
        cues.play(UiCue::Click);
    } else {
        std::printf("[armed] stop: no live selection\n");
    }
    select_unmark();
}

// ---- the selection list -------------

bool StreetScreen::marked(std::uint32_t id) const {
    return std::find(sel_marks_.begin(), sel_marks_.end(), id) != sel_marks_.end();
}

void StreetScreen::select_toggle(std::size_t ent) {
    // 0x70C0D0(p, 0): tag 28 (unless +0x150 & 1, a field the recode does not
    // carry), 29 or 31, not arrested (+0x84 & 0x80), not dead (+0x24 &
    // 0x38000000). A marked man (+0x84 & 0x1F000) leaves the list (its first
    // entry naming him) and is unmarked; otherwise he is appended and marked.
    if (!live_member(ent)) return;
    const std::uint32_t id = world_.entities().all()[ent].id;
    if (marked(id)) {
        for (auto it = sel_list_.begin(); it != sel_list_.end(); ++it)
            if (it->ent == ent && it->id == id) {
                sel_list_.erase(it);
                break;
            }
        std::erase(sel_marks_, id);
        return;
    }
    sel_list_.push_back({ent, id});
    sel_marks_.push_back(id);
}

void StreetScreen::select_empty() {
    sel_list_.clear();
    sel_marks_.clear();
}

void StreetScreen::select_unmark() { sel_marks_.clear(); }

std::size_t StreetScreen::street_selection() const {
    const auto& all = world_.entities().all();
    for (const SelEntry& s : sel_list_)
        if (s.ent < all.size() && all[s.ent].id == s.id && live_member(s.ent)) return s.ent;
    return SIZE_MAX;
}

std::vector<std::size_t> StreetScreen::street_selection_list() const {
    const auto& all = world_.entities().all();
    std::vector<std::size_t> out;
    for (const SelEntry& s : sel_list_)
        if (s.ent < all.size() && all[s.ent].id == s.id && live_member(s.ent) &&
            std::find(out.begin(), out.end(), s.ent) == out.end())
            out.push_back(s.ent);
    return out;
}

std::vector<std::size_t> StreetScreen::street_marked() const {
    std::vector<std::size_t> out;
    for (const std::size_t e : street_selection_list())
        if (marked(world_.entities().all()[e].id)) out.push_back(e);
    return out;
}

std::vector<std::size_t> StreetScreen::issue_targets() {
    // The issue walks (0x70C780 and its siblings): a member who is
    // dead (+0x24 & 0x38000000) or arrested (+0x84 & 0x80) is unmarked and
    // removed from the list (0x40600A). A slot reused since (another id)
    // drops out the same way.
    const auto& all = world_.entities().all();
    std::erase_if(sel_list_, [&](const SelEntry& s) {
        const bool gone = s.ent >= all.size() || all[s.ent].id != s.id || !live_member(s.ent);
        if (gone) std::erase(sel_marks_, s.id);
        return gone;
    });
    // (STAND-9): the list is the local command's +0x2DC, written only by the street
    // toggle 0x70C0D0 (never by the book's roster); every issue walk gates on its count
    // (0x70C780 L128, 0x70CB40 L128, 0x70CF00 L150, 0x70D2F0 L121, 0x70D680 L118), so an
    // empty list issues nothing - no roster fallback.
    return street_selection_list();
}

bool StreetScreen::live_member(std::size_t ent) const {
    const auto& all = world_.entities().all();
    if (ent >= all.size()) return false;
    const core::Entity& e = all[ent];
    const int hg = human_gang_idx(world_);
    // 0x70C0D0 compares 1Ch / 1Dh / 1Fh (@0x70C0DE-@0x70C0EA). The
    // gang's command object is class 30 (the recode's raw_tag-31 boss), so the
    // player never selects or orders his boss on the street.
    if (hg >= 0 && hg < 4 &&
        world_.designated_boss_index1(static_cast<std::size_t>(hg)) == ent + 1)
        return false;
    return e.kind == core::EntityKind::Person && e.alive && !e.arrested &&
           !e.custody && hg >= 0 && e.gang == hg &&
           (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31);
}

void StreetScreen::disarm(PickMode& pick) {
    pick = PickIdle{};
    box_.close();
}

void StreetScreen::esc_block() {
    box_.close();
    select_empty();
}

OrderBox::Rect StreetScreen::street_client(const FrameContext& fc) {
    const int S = fc.wnd_scale;
    return OrderBox::Rect{4 * S, WorldStripWindow::kBandH * S, fc.fb.w - 4 * S,
                          fc.fb.h - 4 * S};
}

bool StreetScreen::box_press(FrameContext& fc, const platform::InputFrame& in,
                             PickMode& pick, SimCommands& cmd,
                             UiCues& cues) {
    if (rooftop_.active() || city_plan_.active() || !box_.open()) return false;
    // 413-418 are 0x709380's press cases, past the L591 lock. The
    // press is the window's all the same (the Order Box is the street's).
    if (input_lock_) return box_.hit(in.click_x, in.click_y, fc.wnd_scale) != 0;
    const int id = box_.hit(in.click_x, in.click_y, fc.wnd_scale);
    if (id == 0) return false;
    box_hover_t_ = -1.0;   // a press dismisses the caption (0x739130)
    // 0x709380, each case after the 0x40745A click.
    if (id == OrderBox::kCancelId) {
        cues.play(UiCue::Click);
        disarm(pick);
        select_empty();   // each mark cleared, the list freed
        std::printf("[orderbox] cancel\n");
    } else if (OrderBox::press_mode(id) == 4) {
        stop_selection(pick, cmd, cues);
    } else {
        cues.play(UiCue::Click);
        const int m = OrderBox::press_mode(id);
        pick = PickArmed{m};
        std::printf("[orderbox] mode %d (%s) armed\n", m,
                    kArmedOrderModes[m].name);
    }
    return true;
}

void StreetScreen::box_frame(const platform::InputFrame& in,
                             const PickMode& pick, double dt) {
    // with the left button up and the box open, the armed mode's
    // button is the lit one (no state is ever 2 here). Past the
    // L591 lock, so the lit face holds while it is on.
    if (!box_.open()) {
        box_mode_ = -1;
    } else if (!in.lmb_down && !input_lock_) {
        box_mode_ = armed_mode_of(pick);
    }
    // The caption: the hovered id's 400 ms arm (the strip's tooltip rule).
    const int h = (rooftop_.active() || city_plan_.active())
                      ? 0
                      : box_.hit(in.mouse_x, in.mouse_y, box_scale_);
    if (h != box_hover_) {
        box_hover_ = h;
        box_hover_t_ = 0.0;
    } else if (h != 0 && box_hover_t_ >= 0.0) {
        box_hover_t_ += dt;
    }
}

void StreetScreen::camera_input(FrameContext& fc,
                                const platform::InputFrame& in, float& zoom,
                                bool mouse_reversal) {
    present::Camera& cam = fc.cam;
    const present::Framebuffer& fb = fc.fb;
    const float wheel_oldz = zoom;
    zoom *= in.zoom_mul;
    if (zoom < 0.25f) zoom = 0.25f;
    if (zoom > 4.0f) zoom = 4.0f;
    cam.set_zoom(zoom);
    // QoL: the wheel zoom anchors at the CURSOR — the
    // world point under the pointer stays put (the modern
    // wheel contract; the wheel itself is already a recode
    // addition, so no retail semantic moves). The flip view
    // negates both screen axes (world_to_screen), so
    // the anchor term carries the same negation. Keyboard
    // zoom (if any) and the clamped bounds are unchanged;
    // clamp_camera keeps the focus legal.
    if (zoom != wheel_oldz && in.mouse_x >= 0.0f && in.mouse_y >= 0.0f &&
        in.mouse_x < static_cast<float>(fb.w) &&
        in.mouse_y < static_cast<float>(fb.h)) {
        const float fd2 = cam.flipped() ? -1.0f : 1.0f;
        const float k = 1.0f / wheel_oldz - 1.0f / zoom;
        cam.set_focus(
            cam.x() + fd2 * (in.mouse_x - static_cast<float>(fb.w) * 0.5f) * k,
            cam.y() + fd2 * (in.mouse_y - static_cast<float>(fb.h) * 0.5f -
                             cam.centre_dy()) *
                          k);
    }
    // SP_MOUSE "Mouse Reversal" (I6): invert the drag-pan axes.
    const float rev = mouse_reversal ? -1.0f : 1.0f;
    // The flipped view negates both screen axes
    // relative to world axes (Camera::world_to_screen mirrors
    // the offset), so the raw screen-space pan deltas from
    // drag/arrow input need the same negation - otherwise the
    // grabbed point runs AWAY from the drag. This was the one
    // flip interaction path without the transform (pick and
    // wheel zoom are compensated).
    const float fdir = cam.flipped() ? -1.0f : 1.0f;
    cam.set_focus(cam.x() + rev * fdir * in.pan_x / zoom,
                  cam.y() + rev * fdir * in.pan_y / zoom);
}

void StreetScreen::watch_person(std::size_t who, PickMode& pick) {
    // 0x708470 (and C3 LABEL_43): 0x752820 opens his watch window (a
    // second press on the same man opens no second one; with ten open the oldest is
    // retargeted: WatchWindows::open); then, for a live rank man who is marked while he is
    // the only man marked (gang +0x328 == 1), the selection is emptied and 0x70DA90(0)
    // closes the Order Box and disarms (mode := -1).
    const auto& all = world_.entities().all();
    if (who >= all.size()) return;
    if (hooks_.open_watch) hooks_.open_watch(who);
    if (own_live_rank_man(who) && marked(all[who].id) && street_marked().size() == 1) {
        select_empty();
        disarm(pick);
    }
}

void StreetScreen::issue_on_person(std::size_t victim, PickMode& pick, SimCommands& cmd,
                                   UiCues& ui_cues) {
    // ArmedOrder_IssueOnTarget 0x70C6D0 for modes 0-2 (the caller routed your own live rank
    // men elsewhere).
    const int armed_mode = armed_mode_of(pick);
    if (armed_mode < 0 || armed_mode > 2) return;
    const auto& all = world_.entities().all();
    if (victim >= all.size()) return;
    const core::Entity& t = all[victim];
    const int hgi = human_gang_idx(world_);
    core::GangCommands cmds{};
    for (std::size_t g = 0; g < world_.gang_slots(); ++g) cmds[g] = world_.designated_boss_index1(g);
    const int tcls = core::person_class(t, static_cast<std::uint32_t>(victim) + 1, &cmds);
    const game::ArmedGate gate = game::armed_target_gate(t, tcls, hgi);
    if (gate == game::ArmedGate::Ignore) return;   // L54: no beep, no disarm, no order
    if (gate == game::ArmedGate::Deny) {           // 0x6ABA30: an unmarked civilian
        ui_cues.play(ui::UiCue::Invalid);
        std::printf("[armed] deny: unmarked civilian (entity %zu)\n", victim);
        return;
    }
    const std::vector<std::size_t> men = issue_targets();
    if (men.empty()) {
        // No live selection: 0x70C780 builds and hands over its order only with the street
        // list non-empty (the +0x2DC count; likewise 0x70CB40 / 0x70CF00 / 0x70D2F0 / 0x70D680),
        // but its caller 0x70C6D0 (class 0x10..0x24 -> verb by mode ->
        // `return 0x4049F8(0)` = 0x70DA90(0)) ends every valid click in the disarm: nothing issues,
        // no cue, and the pick goes idle with the Order Box closed.
        std::printf("[armed] no live selection - nothing issued, disarmed\n");
        disarm(pick);
        return;
    }
    const ArmedOrderMode& am = kArmedOrderModes[static_cast<std::size_t>(armed_mode)];
    core::Order o;
    o.kind = am.kind;
    o.dest_col = t.fine_col;
    o.dest_row = t.fine_row;
    o.target_id = t.id;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    finish_issue(o, men, am, pick, cmd, ui_cues);
}

void StreetScreen::finish_issue(const core::Order& o, const std::vector<std::size_t>& men,
                                const ArmedOrderMode& am, PickMode& pick, SimCommands& cmd,
                                UiCues& ui_cues) {
    const int hgi = human_gang_idx(world_);
    const std::size_t hg = hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
    // / (teamsched round 8): 0x6DA370 hands the order to the
    // whole list - grouped by crew head (a tag-29 man's +0xBC, else himself; a hood with no head
    // gets nothing) and dispatched once per head with his selected crew (0x404E35 = 0x6DA6D0:
    // the group's meeting, the new leader's order copy, the regroup walk back when it is done).
    // One command (SimCommands::street_group_order, ids 10-13). PLANNING keeps the recode's
    // week-plan routing per man inside it. Was: the same order issued to each listed man.
    // 0x6DA6D0 the ack, once per crew head, read before the dispatch
    // remakes the heads.
    cmd.street_ack(static_cast<std::uint32_t>(hg), men, o.kind);
    StreetGroupCmd gc;
    gc.gang = static_cast<std::uint32_t>(hg);
    gc.order = o;
    // GitHub #20: every street verb marks its order aggressive, the card's Priority (+8 |= 2: Kill
    // 0x70C780 @0x70CA65, Assault 0x70CB40 @0x70CE24, Tail 0x70CF00 @0x70D21F, Go To 0x70D2F0
    // @0x70D5B0; the network's 0x489300 @0x48937C too). 0x6DA6D0 copies it into the man's order
    // +0xC (@0x6DBA9E), where the odds 0x4CA9D0 take one off: without it every crew ran from even
    // numbers.
    gc.order.flags |= core::kOrderAggressive;
    for (const std::size_t m : men) gc.men.push_back(static_cast<std::uint32_t>(m));
    cmd.street_group_order(gc);
    std::printf("[armed] %s -> %zu men target %u dest %u,%u%s\n", am.name, men.size(),
                o.target_index1, o.dest_col, o.dest_row, world_.planning() ? " (planned)" : "");
    ui_cues.play(ui::UiCue::Click);
    // The issue tail (0x70C780): every mark cleared, the list kept; then 0x70DA90(0).
    select_unmark();
    disarm(pick);
}

bool StreetScreen::label_press(FrameContext& ctx, const platform::InputFrame& in,
                               PickMode& pick, SimCommands& cmd,
                               UiCues& ui_cues) {
    // 0x708470 C2/C3: a fresh press inside a painted label rect (clamped at 0,
    // inclusive on all four edges, the LAST record that matches wins)..
    (void)ctx;
    if (input_lock_ || rooftop_.active() || city_plan_.active() || rotate_armed(pick))
        return false;   // the rotate pivot press takes the click before the handler
    std::size_t hit = SIZE_MAX;
    for (std::size_t k = 0; k < labels_.size(); ++k) {
        const PersonLabel& l = labels_[k];
        if (!l.painted) continue;
        const int lx = std::max(l.x, 0), ly = std::max(l.y, 0);
        if (in.click_x >= static_cast<float>(lx) && in.click_y >= static_cast<float>(ly) &&
            in.click_y <= static_cast<float>(ly + l.h) &&
            in.click_x <= static_cast<float>(lx + l.w))
            hit = k;
    }
    if (hit == SIZE_MAX) return false;
    const std::size_t who = labels_[hit].ent;
    const auto& all = world_.entities().all();
    if (who >= all.size()) return false;
    const int mode = armed_mode_of(pick);   // -1 unarmed
    core::GangCommands cmds{};
    for (std::size_t g = 0; g < world_.gang_slots(); ++g) cmds[g] = world_.designated_boss_index1(g);
    const int cls = core::person_class(all[who], static_cast<std::uint32_t>(who) + 1, &cmds);
    const bool rank = cls >= 26 && cls <= 31;
    const int hg = human_gang_idx(world_);
    bool watch = true;
    if (rank && marked(all[who].id)) {
        watch = true;   // the window, after emptying a lone selection
    } else if (rank) {
        watch = mode == -1 || mode == 3 || all[who].gang == hg;   // L197
    } else {
        watch = mode == -1 || mode == 3;                          // L203
    }
    if (watch) {
        if (rank && marked(all[who].id) && street_marked().size() == 1) {
            select_empty();   // the selection emptied, 0x70DA90(0)
            disarm(pick);
        }
        if (hooks_.open_watch) hooks_.open_watch(who);   // LABEL_43: 0x752820, no swallow
        return true;
    }
    issue_on_person(who, pick, cmd, ui_cues);   // L207: 0x70C6D0(Block)
    return true;
}

bool StreetScreen::armed_click(FrameContext& ctx,
                               const platform::InputFrame& in, PickMode& pick,
                               float zoom, SimCommands& cmd,
                               UiCues& ui_cues, bool dbl) {
    (void)zoom;   // the pick no longer scales a radius
    if (!pick_armed(pick)) return true;   // Nothing armed
    if (input_lock_) return true;   // SP1: the client press is past L591
    // Armed clicks consume the world click. Retail routes
    // client clicks through the armed machines first (rotate pivot block
    // @0x70A0CB; armed orders 0x708470 -> ArmedOrder_IssueOnTarget
    // 0x70C6D0); the frame driver calls this only for an unclaimed press
    // with a pick armed (the retail hit-9 gate).
    const present::Framebuffer& fb = ctx.fb;
    const present::Camera& cam = ctx.cam;
    const core::World& world = world_;
    const auto pick_cell = [&](float px, float py,
                               const present::Framebuffer& pfb,
                               const present::Camera& pcam, int& cfc,
                               int& cfr) -> bool {
        return view->pick_cell(px, py, pfb, pcam, cfc, cfr);
    };
    const int armed_mode = armed_mode_of(pick);
    if (rotate_armed(pick)) {
        // §7 pivot pick: clicked cell -> its 5x5 block centre
        // (96*(c - c%5) + 240 map px per axis = cell c-c%5+2),
        // scroll target x quantised &~3, glide + pending flip
        // armed, input modal from the next frame.
        int fc = 0, fr = 0;
        // The rotate pivot is the plain ground-plane map point / 96
        // (0x709380 @0x70A0E8-0x70A12F: 0x7381B0 then `idiv 96`, C truncation) with
        // no bounds test (a press off the map still glides) and no facade or
        // building pick - 0x7381B0 reads no grid, no building, no tile art.
        view->screen_to_fine(in.click_x, in.click_y, fb, cam, fc, fr);
        {
            int bc = 0, br = 0;
            rotate_pivot_cell(fc, fr, bc, br);
            // The block centre's map point (96 (c - c%5) + 240 per
            // axis) through map_to_view - the old anchor + (48, 16) sat 48 px
            // left of and 65 px below it.
            float vx = 0.0f, vy = 0.0f;
            present::IsoView::cell_centre_view(bc, br, vx, vy);
            PickGlide glide;
            glide.tx = static_cast<int>(vx) & ~3;
            glide.ty = static_cast<int>(vy);
            glide.cx = static_cast<int>(cam.x()) & ~3;
            glide.cy = static_cast<int>(cam.y());
            glide.acc = 0.0;
            glide.pending_flip = true;
            // The click consumes the arm: Rotate -> Glide.
            pick = glide;
            // No click cue - @0x70A0CB-0x70A1C9 makes no 0x739130 call.
            std::printf("[rotate] pivot cell %d,%d block %d,%d "
                        "glide %d,%d -> %d,%d\n",
                        fc, fr, bc, br, glide.cx, glide.cy,
                        glide.tx, glide.ty);
        }
    } else {
        // Armed order. Modes 0-2 take PERSON targets: the sprite under the press
        // (0x708470 L230) through the 0x70C6D0 gate (target_gate.h armed_target_gate,
        // The class byte and, for a class-16 civilian, the witness / tip marks
        // for the local gang - no identity, gang or on-map test); your own live rank men
        // are selected instead. Mode 3 takes the CELL.
        // A valid issue DISARMS and closes the Order Box -
        // 0x70C6D0 ends in 0x70DA90(0), and the mode-3 cell issue reaches
        // 0x708470 LABEL_152's 0x70DA90(0); invalid targets deny-beep
        // (0x408C01 returns first) and stay armed.
        const ArmedOrderMode& am = kArmedOrderModes[
            static_cast<std::size_t>(armed_mode)];
        bool issued = false;
        bool denied = false;
        core::Order o;
        o.kind = am.kind;
        // The men the issue goes to (the street list, else the
        // roster fallback); `lead` stands for them in the person pick's skip.
        const std::vector<std::size_t> men = issue_targets();
        const std::size_t lead = men.empty() ? SIZE_MAX : men.front();
        if (am.cell_target) {
            int fc = 0, fr = 0;
            // Off the facade / ground pick, retail's mode 3 takes
            // the pointer's map point / 96 (truncating) and tests only the
            // grid bounds (0x708470, the v61[120] == 3 arm), so the strip up
            // to one cell off the top / left edge targets the edge cell.
            bool on_map = pick_cell(in.click_x, in.click_y, fb, cam, fc, fr);
            if (!on_map && world.grid()) {
                view->screen_to_fine(in.click_x, in.click_y, fb, cam, fc, fr);
                on_map = fc >= 0 && fr >= 0 &&
                         fc < static_cast<int>(world.grid()->fine_width()) &&
                         fr < static_cast<int>(world.grid()->fine_height());
            }
            if (on_map) {
                o.dest_col = static_cast<std::uint16_t>(fc);
                o.dest_row = static_cast<std::uint16_t>(fr);
                issued = lead != SIZE_MAX;
            } else {
                denied = true;
            }
        } else {
            // Person pick: the sprite under the press (0x5C6010) - no skip of
            // the listed man (0x708470 has none) and nothing under the press is silent
            // (`if (mode != 3) return`, no beep, no disarm).
            const std::size_t victim = person_at(ctx, in.click_x, in.click_y);
            if (victim == SIZE_MAX) return true;
            // The label list is emptied.: one of your live rank men is
            // SELECTED whatever the armed mode (Ctrl keeps the list); the mode stays armed
            // and 0x70C6D0 never sees him. A single press then only labels him
            // (the whole press); the double-click latch opens his
            // watch window instead.
            clear_labels();
            if (own_live_rank_man(victim)) {
                select_press(ctx, victim, in.click_x, in.click_y, in.ctrl);
                if (dbl) watch_person(victim, pick);
                else show_label(victim);
                return true;
            }
            if (!dbl) {
                show_label(victim);   // one label, nothing else - never an order
                return true;
            }
            // the double click on anyone but your own live rank man -> 0x70C6D0.
            issue_on_person(victim, pick, cmd, ui_cues);
            return true;
        }
        if (issued) {
            finish_issue(o, men, am, pick, cmd, ui_cues);
        } else if (denied) {
            ui_cues.play(ui::UiCue::Invalid);   // deny beep 0x408C01
        } else {
            // A valid target with nobody on the street list - the verb's walk
            // issues nothing (0x70C780 L128), no beep, but the click still ends in
            // 0x70DA90(0) (0x70C6D0 0x708470 LABEL_152): the pick goes idle and
            // the Order Box closes.
            std::printf("[armed] no live selection - click disarms\n");
            select_unmark();
            disarm(pick);
        }
    }
    return true;
}

void StreetScreen::world_click(FrameContext& ctx,
                               const platform::InputFrame& in, ChipState& chip,
                               BizPopupWindow& popup, bool qa_diag, bool dbl) {
    // The client press (hit 9) is past 0x709380's L591 lock.
    if (input_lock_) return;
    const present::Framebuffer& fb = ctx.fb;
    const present::Camera& cam = ctx.cam;
    const core::World& world = world_;
    const auto pick_cell = [&](float px, float py,
                               const present::Framebuffer& pfb,
                               const present::Camera& pcam, int& cfc,
                               int& cfr) -> bool {
        return view->pick_cell(px, py, pfb, pcam, cfc, cfr);
    };
    const WorldQueries& wq = wq_;
    const data::EconomicsTable* econ = playing_economics(world, assets_);
    const auto& tip_font = assets_.tip_font;
    const auto& ui_font = assets_.ui_font;
    Selection& sel = ctx.sel;
    auto& biz = popup.state;
    // 0x709380: this press anchors the drag box (0x765920).
    box_armed_ = !rooftop_.active() && !city_plan_.active();
    box_live_ = false;
    box_x0_ = box_x1_ = in.click_x;
    box_y0_ = box_y1_ = in.click_y;
    // 0x708470: a live chip takes the press first; else a drawn
    // person under it comes before the cell (the sprite owner) -
    // his label, and the cell is not picked.
    if (!(chip.active && ui::point_in_rect(in.click_x, in.click_y, chip.x,
                                           chip.y, chip.w, chip.h)) &&
        person_click(ctx, in.click_x, in.click_y, in.ctrl, dbl))
        return;
    // Two-click open (0x754420): chip hit or same-cell re-click
    // opens the popup; a fresh cell arms the chip.
    bool open_popup = false;
    int fc = 0, fr = 0;
    if (chip.active && ui::point_in_rect(in.click_x, in.click_y, chip.x, chip.y, chip.w, chip.h)) {
        fc = chip.fc;                 // chip acts as a button
        fr = chip.fr;
        open_popup = true;
    } else if (!pick_cell(in.click_x, in.click_y, fb, cam, fc,
                          fr)) {
        popup.close_window(sel);   // B106: a new wage is kept, as by the window's own close box (0x6B0700)
        chip.active = false;
    } else if (chip.active && fc == chip.fc && fr == chip.fr) {
        open_popup = true;            // re-click latch 0x7B3B78
    } else if (econ) {
        // The name label (0x708470 -> 0x708EA0): the place by its type, "Unknown" only for an illegal
        // business or a block's middle lot the gang does not know; plain ground (type 0) has none.
        const core::Cell* kc = world.grid()->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
        if (kc) kc = game::resolve_master(*world.grid(), *kc);
        if (kc && static_cast<std::int8_t>(kc->kind_code) > 0) {
            std::string label = wq.biz_ours(kc) ? wq.cell_get_name(*kc) : wq.rooftop_chip_text(*kc);
            // Size with the same tooltip font the chip draws in.
            const SprFont* cf =
                tip_font ? &*tip_font
                         : (ui_font ? &*ui_font : nullptr);
            const int tw = hud_text_width(cf, label, 2);
            const int lh = hud_line_height(cf, 2);
            chip.w = tw + 12;
            chip.h = lh + 8;
            chip.x = std::clamp(
                static_cast<int>(in.click_x) - chip.w / 2, 0,
                std::max(0, fb.w - chip.w));
            chip.y = std::clamp(
                static_cast<int>(in.click_y) - chip.h - 5, 0,
                std::max(0, fb.h - chip.h));
            chip.fc = fc;
            chip.fr = fr;
            chip.label = std::move(label);
            chip.expire = 4.0;        // the 4000 ms deadline
            chip.active = true;
        } else {
            popup.close_window(sel);   // B106
            chip.active = false;
        }
    }
    if (open_popup && econ) {
        auto info = make_cell_info(*world.grid(), *econ, fc, fr,
                                   world.economy());
        if (info) {
            // QA diagnostic (script runs only): the resolved
            // pick + its knownness state.
            if (qa_diag) {
                const core::Cell* dbg = world.grid()->at(
                    static_cast<std::uint32_t>(fc),
                    static_cast<std::uint32_t>(fr));
                const core::Cell* dbgm =
                    dbg ? game::resolve_master(*world.grid(), *dbg)
                        : nullptr;
                std::printf(
                    "[qa] inspect %d,%d -> master %u,%u type %u "
                    "mask %u\n",
                    fc, fr, dbgm ? dbgm->fine_col : 0,
                    dbgm ? dbgm->fine_row : 0,
                    dbgm ? dbgm->type : 0,
                    dbgm ? dbgm->known_mask : 0);
            }
            popup.save_wage_page(sel);   // BIZ-02: the old window goes (0x6B0700)
            sel.active = true;
            sel.fc = fc;
            sel.fr = fr;
            sel.info = *info;
            sel.location = world.location_text(fc, fr);
            // Fresh target: any pending rate/confirm page is
            // discarded (the original destroys + re-creates
            // the panel).
            biz.mode = 1;
            biz.confirm_text.clear();
        } else {
            popup.save_wage_page(sel);
            sel.active = false;
        }
        chip.active = false;
    }
}

void StreetScreen::view_input(FrameContext& fc, const ActionFrame& act,
                              platform::InputFrame& in, bool book_open,
                              bool playing, bool window_hit, double dt, bool dbl, bool over_window) {
    for (int b = 0; b < 2; ++b) {
        const bool down = b == 0 ? in.lmb_down || in.clicked : in.rmb_down;
        if (down && !btn_down_[b]) btn_window_[b] = over_window || (b == 0 && window_hit);
        if (!down) btn_window_[b] = false;
        btn_down_[b] = down;
    }
    const present::Framebuffer& fb = fc.fb;
    const int kWndScale = fc.wnd_scale;
    // Space swaps the full-screen view (street 0x709380 ->
    // the Rooftop on the camera point; Rooftop 0x754E30 ->
    // the Street at the view centre). While the Rooftop is up it
    // owns the client: a 104-armed press opens the Street on the
    // footprint centre (0x753FD0), the drag pans it (0x753C80), and
    // the street machines below never see the frame's pointer.
    // Insert forces 102 on the street / Rooftop
    // (byte_8FCCE2: 0x709380 L402 / 0x754E30 L157); on the plan,
    // Home / PgUp arm the rooftop / street footprint (0x4EC770).
    // The plan has no Space swap.
    if (!book_open && playing) {
        if (!city_plan_.active() &&
            act.fired(Action::CityPlanKey, kCtxStreet))
            hooks_.open_city_plan();
        else if (city_plan_.active() &&
                 act.fired(Action::FootprintRooftopKey, kCtxStreet))
            city_plan_.toggle_footprint(true);
        else if (city_plan_.active() &&
                 act.fired(Action::FootprintStreetKey, kCtxStreet))
            city_plan_.toggle_footprint(false);
    }
    if (!book_open && playing && !city_plan_.active() &&
        act.fired(Action::ViewSwap, kCtxStreet)) {
        if (rooftop_.active()) {
            int wx = 0, wy = 0;
            rooftop_.centre_world(fb.w, fb.h, kWndScale, wx, wy);
            hooks_.close_rooftop(wx, wy);
        } else {
            hooks_.open_rooftop();
        }
    }
    // The kind windows' held ids / thumb drag (0x6FF460) and the focused edit
    // box's keys (0x5FAAF0 -> message 9 -> the typed search 0x544350).
    const auto legend_update = [&](LegendWindows& lw) {
        lw.tick(in.lmb_down, in.mouse_x, in.mouse_y, kWndScale);
        if (!lw.has_keyboard()) return;
        std::vector<book::EditKey> eks;
        for (const platform::Key k : in.keys) {
            book::EditKey ek{};
            if (book::edit_key_from(k, ek)) eks.push_back(ek);
        }
        lw.type(in.text, in.backspace, eks, in.enter);
    };
    if (city_plan_.active() && !book_open) {
        // LEGEND-BOOK: a press on a legend window is the window's; while it is held the plan's
        // pointer is off the map.
        const bool on_list = !input_lock_ && !window_hit && in.clicked &&
                             city_plan_.legends.click(in.click_x, in.click_y, kWndScale);
        if (on_list) {
            in.clicked = false;
            plan_list_press_ = true;
        }
        if (!input_lock_) legend_update(city_plan_.legends);
        // 0x4EC770's label press is past its L151 lock; the armed-footprint
        // press (0x4EB9C0) runs before that gate, so it stays live at 8X / 10X.
        if (in.clicked && !window_hit && world_.grid() &&
            (!input_lock_ || city_plan_.footprint_armed())) {
            int wx = 0, wy = 0;
            const auto pr = city_plan_.click(*world_.grid(), in.click_x,
                                             in.click_y, kWndScale, wx, wy,
                                             input_lock_);
            if (pr == CityPlanWindow::Press::OpenStreet)
                hooks_.leave_city_plan(false, wx, wy);
            else if (pr == CityPlanWindow::Press::OpenRooftop)
                hooks_.leave_city_plan(true, wx, wy);
        }
        if (!city_plan_.legends.has_keyboard()) city_plan_.scroll(in.held_pan_x, in.held_pan_y, kWndScale);
        if (city_plan_.active() && world_.grid())
            city_plan_.tick(*world_.grid(), dt, in.mouse_x, in.mouse_y,
                            in.rmb_down && !btn_window_[1], fb.w, fb.h, kWndScale,
                            in.lmb_down && !plan_list_press_ && !btn_window_[0]);
        if (!in.lmb_down) plan_list_press_ = false;
        in.clicked = false;
        in.right_clicked = false;
        in.pan_x = 0.0f;
        in.pan_y = 0.0f;
        in.zoom_mul = 1.0f;
    }
    if (rooftop_.active() && !book_open) {
        // 0x754E30's client press is past its L406 lock. The
        // armed-footprint press (> 0x40150A = 0x753FD0) runs before that lock, so it
        // stays live at 8X / 10X, as the City Plan's 0x4EB9C0 does.
        if (in.clicked && !window_hit && (!input_lock_ || rooftop_.footprint_armed())) {
            int wx = 0, wy = 0;
            if (!input_lock_ && rooftop_.legends.click(in.click_x, in.click_y, kWndScale)) {
                in.clicked = false;
            } else if (rooftop_.click(in.click_x, in.click_y, kWndScale, wx, wy))
                hooks_.close_rooftop(wx, wy);
        }
        if (!input_lock_) legend_update(rooftop_.legends);
        // B04: the client press is past the L406 lock; a window, a legend or the armed footprint takes its own first.
        if (rooftop_.active() && world_.grid()) {
            const auto name = [&](int fc_, int fr_) -> std::string {
                const core::Cell* c = world_.grid()->at(static_cast<std::uint32_t>(fc_), static_cast<std::uint32_t>(fr_));
                const core::Cell* m = c ? game::resolve_master(*world_.grid(), *c) : nullptr;
                return m && static_cast<std::int8_t>(m->kind_code) > 0 ? wq_.rooftop_chip_text(*m) : std::string();
            };
            int bc = 0, br = 0;
            if (rooftop_.plate_input(*world_.grid(), in.clicked ? in.click_x : in.mouse_x,
                                     in.clicked ? in.click_y : in.mouse_y, kWndScale, in.lmb_down || in.clicked,
                                     in.clicked && !window_hit && !input_lock_, dbl, name, bc, br) &&
                hooks_.open_business)
                hooks_.open_business(bc, br);
        }
        if (!rooftop_.legends.has_keyboard()) rooftop_.scroll(in.held_pan_x, in.held_pan_y, kWndScale);
        if (rooftop_.active() && world_.grid())
            rooftop_.tick(*world_.grid(), dt, in.mouse_x, in.mouse_y,
                          in.rmb_down && !btn_window_[1], fb.w, fb.h, kWndScale);
        in.clicked = false;
        in.right_clicked = false;
        in.pan_x = 0.0f;
        in.pan_y = 0.0f;
        in.zoom_mul = 1.0f;
    }
}

void StreetScreen::view_swap(const FrameContext& fc, const platform::InputFrame& in,
                             PickMode& pick) {
    const bool up = !rooftop_.active() && !city_plan_.active();
    if (up == street_up_) return;
    street_up_ = up;
    if (!up) {
        // 0x707460: with the selection list non-empty (+0x2E8, the list's own
        // count), this[103] / [104] / [120] go to dword_9008C8 / 9008CC /
        // 9008BC. The window then dies: its box, its armed mode (this[120];
        // a rotate arm or glide is left alone), the label list +0x1D0, the
        // drag box and the team-key cycles +0x1F4.
        if (!sel_list_.empty()) {
            saved_box_x_ = box_.x();
            saved_box_y_ = box_.y();
            saved_mode_ = armed_mode_of(pick);
        }
        box_.close();
        box_mode_ = -1;
        if (armed_mode_of(pick) >= 0) pick = PickIdle{};
        clear_labels();
        box_armed_ = box_live_ = false;
        for (int& c : team_cycle_) c = 0;
        return;
    }
    // 0x7073D0 (the new window's re-layout): only while the list is not
    // empty, 0x70DA90(1) at the mouse, then x / y / the mode from the saved
    // values (a saved x of -1 leaves the box closed again).
    if (sel_list_.empty()) return;
    box_scale_ = fc.wnd_scale;
    box_.size_from(assets_, fc.wnd_scale);
    box_.open_at(static_cast<int>(in.mouse_x), static_cast<int>(in.mouse_y),
                 street_client(fc),
                 hooks_.clock_rect ? hooks_.clock_rect() : OrderBox::ClockRect{}, fc.fb.w);
    box_.place(saved_box_x_, saved_box_y_);
    // Modes 0..3 are the F1-F4 arms; 4 (Flee) is the recode's at-once stop,
    // never left standing, and -1 is none.
    if (saved_mode_ >= 0 && saved_mode_ <= 3)
        pick = PickArmed{saved_mode_};
    else if (armed_mode_of(pick) >= 0)
        pick = PickIdle{};
}

void StreetScreen::reset() {
    sel_list_.clear();
    sel_marks_.clear();
    pick_.clear();
    box_.close();
    box_mode_ = -1;
    box_hover_ = 0;
    box_hover_t_ = 0.0;
    clear_labels();
    box_armed_ = box_live_ = false;
    for (int& c : team_cycle_) c = 0;
    street_up_ = true;
    saved_box_x_ = saved_box_y_ = saved_mode_ = 0;
    cheat_pos = 0;
}

void StreetScreen::glide_step(PickMode& pick, double dt,
                              present::Camera& cam) {
    // Exponential ease-out toward the pivot block centre, stepped at
    // the retail per-present cadence (a 60 Hz accumulator - vsync'd
    // retail stepped once per present; dt-scaling keeps the speed on
    // high-refresh displays). Per axis step = (|remaining|>>2)+1 px,
    // x floored at 4 px and quantised &~3 (armed_orders.h, exact).
    // Rendering and the sim continue - it is just a fast scroll with
    // input eaten (the frame driver's modal gate). At arrival (0x707FAD)
    // the pending flip toggles; the recode camera's focus is a NORMAL-
    // frame world point in both modes, so the retail scroll remap
    // (0x4045A7 -> 0x738070 with the OLD flag) is inherent in
    // set_flipped - the pivot block stays centred through the
    // toggle, and the pan negation composes untouched (it
    // reads cam.flipped() per frame).
    PickGlide* gl = std::get_if<PickGlide>(&pick);
    if (!gl) return;
    PickGlide g = *gl;   // the flight's working copy
    bool arrived = false;
    g.acc += dt;
    int steps = static_cast<int>(g.acc * 60.0);
    g.acc -= static_cast<double>(steps) / 60.0;
    // Stall guard: after a long hitch, burst at most 8 steps so
    // the flight stays visible (never a teleport).
    if (steps > 8) steps = 8;
    while (steps-- > 0 && !arrived) {
        const int dx = g.tx - g.cx;
        const int dy = g.ty - g.cy;
        if (dx != 0) {
            const int s = glide_step_x(dx < 0 ? -dx : dx);
            g.cx += dx < 0 ? -s : s;
        }
        if (dy != 0) {
            const int s = glide_step_y(dy < 0 ? -dy : dy);
            g.cy += dy < 0 ? -s : s;
        }
        if (g.cx == g.tx && g.cy == g.ty) {
            arrived = true;
            if (g.pending_flip) {
                g.pending_flip = false;
                cam.set_flipped(!cam.flipped());
                std::printf("[rotate] arrived %d,%d - flip -> "
                            "%s\n",
                            g.tx, g.ty,
                            cam.flipped() ? "FLIPPED" : "NORMAL");
            }
        }
    }
    cam.set_focus(static_cast<float>(g.cx), static_cast<float>(g.cy));
    if (arrived)
        pick = PickIdle{};
    else
        *gl = g;
}

// The Esc ladder's PickMode verb (moved verbatim).
void StreetScreen::cancel_pick(PickMode& pick) {
    pick = PickIdle{};
    std::printf("[armed] disarmed (esc)\n");
}

// The street's session keys, moved verbatim from the frame driver.
void StreetScreen::session_keys(const ActionFrame& act,
                                const platform::InputFrame& in,
                                bool book_open, bool autoplay,
                                present::IsoView* view_ptr,
                                SimCommands& cmd) {
    const core::World& world = world_;
    // Clock speed input (0x74E2C0): `]`/`.` step up, `[`/`,` step
    // down (the recode +/- pair is gone). All clock input
    // is disabled while the management book is up.
    if (!book_open) {
        const int speed_step = act.count(Action::SpeedUp, kCtxStreet) -
                               act.count(Action::SpeedDown, kCtxStreet);
        if (speed_step)
            cmd.set_speed(
                {world.scheduler().speed_level() + speed_step});
    }
    // (2.12): the LMB+RMB chord. The main tick
    // 0x62D850 calls 0x74E470 while dword_7B3B70 (LMB held) AND
    // dword_7B3B74 (RMB held) and the speed byte city+0x16D8 >= 5
    // (multipliers 8/10 = levels 3/4); single-player 0x74E470 sets
    // the speed index ctrl+0x50 = 0 and the byte = 1 (1X). No
    // book / window gate in retail. Not in autoplay soaks (the
    // msg_reader arrival-slam precedent: they hold fast-forward).
    if (act.fired(Action::SpeedSlam) && !autoplay &&
        world.scheduler().tick_scale() >= 5)
        cmd.set_speed({0});
    // The retail P pause key (0x709380: DIK 0x19 -> 0x46AF90),
    // street-only (the binding's ctx). The recode Space
    // pause is gone — retail's street Space swaps street/rooftop
    // view (0x709380 DIK 0x39), the view builds; until then
    // the street Space is unbound (the book map keeps its Space).
    for (int n = act.count(Action::PauseToggle,
                           book_open ? kCtxBook : kCtxStreet);
         n > 0; --n)
        cmd.set_paused({!world.scheduler().paused()});
    // No R / G outcome restarts. Retail ends the session at the outcome (0x72C570)
    // and returns to the shell; "play this city again" / "new city" exist only as Game
    // Options verbs in a live session (0x7047D0 / 0x7045F0).
    // The cheat matcher (see the state block) — the retail
    // 0x62D850 gate ran only while no chat line owned the queue;
    // the recode gates on the book the same way. Uppercase only,
    // exactly the shipped table.
    if (!book_open)
        for (char kc : in.text) {
            if (kc == kCheatHanson[cheat_pos]) {
                if (kCheatHanson[++cheat_pos] == '\0') {
                    cheat_pos = 0;
                    const int hgi = human_gang_idx(world);
                    if (hgi >= 0) {
                        cmd.cheat_cash(
                            {static_cast<std::uint32_t>(hgi), 50000});
                        if (hooks_.cheat_used) hooks_.cheat_used();
                        std::printf("[cheat] I LOVE HANSON: "
                                    "treasury set to $50,000\n");
                    }
                }
            } else {
                cheat_pos = 0;   // 0x62D850: plain reset on miss
            }
        }
    // The recode T (territory overlay) and F (rotate arm)
    // keys are gone — no retail hotkey exists for either (§9);
    // retail reaches them through the street strip (layer bit
    // 0x800 / widget 108, the strip actions above).
    {
        // The retail B "lower buildings" key
        // (0x709380 DIK 0x30), driving the recode's cut-away wedge,
        // street-only (the binding's ctx). The recode V
        // alias is gone.
        const bool vt = act.fired(Action::ViewToggle,
                                  book_open ? kCtxBook : kCtxStreet);
        if (vt) {
            // View button: rooftop <-> cut-away ("see inside") wedge.
            view_ptr->set_cutaway(!view_ptr->cutaway());
        }
    }
}

}  // namespace goc::game::ui
