#include "game/ui/book/map_page.h"
#include "game/playing_tables.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/strip_hit.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/session.h"
#include "game/setup_cover.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/area_band.h"
#include "game/ui/plan_overlays.h"
#include "game/ui/book_map.h"
#include "game/cell_info.h"
#include "game/ui/book_tables.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/verb_picker.h"
#include "game/ui/hud_style.h"
#include "game/ui/press_label.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "game/ui/world_strip.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

namespace {
// A strip item's widget: the strip's base x, its t1 row, the 640-design size.
WidgetRect strip_item(const PageSpace& ps, const ui::B& base, int i) {
    const int bx = ps.hi ? base.x8 : base.x6;
    const int by = ps.hi ? base.y8 : base.y6;
    const int dy = ps.hi ? ui::kMapStripY8[i] : ui::kMapStripY[i];
    return {ps.ox + static_cast<int>(static_cast<float>(bx) * ps.s),
            ps.oy + static_cast<int>(static_cast<float>(by + dy) * ps.s),
            ps.W(40), ps.W(28)};
}

// U8: the armed kind's pick set over the fine grid (row-major fw*fh), the one
// mask the blue overlay and the area pick share (game::pick_cell_ok; the
// 0x755FF0 eligibility plane). Person verbs keep stage_cell_ok here (Intimidate's
// area toggles through it as before); Employ Police takes every cell.
// (U11.1): Recruit's plane is the card class's (0x5B10E0 swaps it).
// U12 item 4 (0x5AB500 @0x5AC3ED-0x5AC52E): Buy Premises
// stages a cell of the planning phase's +0xFC mask - a type 1..10 master the
// human does not hold, of vt+0x40 category 0 / 1 / 2 / 7 / 9 (a Lot among
// them), within 0x5B05E0's reach of the human's blocks (game/setup_cover.h).
// No settle-contract conjunct (the old CHOICE is gone). Every other
// building verb keeps stage_cell_ok.
// S37: Collect Protection's page (4) passes +0xBC to
// 0x5AB150 (0x5B1D70 case 4), the 0x5AB8A5-0x5ABAFB arm: Adjust's predicate
// (protected by the human, not held, order flag 8 clear), not stage_cell_ok.
// S40: Run's page 3 takes +0x19C (held masters of types 2..10
// less an Office premises) and Guard's page 8 +0x1AC (held masters of types
// 1..10), 0x5B1D70 cases 3 / 8 (@0x5B21F0 / @0x5B25F7).
bool building_stage_ok(const BookState& st, const core::CityGrid& g, int c, int r,
                       int human, core::OrderKind k) {
    if (k == core::OrderKind::BuyPremises)
        // The +0xFC mask alone (0x5B1D70 case 1 L144 hands it to 0x5AB150).
        // A lit rival-run shop books, walks and fails at the settle (0x4CC8F0 ->
        // 0x49B700: the failure report).
        return st.strip_cover.sites.buy.test(c, r);
    if (k == core::OrderKind::CollectProtection) return st.strip_cover.sites.collect.test(c, r);
    // Match the band and overlay, including the cells removed by note_booked.
    if (k == core::OrderKind::ExtortBusiness) return st.strip_cover.sites.extort.test(c, r);
    // S40: Run Business (page 3, +0x19C) and Guard Business (page 8, +0x1AC)
    // hand their planes to 0x5AB150 the same way (0x5B1D70 cases 3 / 8).
    if (k == core::OrderKind::RunBusiness) return st.strip_cover.sites.run.test(c, r);
    if (k == core::OrderKind::GuardLocation) return st.strip_cover.sites.guard.test(c, r);
    // Smash Up / Torch / Bomb (pages 18 / 20 / 21) hand
    // the +0xEC plane to 0x5AB150 (0x5B1D70 cases 0x12 / 0x14 / 0x15). R16-RAID: Raid (page 16)
    // +0x2FC and Export (page 6) +0x35C. Both fell through to stage_cell_ok, which took any known
    // building: City Hall, the player's own office (player report on 1.5).
    if (const game::SiteMask* tp =
            game::target_page_plane(st.strip_cover.sites, static_cast<int>(k)))
        return tp->test(c, r);
    return game::stage_cell_ok(g, c, r, human, k);
}

// R16-RAID: the Rooftop's edge forgiveness is for a miss beside a building. A press on a building
// the order does not take picks nothing (0x7564E0 acts on a lit cell only); it used to take a
// neighbour within two cells, so a press on the player's own office could raid the shop next door.
int snap_radius(const core::CityGrid& g, int c, int r, int level) {
    const core::Cell* cell = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    return cell && cell->type >= 1 && cell->type <= 10 ? 0 : ui::book_snap_radius(level);
}

// A Ground area page's own plane - Adjust
// Protection, Patrol, Ambush, Go To and Explore read the planning snapshot's
// page bitmap (0x5AB500 -> 0x5B1D70 -> 0x5AB150; game/setup_cover.h); the
// other kinds keep game::pick_cell_ok. The caller refreshes the snapshot
// (StripCoverCache::refresh) first.
bool ground_pick_ok(const BookState& st, const core::CityGrid& g, int c, int r, int human,
                    core::OrderKind k) {
    if (const game::SiteMask* plane =
            game::ground_page_plane(st.strip_cover.sites, static_cast<int>(k)))
        return plane->test(c, r);
    return game::pick_cell_ok(g, c, r, human, k, st.recruit_class);
}

// One cell of the pick set (pick_mask's predicate; the caller refreshes the cover cache).
bool pick_cell_one(const BookState& st, const core::CityGrid& g, int human, int kind, int c,
                   int r) {
    const auto k = static_cast<core::OrderKind>(kind);
    const bool person = game::stage_target_class(k) == game::StageTargetClass::Person &&
                        k != core::OrderKind::EmployPolice;   // U8: 0x760560, any block
    const game::SiteMask* tp = game::target_page_plane(st.strip_cover.sites, kind);
    return tp       ? tp->test(c, r)
           : person ? game::stage_cell_ok(g, c, r, human, k)
           : k == core::OrderKind::BuyPremises ? building_stage_ok(st, g, c, r, human, k)
                                               : ground_pick_ok(st, g, c, r, human, k);
}

std::vector<std::uint8_t> pick_mask(BookState& st, const core::World& w,
                                    const core::CityGrid& g, int human, int kind) {
    st.strip_cover.refresh(w);
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    // Assault / Intimidate / Kill (pages 19 / 14 / 22) light their
    // 0x5AB500 planes (+0x1BC / +0x1CC / +0x31C), and Smash Up / Torch / Bomb +0xEC. The
    // person pick is 0x5AB150's row table over the page list (game::page_row_entry
    // in person_pick_refresh), not stage_person_ok.
    std::vector<std::uint8_t> m(static_cast<std::size_t>(fw) * fh, 0);
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c)
            m[static_cast<std::size_t>(r) * fw + c] =
                pick_cell_one(st, g, human, kind, c, r) ? 1 : 0;
    return m;
}
}  // namespace

ui::BookMapProj book_map_proj(const BookState& st, const PageSpace& ps,
                              const core::CityGrid* grid) {
    ui::BookMapProj pj;
    const ui::BMapRect& r =
        st.left_mode == BookLeft::Map ? ui::kBMapSpread : ui::kBMapRight;
    pj.dw = ps.hi ? r.w8 : r.w6;
    pj.dh = ps.hi ? r.h8 : r.h6;
    pj.s = ps.s;
    pj.zoom = ui::book_map_zoom(st.map_zoom);
    const int wx = static_cast<int>(st.map_cx);
    const int wy = static_cast<int>(st.map_cy);
    if (st.map_zoom >= ui::kBookMapRoofLevel) {
        present::RooftopView::centre_camera(wx, wy, pj.dw, pj.dh, pj.cam_x,
                                            pj.cam_y);
        if (grid)
            present::RooftopView::clamp_camera(
                static_cast<int>(grid->fine_width()),
                static_cast<int>(grid->fine_height()), pj.dw, pj.dh, 0,
                pj.cam_x, pj.cam_y);
    } else {
        present::CityPlanView::centre_camera(wx, wy, pj.dw, pj.dh, pj.cam_x,
                                             pj.cam_y);
        if (grid)
            present::CityPlanView::clamp_camera(
                static_cast<int>(grid->width()),
                static_cast<int>(grid->height()), pj.dw, pj.dh, 0, pj.cam_x,
                pj.cam_y);
    }
    return pj;
}

void MapPage::layout(const PageSpace& ps, WidgetList& wl, float px,
                     float py) const {
    BookState& clip = bx_.st;
    // Zoom strip ids 779-781 (0x5E52D0; tooltip rows 216-218): 779 = City
    // Plan, 780 = Rooftop View, 781 = centre on the player's HQ (latch +5270).
    for (int lvl = 0; lvl < 2; ++lvl)
        wl.add(kMapZoomId0 + lvl, strip_item(ps, ui::kBMapZoomStrip, lvl),
               [this, lvl] {
                   BookState& c = bx_.st;
                   const int want = ui::kBookMapPlanLevel + lvl;
                   if (c.map_zoom != want) {
                       c.map_zoom = want;
                       c.map_dirty = true;
                   }
                   bx_.cues.play(UiCue::Click);
               });
    wl.add(kMapZoomId0 + 2, strip_item(ps, ui::kBMapZoomStrip, 2), [this] {
        BookState& c = bx_.st;
        for (const core::GangDef& g : bx_.app.world.gangs())
            if (&g == local_gang_def(bx_.app.world) && g.hq_col >= 0) {
                c.map_cx = ui::book_cell_world(g.hq_col);
                c.map_cy = ui::book_cell_world(g.hq_row);
                c.map_dirty = true;
                break;
            }
        bx_.cues.play(UiCue::Click);
    });
    // Filter strip ids 782-791: the retail masks toggled on the view's layer
    // word (0x4EBF00 / 0x754960, WorldStripWindow::layer_mask; 791 clears).
    for (int i = 0; i < 9; ++i)
        wl.add(kMapFilterId0 + i, strip_item(ps, ui::kBMapFilterStrip, i),
               [this, i] {
                   BookState& c = bx_.st;
                   const unsigned mask = static_cast<unsigned>(
                       WorldStripWindow::layer_mask(108 + i));
                   c.map_layers = WorldStripWindow::toggle_layers(c.map_layers, mask);
                   // (8): slot 783 is mask 8, Lieutenant's Area
                   // (0x5E5C40 case 4: {17, 8, the card's lieutenant}).
                   const bool was = c.lt_area_on;
                   c.lt_area_on = (c.map_layers & 8u) != 0;
                   // The layer's off message clears +432 with it.
                   if (was && !c.lt_area_on) c.area_band_dead = true;
                   c.map_dirty = true;
                   bx_.cues.play(UiCue::Click);
               });
    wl.add(kMapClearId, strip_item(ps, ui::kBMapFilterStrip, 9), [this] {
        BookState& c = bx_.st;
        c.map_layers = WorldStripWindow::toggle_layers(c.map_layers, 0);
        if (c.lt_area_on) c.area_band_dead = true;   // As above
        c.lt_area_on = false;
        c.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
    // The map client (right page or the left-2 SPREAD) â€” minus the
    // verb-strip plate band while the orders book is open (the fr28-family
    // plate at (324,43) 55x413 covers the map's left edge; its non-slot
    // paper is dead -> deny and no click, its live slots ride the gang
    // page's verb strip ahead of this list).
    // GL1 (1:1): the band is the plate itself. The book's hit chain 0x58F100
    // asks the right-page-common records (0x58FE00) before the map: the verb
    // strip (0x40569B -> 0x62ACA0) answers 10 - swallowed - on the plate's
    // opaque pixels (0x408FC6 -> 0x6A1420: the frame at record + hotspot
    // through its 1-bit mask) and 0 off them, where the map takes the click.
    // The plate is drawn while the orders book is open over a roster.
    if (!(clip.map_scale > 0))
        return;
    if (clip.book_open && clip.left_mode == BookLeft::Gang && !clip.roster.empty()) {
        const ui::VerbCat& vc = ui::kVerbCats[clip.book_cat];
        const StripHit plate{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_lr),
                             ui::kBVerbStrip, vc.base_fr, vc.lit_fr};
        if (plate.on_plate(px, py)) return;
    }
    // An armed order: the click GRADES / STAGES (the original holds the
    // pick in the 0x4C record until confirm 736). with
    // nothing armed and the layer off, the press moves nothing. Retail's map
    // children call no scroll from a client press: the Rooftop child
    // 0x754E30 runs 0x754420 (the name chip 0x754570 for 4 s, a re-click the
    // business panel 0x752BD0) and 0x7564E0 (pick modes 1 / 5 / 2 only); the
    // City Plan child 0x4EC770 shows the block label 0x4EC3D0. The
    // world camera's jump 0x753FD0 needs this[74], which only the full-screen
    // view's widget 104 sets (0x753DD0). The recode recentred the map and
    // flew the street camera there. the labels and the
    // panel, plain_press.
    const bool armed = clip.order_pending >= 0 && !clip.roster.empty();
    // The Lieutenant's Area layer takes the press when nothing is
    // armed, and when the layer is on over an armed AREA card.
    // Retail's client press does nothing for the area pick modes (0x7564E0 /
    // City Plan 0x4ED9B0 act for modes 1 / 5 / 2), and the release toggles
    // the lieutenant's blocks alone (band_step), so that press is the
    // layer's one-tile band, not the card's.
    const bool layer_press =
        lt_area_lieutenant() != SIZE_MAX &&
        (!armed || ui::area_pick_mode(clip.order_pending) != 0);
    // An area card whose band is not enabled (+432 = 0:
    // the layer was switched off over it, or the layer is on with no
    // lieutenant, band_step) takes no press either: 0x7564E0 does nothing for
    // the area modes 3 / 4 / 7 and 0x755DA0 anchors no band.
    const bool dead_area = armed && !layer_press &&
                           ui::area_pick_mode(clip.order_pending) != 0 &&
                           !card_band_live();
    // The layer on over a single-location card (pick modes
    // 1 / 5 / 2): the press both stages the card's target (0x7564E0) and,
    // the band being enabled by the layer (+432, 0x756FE0), anchors the
    // layer's one-tile band, which the release 0x755FF0 applies to the
    // lieutenant's blocks. The tile is noted first, through the projection
    // the stage may change (a City Plan pick zooms).
    const bool layer_too = armed && !layer_press &&
                           ui::area_pick_mode(clip.order_pending) == 0 &&
                           lt_area_lieutenant() != SIZE_MAX;
    Widget& w = wl.add(kMapClientId, book_map_wrect(clip, ps),
                       [this, ps, px, py, armed, layer_press, dead_area, layer_too] {
                           if (layer_press)
                               lt_area_click(ps, px, py);
                           else if (dead_area)
                               return;
                           else if (armed) {
                               if (layer_too) lt_area_click(ps, px, py, false);
                               armed_click(ps, px, py);
                           } else {
                               plain_press(ps, px, py);
                           }
                       });
    // The armed-order deny cursor (the retail +11828/+11724 page-cursor
    // gate), cursor/click AGREEMENT (the stuck-deny
    // report): hover reports LIVE wherever the armed CLICK would act â€”
    // stage, zoom-grade, miss-navigation, Rooftop snap (the ui/book_map
    // grading model the click path runs) â€” and deny ONLY where the click
    // really refuses (void picks at City Plan/Rooftop, intel denies,
    // Rooftop true misses). ui::book_hover_live is the pinned truth table;
    // armed_live runs the click path's own gates.
    if (armed && !layer_press && session_.view) w.live = armed_live(ps, px, py);
}

void MapPage::rebuild(const PageSpace& ps, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const AppAssets& as = bx_.app.assets;
    const WidgetRect wr = book_map_wrect(clip, ps);
    const int mw = wr.w, mh = wr.h;
    clip.map.w = mw;
    clip.map.h = mh;
    // Alpha-0 background: the page plate shows through if the art is missing.
    clip.map.px.assign(static_cast<std::size_t>(mw) * mh, Rgba{0, 0, 0, 0});
    if (clip.map_cx == 0.0f && clip.map_cy == 0.0f) {
        // One-time scroll init (0x414BA0): the map child's scroll
        // target starts at the player HQ, 96*hq + 48.
        for (const core::GangDef& g : world.gangs())
            if (&g == local_gang_def(world) && g.hq_col >= 0) {
                clip.map_cx = ui::book_cell_world(g.hq_col);
                clip.map_cy = ui::book_cell_world(g.hq_row);
                break;
            }
    }
    const core::CityGrid* grid = world.grid();
    const ui::BookMapProj pj = book_map_proj(clip, ps, grid);
    // The clamped view's centre back into the scroll target (+0.5 design px:
    // stable through the views' integer centre division).
    clip.map_cx = (static_cast<float>(pj.cam_x + pj.dw / 2) + 0.5f) / pj.zoom;
    clip.map_cy = (static_cast<float>(pj.cam_y + pj.dh / 2) + 0.5f) / pj.zoom;
    clip.map_scale = pj.scale();
    const int human_g = human_gang_idx(world);
    // A new child at each entry of a level (0x414BA0 builds the
    // City Plan / Rooftop child; base ctor 0x736DA0: this[54] = this[58] = 0).
    if (clip.map_blink_level != clip.map_zoom) {
        clip.map_blink_level = clip.map_zoom;
        clip.map_blink = 0;
        clip.map_blink_due = 0;
    }
    // ARMED-ORDER target highlight ("areas that are or possess valid
    // targets for the order... are highlighted in blue"; the selected target
    // turns red). Retail draws it inside the City Plan /
    // Rooftop draws themselves (0x4EE5B0, 0x756FE0): the
    // job card installs three fine-cell grids by the view message 0x759DA0
    // and a tinted cell is a COLORFILL of its palette
    // index under the keyed overlay (EcoOverlay / mediumroofs B) - bit 1 the
    // eligibility (the page open 0x5B1D70 {3, 1, panel+0x2E08}) 0xE3, bit 4
    // the selection (the senders 0x5B6DA0 family, flags 4; panel+0x2DF8)
    // 0xBC, bit 2 the book's site mask (0x50ED00 {5, 2, book+11644}) 0xB7.
    // It replaces the recorded wash stand-in (interior 4:4 / rim 2:6 toward
    // {70,110,220}, red 3:5 / 1:7 toward {205,60,40}). Retail frames:
    // *.png.
    std::vector<std::uint8_t> ok;      // bit 1: view +0x1F8 / plan +0x1C0
    std::vector<std::uint8_t> sites;   // bit 2: view +0x1F4 / plan +0x1BC
    std::vector<std::uint8_t> sel;     // bit 4: view +0x1F0 / plan +0x1B8
    std::vector<std::uint8_t> emp;     // 0x1000: view +0x1FC / plan +0x1C4 (lane police2)
    std::uint32_t grid_bits = 0;
    // The Diplomacy page's list is the same panel (page 14 of 0x473150), up while a gang's tab is.
    const bool cb_lit = (clip.cb.open || (clip.left_mode == BookLeft::Diplomacy && clip.dip_snitch < 0)) &&
                        !clip.cb.highlight.empty();
    // The Lawyer's Legal Proceedings merged-cell bitmap (0x6C81D0: panel+0x2DF8, the
    // selection plane).
    const bool law_lit = clip.left_mode == BookLeft::Lawyer &&
                         clip.law_report == kLawRepLegal && !clip.law_hl.empty();
    // Report cards for orders, deaths, sightings and prisoner intel share a selection plane.
    const bool rep_lit = clip.left_mode == BookLeft::Gang &&
                         clip.report_tab >= 0 && clip.report_tab <= 4 && !clip.book_open &&
                         !clip.rep_hl.empty();
    if ((clip.order_pending >= 0 || cb_lit || law_lit || rep_lit) && grid) {
        const int fw = static_cast<int>(grid->fine_width());
        const int fh = static_cast<int>(grid->fine_height());
        const int human = human_gang_idx(world);
        // (person picks): the person pages light their 0x5AB500 planes too
        // (0x5B1D70 hands each page's bitmap to 0x5AB150, which copies it into the
        // eligibility plane; the person list only fills the row table 0x5AB150 paints over
        // the footprints, the click's lookup): Bribe +0x2AC, Intimidate +0x1CC, Kidnap
        // +0x30C, Assault +0x1BC, Kill +0x31C (game::target_page_plane). The recode's 6-cell
        // diamond around every stage_person_ok person is retired.
        if (clip.order_pending >= 0) {
            // Per-FINE-CELL eligibility, not block
            // centres — retail's candidate machine paints each
            // candidate's own footprint into the pick map (0x5AB150 ->
            // 0x528C00), so off-centre eligible targets (the Scene1
            // soup kitchens) tint too. Kind-aware: Buy Premises lights
            // exactly the settlement contract. U8: the set is
            // the click's own (pick_mask), so the Ground verbs light too -
            // Recruit the card class's sites (U11.1 0x5AB500), and
            // Adjust Protection / Patrol / Ambush /
            // Go To / Explore their 0x5AB500 page planes.
            if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness)) {
                // U9.1: the staged type's sites (0x542540's size-class mask;
                // pick_setup_site_ok). No type picked lights nothing.
                ok.assign(static_cast<std::size_t>(fw) * fh, 0);
                if (clip.setup.kind >= 0)
                    for (int r = 0; r < fh; ++r)
                        for (int c = 0; c < fw; ++c)
                            ok[static_cast<std::size_t>(r) * fw + c] =
                                setup_site_ok(world, clip.setup, c, r, human) ? 1 : 0;
            } else {
                ok = pick_mask(clip, world, *grid, human, clip.order_pending);
            }
        }
        if (clip.order_pending >= 0)
            grid_bits |= present::RooftopView::kLayerEligible |
                         present::RooftopView::kLayerSelection;
        // (lane police2): the Employ Police page open (0x5B1D70 case 0x1A)
        // and its type clicks (0x5BBAA0) copy the current type's plane panel+12184 + 16 * +14628
        // (0x5BB630, game::employ_police_types) into panel+0x2E18 and send it as
        // {0x20000001, 0x1000}: the 0xD6 plane.
        if (clip.order_pending == static_cast<int>(core::OrderKind::EmployPolice) &&
            clip.law_type >= 0 && clip.law_type < 11) {
            game::EmployPoliceTypes ep =
                game::employ_police_types(world, static_cast<std::size_t>(human));
            emp = std::move(ep.plane[static_cast<std::size_t>(clip.law_type)]);
            grid_bits |= present::RooftopView::kLayerEmployPolice;
        }
        // The Clipboard's highlight plane (+11644, map message
        // {5, 2}) is the bit-2 grid, narrowed by the armed order's mask
        // (0x50F050). HL1: drawn as retail's 0xB7, not the blue wash.
        if (cb_lit && clip.cb.highlight.size() == static_cast<std::size_t>(fw) * fh) {
            sites = clip.cb.highlight;
            if (!ok.empty())
                for (std::size_t i = 0; i < sites.size(); ++i) sites[i] &= ok[i];
            grid_bits |= present::RooftopView::kLayerSites;
        }
        if (law_lit && clip.law_hl.size() == static_cast<std::size_t>(fw) * fh) {
            sel = clip.law_hl;
            grid_bits |= present::RooftopView::kLayerSelection;
        }
        if (rep_lit && clip.rep_hl.size() == static_cast<std::size_t>(fw) * fh) {
            sel = clip.rep_hl;
            grid_bits |= present::RooftopView::kLayerSelection;
        }
        // The selection plane panel+0x2DF8: an area page's cells (0x755FF0),
        // else the single pick 0x7564E0 (modes 1 / 5): the picked cell, and
        // a building cell (type 1..10) paints its footprint (vt+0x70) - the
        // cells sharing its master.
        if (clip.order_pending >= 0 && clip.target_staged && !clip.sel_cleared) {
            const std::size_t n = static_cast<std::size_t>(fw) * fh;
            if (!clip.area_sel.empty() && clip.area_sel.size() == n) {
                sel = clip.area_sel;
            } else if (clip.target_fc >= 0 && clip.target_fr >= 0 &&
                       clip.target_fc < fw && clip.target_fr < fh) {
                sel.assign(n, 0);
                sel[static_cast<std::size_t>(clip.target_fr) * fw + clip.target_fc] = 1;
                // GAPUI: the Set Up card's selection is the staged type's footprint (0x756A60).
                if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
                    clip.setup.kind >= 0)
                    for (const auto& [x, y] :
                         setup_footprint(clip.setup.size, clip.target_fc, clip.target_fr))
                        if (x >= 0 && y >= 0 && x < fw && y < fh)
                            sel[static_cast<std::size_t>(y) * fw + x] = 1;
                const core::Cell* pc = grid->at(static_cast<std::uint32_t>(clip.target_fc),
                                                static_cast<std::uint32_t>(clip.target_fr));
                if (pc && pc->type >= 1 && pc->type <= 10) {
                    const auto master = [&](const core::Cell& c, int col, int row) {
                        return c.master_col != 0xFFFF && c.master_row != 0xFFFF
                                   ? std::pair<int, int>{c.master_col, c.master_row}
                                   : std::pair<int, int>{col, row};
                    };
                    const auto pm = master(*pc, clip.target_fc, clip.target_fr);
                    for (int r = 0; r < fh; ++r)
                        for (int c = 0; c < fw; ++c) {
                            const core::Cell* cc = grid->at(static_cast<std::uint32_t>(c),
                                                            static_cast<std::uint32_t>(r));
                            if (cc && cc->type >= 1 && cc->type <= 10 &&
                                master(*cc, c, r) == pm)
                                sel[static_cast<std::size_t>(r) * fw + c] = 1;
                        }
                    // (person click): a person's compound of type 6..10 is read as
                    // 0x528C00 reads it - every cell of its type in the block.
                    // 0x528660: type 7 only for a size-9 charity.
                    const core::Economy* sec = world.economy();
                    if (pc->type >= 6 &&
                        (pc->type != 7 ||
                         (sec && game::size_class(*grid, sec->state(), clip.target_fc,
                                                  clip.target_fr) == 9)) &&
                        game::stage_target_class(static_cast<core::OrderKind>(
                            clip.order_pending)) == game::StageTargetClass::Person) {
                        const int bx = clip.target_fc - clip.target_fc % 5;
                        const int by = clip.target_fr - clip.target_fr % 5;
                        for (int r = by; r < by + 5 && r < fh; ++r)
                            for (int c = bx; c < bx + 5 && c < fw; ++c) {
                                const core::Cell* cc = grid->at(static_cast<std::uint32_t>(c),
                                                                static_cast<std::uint32_t>(r));
                                if (cc && cc->type == pc->type)
                                    sel[static_cast<std::size_t>(r) * fw + c] = 1;
                            }
                    }
                }
            }
        }
    }
    const auto install = [&](auto& f) {
        f.layers = clip.map_layers | grid_bits;
        f.elig = ok.empty() ? nullptr : &ok;
        f.sites = sites.empty() ? nullptr : &sites;
        f.sel = sel.empty() ? nullptr : &sel;
        f.emp = emp.empty() ? nullptr : &emp;
        // +528 / +472: the card's pick mode (7 = Adjust Protection).
        f.pick_mode = clip.order_pending >= 0 ? ui::area_pick_mode(clip.order_pending) : 0;
    };
    // The retail view at its own design pixels, nearest-upscaled by the page
    // scale (1:1 at 640x480 and 1024x768).
    if (grid) {
        present::Framebuffer d;
        d.w = pj.dw;
        d.h = pj.dh;
        d.px.assign(static_cast<std::size_t>(d.w) * d.h, Rgba{0, 0, 0, 0});
        const core::CivicMoods civic = world.civic_moods();
        if (clip.map_zoom >= ui::kBookMapRoofLevel) {
            present::RooftopArt art;
            art.roofs = as.roof_tiles ? &*as.roof_tiles : nullptr;
            art.borders = as.med_borders ? &*as.med_borders : nullptr;
            art.templates = as.templates ? &*as.templates : nullptr;
            art.dots = as.dots_bank ? &*as.dots_bank : nullptr;
            art.hq = as.hq_bank ? &*as.hq_bank : nullptr;
            art.medmap = as.medmap_bank ? &*as.medmap_bank : nullptr;
            art.pal = as.pal ? &*as.pal : nullptr;
            present::RooftopFrame f;
            f.cam_x = pj.cam_x;
            f.cam_y = pj.cam_y;
            f.layers = clip.map_layers;
            f.local_gang = human_g;
            f.gangs = &world.gangs();
            f.civic = &civic;
            plan_child_live_ = false;         // the Rooftop child replaces the plan
            f.mobiles = !world.planning();   // B: city+0x16E8 (0x756FE0 L828 / L1137)
            f.gang_rows = gang_rows(world);   // map+0x214
            f.econ = playing_economics(world, as);
            f.kind_pick = legends.kind_pick();         // LEGEND-BOOK: v199 / v198
            f.control_mode = legends.control_mode();
            if (!clip.roster.empty() && (clip.map_layers & 8u))
                f.lt_blocks = world.lieutenant_area(
                    static_cast<std::uint32_t>(clip.roster[static_cast<std::size_t>(
                        std::clamp(clip.roster_sel, 0,
                                   static_cast<int>(clip.roster.size()) - 1))]) +
                    1);
            // ((3)): the child's update
            // 0x754E30 runs 0x7368C0 first (the 177 / 182 cycle, 400 ms), then,
            // in pick mode 6 (+448: the Set Up card with a staged row, 0x542540;
            // 0x414BA0 replays the mode to a new child), 0x756790's hover rect
            // while the pointer is over the client (this[3]).
            if (clip.map_blink_due == 0 || clip.clock_ms > clip.map_blink_due) {
                clip.map_blink_due = clip.clock_ms + 400;
                clip.map_blink = clip.map_blink == 0 ? 1 : 0;
            }
            if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
                clip.setup.kind >= 0 && mx >= static_cast<float>(wr.x) &&
                my >= static_cast<float>(wr.y) && mx < static_cast<float>(wr.x + mw) &&
                my < static_cast<float>(wr.y + mh)) {
                const int dx = static_cast<int>((mx - static_cast<float>(wr.x)) / pj.s);
                const int dy = static_cast<int>((my - static_cast<float>(wr.y)) / pj.s);
                const SetupHover hv =
                    setup_hover(world, clip.setup, human_g, pj.cam_x + dx, pj.cam_y + dy);
                f.flash = hv.on;
                f.fl_x0 = hv.x0;
                f.fl_y0 = hv.y0;
                f.fl_x1 = hv.x1;
                f.fl_y1 = hv.y1;
                f.flash_inner = hv.inner;
            }
            f.flash_colour = clip.map_blink == 0 ? present::RooftopFrame::kMarkerColour0
                                                 : present::RooftopFrame::kMarkerColour1;
            install(f);
            present::RooftopView(*grid, art).render(d, 0, 0, d.w, d.h, f,
                                                    &world.entities().all());
        } else {
            present::CityPlanArt art;
            art.tiles = as.plan_tiles ? &*as.plan_tiles : nullptr;
            art.eco = as.eco_tiles ? &*as.eco_tiles : nullptr;
            art.borders = as.low_borders ? &*as.low_borders : nullptr;
            art.hq = as.hq_bank ? &*as.hq_bank : nullptr;
            art.pal = as.pal ? &*as.pal : nullptr;
            present::CityPlanFrame f;
            f.cam_x = pj.cam_x;
            f.cam_y = pj.cam_y;
            f.layers = clip.map_layers;
            f.local_gang = human_g;
            f.gang_rows = gang_rows(world);   // map+0x214
            f.econ = playing_economics(world, as);
            f.kind_pick = legends.kind_pick();         // LEGEND-BOOK: v199 / v198
            f.control_mode = legends.control_mode();
            f.entities = &world.entities().all();
            if (!clip.roster.empty() && (clip.map_layers & 8u))
                f.lt_blocks = world.lieutenant_area(
                    static_cast<std::uint32_t>(clip.roster[static_cast<std::size_t>(
                        std::clamp(clip.roster_sel, 0,
                                   static_cast<int>(clip.roster.size()) - 1))]) +
                    1);
            install(f);
            // Refresh-all when the plan child is created, then the
            // rotating row of every draw (0x4EE5B0).
            ui::WorldPlanHook hook(*grid, human_g, &world.entities().all(),
                                   &world.gangs(), &civic);
            if (!plan_child_live_ || plan_window_ != clip.map_window) {
                plan_child_live_ = true;
                plan_window_ = clip.map_window;
                core::refresh_all_block_overlays(*grid, human_g, &world.entities().all(),
                                                 &world.gangs(), &civic);
            }
            f.hook = &hook;
            f.refresh_row = ui::PlanRowClock::row();
            present::CityPlanView(*grid, art).render(d, 0, 0, d.w, d.h, f);
            ui::PlanRowClock::advance(static_cast<int>(grid->height()));
        }
        // Draw just the selected loss, even with the Events layer off.
        // Match the two views' Headquarters.spr frame 7 placements in
        // design pixels, before the clipped map is scaled onto the page.
        if (rep_lit && clip.report_tab == 2 && as.hq_bank && as.hq_bank->size() > 7) {
            const auto grave = std::find(clip.rep_hl.begin(), clip.rep_hl.end(), 2);
            if (grave != clip.rep_hl.end()) {
                const auto i = static_cast<std::size_t>(grave - clip.rep_hl.begin());
                const int col = static_cast<int>(i % grid->fine_width());
                const int row = static_cast<int>(i / grid->fine_width());
                const auto& icon = (*as.hq_bank)[7];
                const bool roof = clip.map_zoom >= ui::kBookMapRoofLevel;
                const int x = roof ? col * 20 + icon.hotspot_x : col / 5 * 32 + 6;
                const int y = roof ? row * 20 + icon.hotspot_y : row / 5 * 32 + 6;
                draw_sprite_scaled(d, icon, x - pj.cam_x, y - pj.cam_y, icon.w, icon.h);
            }
        }
        for (int y = 0; y < mh; ++y) {
            const int sy = std::min(static_cast<int>(static_cast<float>(y) / pj.s),
                                    d.h - 1);
            for (int x = 0; x < mw; ++x) {
                const int sx = std::min(
                    static_cast<int>(static_cast<float>(x) / pj.s), d.w - 1);
                clip.map.px[static_cast<std::size_t>(y) * mw + x] =
                    d.px[static_cast<std::size_t>(sy) * d.w + sx];
            }
        }
    }
    clip.map_w = mw;
    clip.map_h = mh;
    clip.map_dirty = false;
}

// The zoom strip (ids 779-781, record {598,39 / 746,52, offsTab 1, count 3, tooltip 217})
// and the filter strip (782-791, {598,137 / 747,175, offsTab 1, count 10, tooltip 220}) of the map
// tables (exe 0x7A7AB8 / 0x7A7AC8 at 640, 0x7AC7A8 / 0x7AC7B8 at 800). The strip hit 0x62A940 sets the
// hovered id to the record's tooltip id + the item index (+5052 = i + a2[7]): Tooltips.dat rows
// 216-218 (City Plan, Rooftop View, Center on Headquarters) and 219-228 (Territory .. Clear); the
// offsTab-1 anchor (case 1) is x = the record x - 55, y = the record y + the item's y offset. The hover
// boxes are the recode's strip item rects (strip_item).
void MapPage::post_tips(const PageSpace& ps, float mx, float my) const {
    BookState& clip = bx_.st;
    const auto& tips = bx_.app.assets.tooltips;
    if (clip.saveload && clip.opt.busy) return;
    const auto post = [&](const ui::B& base, int i, int id, int row) {
        const WidgetRect r = strip_item(ps, base, i);
        if (!point_in_rect(mx, my, r.x, r.y, r.w, r.h)) return false;
        const std::size_t ti = static_cast<std::size_t>(row);
        if (ti >= tips.size() || tips[ti].empty()) return true;
        const int cx = (ps.hi ? base.x8 : base.x6) - 55;
        const int cy = (ps.hi ? base.y8 : base.y6) + (ps.hi ? ui::kMapStripY8[i] : ui::kMapStripY[i]);
        const int ax = ps.hi ? ps.ox + static_cast<int>(static_cast<float>(cx) * ps.s) : ps.X(cx);
        const int ay = ps.hi ? ps.oy + static_cast<int>(static_cast<float>(cy) * ps.s) : ps.Y(cy);
        tip_post(clip, id, ax, ay, tips[ti], BookState::kTipPlate);
        return true;
    };
    for (int i = 0; i < 3; ++i)
        if (post(ui::kBMapZoomStrip, i, kMapZoomId0 + i, ui::kMapZoomTipRow0 + i)) return;
    for (int i = 0; i < 10; ++i)
        if (post(ui::kBMapFilterStrip, i, kMapFilterId0 + i, ui::kMapFilterTipRow0 + i)) return;
}

void MapPage::legend_sync(const PageSpace& ps, int fb_h, int S) const {
    BookState& c = bx_.st;
    const bool shown = c.open && !c.news && !c.saveload && up();
    const int s = std::max(1, S);
    legends.set_origin((ps.ox + static_cast<int>(400.0f * ps.s)) / s,
                       (ps.oy + static_cast<int>(70.0f * ps.s)) / s);
    const int pick = legends.kind_pick(), mode = legends.control_mode();
    legends.sync(shown ? static_cast<unsigned>(c.map_layers) & 0x120u : 0u, bx_.app.world, bx_.wq,
                 human_gang_idx(bx_.app.world), fb_h, s);
    if (legends.kind_pick() != pick || legends.control_mode() != mode) c.map_dirty = true;
}

void MapPage::legend_draw(present::Framebuffer& fb, int S) const { legends.draw(fb, S); }

bool MapPage::legend_input(const platform::InputFrame& in, int S) {
    BookState& c = bx_.st;
    if (!c.open || c.news || c.saveload || bx_.confirm.active || !up() ||
        !(legends.control_open() || legends.types_open())) {
        legend_press_ = false;
        return false;
    }
    const int pick = legends.kind_pick();
    if (in.clicked) {
        if (legends.click(in.click_x, in.click_y, S))
            legend_press_ = true;
        else if (!legends.over(in.click_x, in.click_y))
            legends.drop_focus();   // CHOICE (named): the organiser's own boxes and keys get the keyboard
        else
            legend_press_ = true;   // the window's plate
    }
    legends.tick(in.lmb_down, in.mouse_x, in.mouse_y, S);
    if (legends.kind_pick() != pick) c.map_dirty = true;
    const bool held = legend_press_;
    if (!in.lmb_down) legend_press_ = false;
    return held;
}

void MapPage::draw(const BookPaint& p, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    const AppAssets& a = bx_.app.assets;
    const auto& mg_map = a.mg_map;
    const auto& mg_ll = a.mg_ll;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const WidgetRect wr = book_map_wrect(clip, ps);
    // The Rooftop carries the mobile pass, so it refreshes every frame like the
    // retail window; the City Plan has no mobiles (0x4EE5B0).
    if (clip.map_dirty || clip.map_w != wr.w ||
        clip.map_zoom >= ui::kBookMapRoofLevel)
        rebuild(ps, mx, my);
    const int mx0 = wr.x, my0 = wr.y;
    for (int y = 0; y < clip.map.h; ++y) {
        const int oy = my0 + y;
        if (oy < 0 || oy >= out.h) continue;
        for (int x = 0; x < clip.map.w; ++x) {
            const int ox = mx0 + x;
            if (ox < 0 || ox >= out.w) continue;
            const Rgba c =
                clip.map.px[static_cast<std::size_t>(y) * clip.map.w + x];
            if (c.a == 0) continue;   // page plate shows through
            out.px[static_cast<std::size_t>(oy) * out.w + ox] = c;
        }
    }
    // (8): the live drag's 1-px outline in pal 255 (0x756FE0 tail): the
    // picked cell span.
    if (clip.area_band && a.pal) {
        const ui::BookMapProj pj = book_map_proj(clip, ps, bx_.app.world.grid());
        const int c0 = std::min(clip.band_c0, clip.band_c1);
        const int c1 = std::max(clip.band_c0, clip.band_c1) + 1;
        const int r0 = std::min(clip.band_r0, clip.band_r1);
        const int r1 = std::max(clip.band_r0, clip.band_r1) + 1;
        const int x0 = mx0 + static_cast<int>(pj.px_x(96.0f * static_cast<float>(c0)));
        const int x1 = mx0 + static_cast<int>(pj.px_x(96.0f * static_cast<float>(c1)));
        const int y0 = my0 + static_cast<int>(pj.px_y(96.0f * static_cast<float>(r0)));
        const int y1 = my0 + static_cast<int>(pj.px_y(96.0f * static_cast<float>(r1)));
        const Rgba ink = (*a.pal)[static_cast<std::uint8_t>(ui::kBandInk)];
        const auto plot = [&](int x, int y) {
            if (x >= mx0 && y >= my0 && x < mx0 + clip.map.w &&
                y < my0 + clip.map.h && x >= 0 && y >= 0 && x < out.w && y < out.h)
                out.px[static_cast<std::size_t>(y) * out.w + x] = ink;
        };
        for (int x = x0; x <= x1; ++x) {
            plot(x, y0);
            plot(x, y1);
        }
        for (int y = y0; y <= y1; ++y) {
            plot(x0, y);
            plot(x1, y);
        }
    }
    // The press label of this level's child (0x4EC3D0 / 0x754570), as
    // retail draws it (0x4EE5B0 0x756FE0): one opaque w x h surface
    // - plate 253, 2-px rule 213, TextFont text 134 at (3, 3) - blitted by 0x5CF7C0 cut PER
    // PIXEL at the client rect, scrolling with the map.
    if (clip.map_label.active && clip.map_label.level == clip.map_zoom && a.pal) {
        const BookState::MapLabel& lb = clip.map_label;
        const ui::BookMapProj pj = book_map_proj(clip, ps, bx_.app.world.grid());
        const int lx = mx0 + static_cast<int>(pj.px_x(lb.wx));
        const int ly = my0 + static_cast<int>(pj.px_y(lb.wy));
        ui::draw_press_label(out, a.ui_font ? &*a.ui_font : nullptr, lb.text, lx, ly, lb.w, lb.h,
                             mx0, my0, clip.map.w, clip.map.h, *a.pal);
    }
    // The control strips (0x472AD0 / 0x472B90): edge plate, zoom strip with the
    // live view lit (hover previews the others), filter strip with each set
    // layer lit. Every piece at its record berth + the frame's own offset.
    if (mg_map) {
        p.put_hotB(mg_ll, 62, ui::kBMapEdge);
        p.put_hotB(mg_map, 0, ui::kBMapZoomStrip);
        const auto item_xy = [&](const ui::B& base, int i, int& wx, int& wy) {
            const int ix = ps.hi ? ui::kMapStripX8[i] : ui::kMapStripX6[i];
            const int iy = ps.hi ? ui::kMapStripY8[i] : ui::kMapStripY[i];
            wx = ps.ox + static_cast<int>(
                             static_cast<float>((ps.hi ? base.x8 : base.x6) + ix) * ps.s);
            wy = ps.oy + static_cast<int>(
                             static_cast<float>((ps.hi ? base.y8 : base.y6) + iy) * ps.s);
        };
        for (int i = 0; i < 3; ++i) {
            const WidgetRect ir = strip_item(ps, ui::kBMapZoomStrip, i);
            const bool active = i < 2 && clip.map_zoom == ui::kBookMapPlanLevel + i;
            if (active || point_in_rect(mx, my, ir.x, ir.y, ir.w, ir.h)) {
                int wx = 0, wy = 0;
                item_xy(ui::kBMapZoomStrip, i, wx, wy);
                p.put_at(mg_map, 1 + static_cast<std::size_t>(i), wx, wy, true);
            }
        }
        p.put_hotB(mg_map, 7, ui::kBMapFilterStrip);
        // 0x472FA0 (the target-map page 4's frame, from 0x472ED0): the
        // child's layer word (message 0x4000 -> +17776) picks the pressed filter frames, bits
        // 0x800 / 8 / 0x20 / 0x10 / 0x80 / 0x200 / 0x100 / 0x400 / 0x40 -> items 0..8, each
        // blitted at its record + offsTab by 0x629C70 (item_xy / put_at here).
        for (int i = 0; i < 9; ++i) {
            const unsigned mask =
                static_cast<unsigned>(WorldStripWindow::layer_mask(108 + i));
            if (mask != 0 && (clip.map_layers & mask)) {
                int wx = 0, wy = 0;
                item_xy(ui::kBMapFilterStrip, i, wx, wy);
                p.put_at(mg_map, 8 + static_cast<std::size_t>(i), wx, wy, true);
            }
        }
    }
}

bool MapPage::armed_live(const PageSpace& cps, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const auto tgc = game::stage_target_class(
        static_cast<core::OrderKind>(clip.order_pending));
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const int hfc = pj.cell_x(mx - static_cast<float>(wr.x));
    const int hfr = pj.cell_y(my - static_cast<float>(wr.y));
    const bool on_dia = world.grid() && hfc >= 0 && hfr >= 0 &&
                        hfc < static_cast<int>(world.grid()->fine_width()) &&
                        hfr < static_cast<int>(world.grid()->fine_height());
    const int human = human_gang_idx(world);
    // An area page's press acts wherever its release applies (0x4ED4F0 at
    // the City Plan: any block holding an eligible cell; 0x755FF0 mode 3 at the Rooftop: an
    // eligible cell). No stage test, no snap, no intel deny: the pointer follows the apply.
    const int amode0 = ui::area_pick_mode(clip.order_pending);
    if (amode0 != 0 && tgc != game::StageTargetClass::Person) {
        if (!on_dia || !world.grid()) return false;
        clip.strip_cover.refresh(world);
        const core::CityGrid& ag = *world.grid();
        const auto ok = [&](int c, int r) {
            return pick_cell_one(clip, ag, human, clip.order_pending, c, r);
        };
        if (amode0 == 3 && clip.map_zoom >= ui::kBookMapRoofLevel) return ok(hfc, hfr);
        for (int r = hfr - hfr % 5; r < hfr - hfr % 5 + 5; ++r)
            for (int c = hfc - hfc % 5; c < hfc - hfc % 5 + 5; ++c)
                if (ok(c, r)) return true;
        return false;
    }
    bool cell_ok = false, intel = false, near_p = false,
         snap_ok = false;
    if (on_dia && world.grid()) {
        const auto pk = static_cast<core::OrderKind>(
            clip.order_pending);
        const core::CityGrid& sg = *world.grid();
        if (tgc == game::StageTargetClass::KnownBuilding) {
            clip.strip_cover.refresh(world);
            cell_ok = building_stage_ok(clip, sg, hfc, hfr,
                                          human, pk);
            // Rooftop edge forgiveness: the click's r=2
            // snap keeps the cursor honest along
            // business edges (book_snap_radius = 0
            // below Rooftop — misses navigate there).
            const int rad = snap_radius(sg, hfc, hfr, clip.map_zoom);
            for (int dr2 = -rad;
                 dr2 <= rad && !cell_ok && !snap_ok;
                 ++dr2)
                for (int dc2 = -rad;
                     dc2 <= rad && !snap_ok; ++dc2) {
                    const int md = std::abs(dc2) +
                                   std::abs(dr2);
                    if (md == 0 || md > rad) continue;
                    const int c2 = hfc + dc2;
                    const int r2 = hfr + dr2;
                    if (c2 < 0 || r2 < 0 ||
                        c2 >= static_cast<int>(
                                  sg.fine_width()) ||
                        r2 >= static_cast<int>(
                                  sg.fine_height()))
                        continue;
                    snap_ok = building_stage_ok(clip,
                        sg, c2, r2, human, pk);
                }
            if (!cell_ok && game::stage_reads_knownness(pk))
                intel = game::stage_deny_is_intel(
                    sg, hfc, hfr, human);
        } else if (tgc == game::StageTargetClass::Person) {
            // (person click): live exactly where the click acts - a lit cell on
            // the Rooftop (0x7564E0) and for Intimidate's cell mode, a block holding a lit
            // cell on the City Plan (0x4ED9B0); elsewhere the click does nothing.
            clip.strip_cover.refresh(world);
            const game::SiteMask* plane = game::target_page_plane(
                clip.strip_cover.sites, clip.order_pending);
            if (plane == nullptr) return false;
            if (clip.map_zoom >= ui::kBookMapRoofLevel) return plane->test(hfc, hfr);
            // The City Plan's press (0x4ED9B0) acts on a block holding a lit cell.
            for (int r = hfr - hfr % 5; r < hfr - hfr % 5 + 5; ++r)
                for (int c = hfc - hfc % 5; c < hfc - hfc % 5 + 5; ++c)
                    if (plane->test(c, r)) return true;
            return false;
        }
    }
    if (tgc == game::StageTargetClass::Person) return false;
    // U8: a Ground area page's press acts only where its release would
    // toggle a cell (0x755FF0): the cell itself (mode 3) or any cell of its
    // block (modes 4 / 7) in the pick set; elsewhere the pointer denies.
    // U9.1: Set Up takes the staged type's sites only.
    if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness))
        return on_dia && setup_site_ok(world, clip.setup, hfc, hfr, human);
    // Go To (page 12, mode 1) lives where 0x7564E0 / 0x4ED9B0 act: a lit cell on the
    // Rooftop; anywhere on the City Plan (an unlit block still posts message 12).
    if (clip.order_pending == static_cast<int>(core::OrderKind::GoTo)) {
        if (!on_dia || !world.grid()) return false;
        if (clip.map_zoom < ui::kBookMapRoofLevel) return true;
        clip.strip_cover.refresh(world);
        return ground_pick_ok(clip, *world.grid(), hfc, hfr, human, core::OrderKind::GoTo);
    }
    return ui::book_hover_live(tgc, clip.map_zoom,
                               on_dia, cell_ok, intel,
                               near_p, snap_ok);
}

// The lieutenant the Lieutenant's Area layer allocates to (the
// plan's +480, 0x5E5C40 case 4: the card's lieutenant), SIZE_MAX = the layer
// is off or the card is not a lieutenant's.
std::size_t MapPage::lt_area_lieutenant() const {
    const BookState& clip = bx_.st;
    if (!clip.lt_area_on || clip.roster.empty()) return SIZE_MAX;
    const std::size_t ent = clip.roster[std::min(
        static_cast<std::size_t>(std::max(0, clip.roster_sel)),
        clip.roster.size() - 1)];
    const auto& all = bx_.app.world.entities().all();
    return ent < all.size() && all[ent].alive && all[ent].raw_tag == 28 &&
                   all[ent].type_index == 31   // B: tabs are class 31
               ? ent
               : SIZE_MAX;
}

bool MapPage::card_band_live() const {
    const BookState& clip = bx_.st;
    return ui::area_pick_mode(clip.order_pending) != 0 && !clip.area_band_dead &&
           !(clip.lt_area_on && lt_area_lieutenant() == SIZE_MAX);
}

bool MapPage::band_step(const PageSpace& ps, float press_x, float press_y,
                        float mx, float my, bool latched, bool released,
                        bool lmb_down) {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (clip.order_pending != clip.area_sel_kind || !clip.target_staged) {
        clip.area_sel.clear();
        clip.area_sel_kind = clip.order_pending;
    }
    const auto cancel = [&] {
        const bool was = clip.area_band;
        clip.area_band = false;
        clip.area_click_pending = false;
        return was;
    };
    // What enables the band (the plan's +432). Retail sets it for
    // the area pick modes 3 / 4 / 7 (0x759DA0) AND, on every draw, while the
    // Lieutenant's Area layer is on with a lieutenant on the card (0x756FE0
    // `+512 & 8` and +480 resolved), whatever the pick mode - so
    // the layer's drag needs no armed area order. A press that does not move
    // is the same band, one tile wide (lt_area_click notes it, the release
    // below applies it), and it does not recentre the map: retail's client
    // press 0x7564E0 (City Plan 0x4ED9B0) acts for the pick modes 1 / 5 / 2
    // and scrolls nothing (read, and pinned by
    // rev3_r6_lt_area_press_toggles_and_does_not_recentre).
    // Two retail quirks of +432 the recode had not ported.
    // Switching the layer off over an area card clears +432 with the layer
    // (the off message {0x800000, 8}), and nothing but the next arm sets it
    // again, so the card's band stays dead (BookState::area_band_dead). And
    // with the layer on but no lieutenant resolved (+480 null) the draw
    // 0x756FE0 clears +432 every frame: no band at all, the card's included
    // (had given a non-lieutenant card its own band back).
    const std::size_t lieut = lt_area_lieutenant();
    if ((!card_band_live() && lieut == SIZE_MAX) || !up() || !session_.view ||
        !world.grid() || !(clip.map_scale > 0))
        return cancel();
    const WidgetRect wr = book_map_wrect(clip, ps);
    const ui::BookMapProj pj = book_map_proj(clip, ps, world.grid());
    const auto cell_at = [&](float x, float y, int& c, int& r) {
        if (!point_in_rect(x, y, wr.x, wr.y, wr.w, wr.h)) return false;
        c = pj.cell_x(x - static_cast<float>(wr.x));
        r = pj.band_y(y - static_cast<float>(wr.y));
        return c >= 0 && r >= 0 &&
               c < static_cast<int>(world.grid()->fine_width()) &&
               r < static_cast<int>(world.grid()->fine_height());
    };
    // Only the anchor has to lie in the window (0x4ED310 / 0x755DA0: left of or above
    // the client -> +392 / +420 = -1). While the drag lock dword_7B3B7C is up the hit test
    // 0x735820 keeps the map the window under the mouse, so the rect follows the pointer
    // out of the map and over the other page; the release 0x4ED4F0 / 0x755FF0 clamps it to the
    // city alone, blocks that are scrolled out of view included.
    const auto end_cell = [&](float x, float y, int& c, int& r) {
        const int cw = static_cast<int>(world.grid()->fine_width());
        const int ch = static_cast<int>(world.grid()->fine_height());
        c = std::clamp(pj.cell_x(x - static_cast<float>(wr.x)), 0, cw - 1);
        r = std::clamp(pj.band_y(y - static_cast<float>(wr.y)), 0, ch - 1);
    };
    // Keep the actual press cell. The first held sample can already be
    // several blocks away, and the last movement can arrive with mouse-up.
    if (latched || (released && (clip.area_click_pending || clip.area_band))) {
        int c0 = 0, r0 = 0, c1 = 0, r1 = 0;
        if (!clip.area_band) {
            if (clip.area_click_pending) {
                c0 = clip.band_c0;
                // The click latch holds the unshifted point for a plain click.
                r0 = pj.band_y(press_y - static_cast<float>(wr.y));
                if (r0 < 0 || r0 >= static_cast<int>(world.grid()->fine_height())) return cancel();
            } else if (!cell_at(press_x, press_y, c0, r0)) {
                return false;
            }
            end_cell(mx, my, c1, r1);
            if (c0 != c1 || r0 != r1) {
                clip.area_band = true;
                clip.area_click_pending = false;
                clip.band_plan = clip.map_zoom < ui::kBookMapRoofLevel;
                clip.band_c0 = c0;
                clip.band_r0 = r0;
            }
        }
        if (clip.area_band) {
            end_cell(mx, my, c1, r1);
            clip.band_c1 = c1;
            clip.band_r1 = r1;
        }
        if (latched) return false;
    }
    // 0x755FF0 applies at the release, a 1-tile click included: the press
    // edge only noted the pick (armed_click / lt_area_click). The layer's
    // arm comes first and, as for a drag below, alone.
    if (clip.area_click_pending && !lmb_down) {
        clip.area_click_pending = false;
        if (lieut != SIZE_MAX)   // The layer's one-block pick
            (void)bx_.app.cmd.toggle_lieutenant_area(
                {static_cast<std::uint32_t>(lieut) + 1, clip.band_c0 / 5,
                 clip.band_r0 / 5, clip.band_c0 / 5, clip.band_r0 / 5});
        else
            area_toggle(clip.band_c0, clip.band_r0, clip.band_c0, clip.band_r0);
        clip.map_dirty = true;
        return false;
    }
    if (!released || !clip.area_band) return false;
    clip.area_band = false;
    const int c0 = std::min(clip.band_c0, clip.band_c1);
    const int c1 = std::max(clip.band_c0, clip.band_c1);
    const int r0 = std::min(clip.band_r0, clip.band_r1);
    const int r1 = std::max(clip.band_r0, clip.band_r1);
    // 0x755FF0 (City Plan 0x4ED4F0): the `+512 & 8` arm toggles the card
    // lieutenant's blocks. G8: with an area card armed as
    // well, retail enters the card's arm after it, and that arm does
    // nothing. The layer's arm walks the band with the row variable both
    // arms read (0x75623E-0x75624C leaves var_10 at the last row + 1; the
    // City Plan's `++v3` likewise), so the card's loops see an empty band
    // and only its notice (op 14) is posted. This is the original's
    // behaviour and it is kept: while the layer is on, a drag or a press
    // never reaches the card's own area. (The two are up together only when
    // the layer is switched on over the card: arm_job_card.)
    if (lieut != SIZE_MAX) {
        const CmdResult res = bx_.app.cmd.toggle_lieutenant_area(
            {static_cast<std::uint32_t>(lieut) + 1, c0 / 5, r0 / 5, c1 / 5, r1 / 5});
        (void)res;
    } else {
        area_toggle(c0, r0, c1, r1);
    }
    clip.map_dirty = true;
    bx_.cues.play(UiCue::Click);
    return true;
}

void MapPage::area_toggle(int c0, int r0, int c1, int r1) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    const core::CityGrid& g = *world.grid();
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    const int kind = clip.order_pending;
    const int human = static_cast<int>(human_gang_slot(world));
    // U8: the same set the overlay lights (pick_mask). It was stage_cell_ok
    // for every kind (9b290131), so Patrol / Ambush / Recruit took only known
    // buildings and Explore, whose targets are the UNKNOWN ones, none at all.
    const std::vector<std::uint8_t> eligible = pick_mask(clip, world, g, human, kind);
    clip.area_sel.resize(eligible.size(), 0);
    clip.area_sel_kind = kind;
    clip.recruit_plain_prompt = false;   // 0x5B7AD0 ran (page 11 -> "/ hood")
    clip.sel_cleared = false;   // The plane is a live selection again
    const int amode = ui::area_pick_mode(kind);
    if (clip.band_plan && amode != 0) {
        // The City Plan child's release 0x4ED4F0 - one rule per touched BLOCK, no
        // footprint call.
        ui::city_plan_band_apply(eligible, clip.area_sel, fw, fh, c0 / 5, r0 / 5, c1 / 5,
                                 r1 / 5);
    } else if (amode == 3) {
        // 0x755FF0 mode 3 - pass 1 toggles the eligible cells and records the
        // post-toggle state; pass 2 paints / clears each recorded type 1..10
        // cell's footprint (vt+0x70 = 0x528660 / 0x528930) in record order, so a drag over
        // two cells of one building ends with the LAST record's verdict. The footprint
        // ignores the eligibility plane (retail). An off-map press is dropped by cell_at
        // (retail anchors it inside the client and clamps: a one-tile edge case).
        const auto recs = ui::band_toggle_cells(eligible, clip.area_sel, fw, fh, c0, r0, c1, r1);
        const data::EconState* econ = world.economy() ? &world.economy()->state() : nullptr;
        for (const ui::CellToggle& t : recs) {
            const core::Cell* cp =
                g.at(static_cast<std::uint32_t>(t.c), static_cast<std::uint32_t>(t.r));
            if (cp && cp->type >= 1 && cp->type <= 10)
                game::footprint_paint(g, econ, t.c, t.r, t.on, clip.area_sel);
        }
    } else {
        ui::band_apply(amode, eligible, clip.area_sel, fw, fh, c0, r0, c1, r1);
    }
    // The first selected cell anchors the order record (0x5B8DC0's dest).
    int fc = -1, fr = -1;
    for (int r = 0; r < fh && fc < 0; ++r)
        for (int c = 0; c < fw; ++c)
            if (clip.area_sel[static_cast<std::size_t>(r) * fw + c]) {
                fc = c;
                fr = r;
                break;
            }
    clip.target_victim = SIZE_MAX;
    clip.target_place = 0;   // econ2: an entity row or none
    if (fc < 0) {
        clip.area_sel.clear();
        clip.target_staged = false;
        clip.order_status = "Pick a target on the map.";
        if (kind == static_cast<int>(core::OrderKind::IntimidatePerson)) {
            // Message 14 runs 0x5B7AD0 on every apply, an empty plane included.
            clip.target_fc = clip.target_fr = -1;
            person_pick_refresh();
        }
        return;
    }
    clip.target_fc = fc;
    clip.target_fr = fr;
    clip.target_staged = true;
    clamp_staged_crew(clip);     // 0x5B5340
    clip.order_status.clear();   // Retail prints no status here
    // Intimidate's page offers "/ person" (+12648): 0x5B7AD0 decides person or
    // territory from the selection.
    if (kind == static_cast<int>(core::OrderKind::IntimidatePerson)) person_pick_refresh();
}

// (person click; HL1.4). The person pages (Bribe 13, Intimidate 14,
// Kidnap 17, Assault 19, Kill 22) set +12648. A press on a cell lit in the page plane
// (0x7564E0 on the Rooftop needs 0x401CC1 on the eligibility plane; modes 1 / 5) clears
// the selection and sets the cell plus its footprint, or clears it when the cell was
// already selected; message 12 then runs 0x5B7AD0, whose person branch (+12648 set,
// fewer than two buildings selected per 0x5B0FE0, page != 11) reads the 0x5AB150 row
// table (+0x33DC) at the first selected cell (0x411F90) and hands that entry to 0x5B85F0:
// the selection is cleared, then a person re-selects his own cell and its footprint and
// becomes the card's target (+12644); no person leaves no selection and "Select person"
// (+12641, confirm off). An unlit cell: nothing.
void MapPage::person_click(int fc, int fr, bool on_map) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!on_map || !world.grid()) return;
    // Intimidate picks in cell mode 3 (0x409): the press only anchors the band (0x754E30 ->
    // 0x755DA0); the release applies it (Rooftop 0x755FF0 per cell + footprint, City Plan
    // 0x4ED4F0 per block) and message 14 runs the person / territory refresh. There
    // is no lit-cell gate on the press.
    if (ui::area_pick_mode(clip.order_pending) != 0) {
        clip.area_click_pending = true;
        clip.band_c0 = fc;
        clip.band_r0 = fr;
        clip.band_plan = clip.map_zoom < ui::kBookMapRoofLevel;
        bx_.cues.play(UiCue::Click);
        return;
    }
    clip.strip_cover.refresh(world);
    const game::SiteMask* plane =
        game::target_page_plane(clip.strip_cover.sites, clip.order_pending);
    if (plane == nullptr) return;
    const core::CityGrid& g = *world.grid();
    const auto master_of_xy = [&](int x, int y) {
        const core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        if (c && c->master_col != 0xFFFF && c->master_row != 0xFFFF)
            return std::pair<int, int>{c->master_col, c->master_row};
        return std::pair<int, int>{x, y};
    };
    // One building, read as 0x528C00 reads it from (ax, ay): types 3 / 5 / 9 the cells
    // sharing its master, 6 / 7 / 8 / 10 the cells of its type in its block, any other
    // type the cell alone.
    const auto same_building = [&](int ax, int ay, int x, int y) {
        if (ax == x && ay == y) return true;
        const core::Cell* a = g.at(static_cast<std::uint32_t>(ax), static_cast<std::uint32_t>(ay));
        const core::Cell* b = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        if (!a || !b || ax / 5 != x / 5 || ay / 5 != y / 5) return false;
        if (a->type == 3 || a->type == 5 || a->type == 9)
            return (b->type == 3 || b->type == 5 || b->type == 9) &&
                   master_of_xy(ax, ay) == master_of_xy(x, y);
        if (a->type == 7) {   // 0x528C00: only when 0x528500 == 9
            const core::Economy* ec = world.economy();
            return ec && b->type == 7 && game::size_class(g, ec->state(), ax, ay) == 9;
        }
        if (a->type >= 6 && a->type <= 10) return b->type == a->type;
        return false;
    };
    // The selection a staged person leaves (0x5B85F0): his cell and its building.
    const auto selected = [&](int x, int y) {
        // sel_cleared: message 22 emptied the plane and left the card's target.
        if (!clip.target_staged || clip.sel_cleared || clip.target_fc < 0 || clip.target_fr < 0) return false;
        return same_building(clip.target_fc, clip.target_fr, x, y);
    };
    int pick_c = -1, pick_r = -1;   // the selection's first cell after the press
    if (clip.map_zoom >= ui::kBookMapRoofLevel) {
        // 0x7564E0: the cell must be lit; a selected cell clears, else it is the selection.
        if (!plane->test(fc, fr)) return;
        if (!selected(fc, fr)) {
            pick_c = fc;
            pick_r = fr;
        }
    } else {
        // The City Plan's press 0x4ED9B0 (modes 1 / 5) walks the block's 25
        // cells y outer, x inner. For a lit cell: a selected one clears its bit (L130);
        // otherwise the FIRST such cell clears the whole selection, so every
        // later selected lit cell counts as unselected. The first counted cell with no
        // size yet is noted with 0x528500's size class (a church 3; type 0 /
        // >= 11 give 0, so the next counted cell is noted instead) and v32 counts them
        // all. v32 != 0 && v32 != size: message 22 (the selection stays emptied, the
        // card's target is NOT refreshed, the map centres on the block, here the Rooftop
        // rung, 0x5E5050). v32 == size: that cell + footprint is the selection.
        // v32 == 0, even with nothing lit: message 12 on the selection as left.
        const int bx = fc - fc % 5, by = fr - fr % 5;
        const core::Economy* econ = world.economy();
        const auto cell_size = [&](int c, int r) {
            const core::Cell* cp =
                g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (!cp || !econ) return 0;
            if (cp->type == 7 && g.charity_subkind(static_cast<std::uint32_t>(c),
                                                   static_cast<std::uint32_t>(r)) == 1)
                return 3;
            return game::size_class(g, econ->state(), c, r);
        };
        int lit = 0, count = 0, size = 0;
        bool cleared = false;
        for (int r = by; r < by + 5; ++r)
            for (int c = bx; c < bx + 5; ++c) {
                if (!plane->test(c, r)) continue;
                ++lit;
                if (!cleared && selected(c, r)) continue;
                cleared = true;
                if (size == 0) {
                    pick_c = c;
                    pick_r = r;
                    size = cell_size(c, r);
                }
                ++count;
            }
        if (lit == 0) {   // 0x4ED9B0: message 12 anyway
            clip.sel_cleared = false;
            person_pick_refresh();
            bx_.cues.play(UiCue::Click);
            return;
        }
        if (count != 0 && count != size) {
            clip.area_sel.clear();
            clip.sel_cleared = true;   // the selection plane is empty; target_* stay
            clip.map_zoom = ui::kBookMapRoofLevel;
            clip.map_cx = ui::book_cell_world(bx + 2);
            clip.map_cy = ui::book_cell_world(by + 2);
            clip.map_dirty = true;
            bx_.cues.play(UiCue::Click);
            return;
        }
        if (count == 0) pick_c = pick_r = -1;
    }
    clip.sel_cleared = false;
    clip.area_sel.clear();
    clip.target_fc = pick_c;
    clip.target_fr = pick_r;
    person_pick_refresh();
    bx_.cues.play(UiCue::Click);
}

// (Go To plane gate): Go To is page 12, mode 1 on both views (0x5B5340:
// the 0x609060 pavement plane is the eligibility plane, +11733 the single-location card).
//  * Rooftop 0x7564E0: only a pressed cell lit in the plane acts - nothing else
//    moves, no status, no sound call; a selected cell is deselected, else the cell is the
//    selection; message 12 then runs 0x5B7AD0 (location_refresh: the 0x411F90 cell is the
//    target, an empty selection reads "Select location").
//  * City Plan 0x4ED9B0 modes 1 / 5: the block's 25 cells are walked y outer, x
//    inner. Go To's lit cells are type 0, so the size (0x528500) stays 0 and any counted
//    cell posts message 22 (the plane empties, the card keeps its target, the map goes to
//    the Rooftop centred on 96 (5 (c / 5) + 2) + 48, no refresh); no lit cell, or only the
//    selected one, posts message 12 on the selection as left.
// The mode-1 building pages (Buy, Run, Guard, Smash, Torch, Bomb) share this retail code
// path; they keep the recode's stage rule until their own port (step 7, reported).
void MapPage::goto_press(int fc, int fr, bool on_map) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!on_map || !world.grid()) return;
    const core::CityGrid& g = *world.grid();
    clip.strip_cover.refresh(world);
    const int human = human_gang_idx(world);
    const auto lit = [&](int c, int r) {
        return ground_pick_ok(clip, g, c, r, human, core::OrderKind::GoTo);
    };
    const auto selected = [&](int c, int r) {
        return clip.target_staged && !clip.sel_cleared && clip.target_fc == c &&
               clip.target_fr == r;
    };
    const auto unstage = [&] {   // 0x5B7AD0 on an empty selection: "Select location"
        clip.target_staged = false;
        clip.sel_cleared = false;
        clip.order_status.clear();
    };
    const auto stage = [&](int c, int r) {   // 0x5B7AD0 on a one-cell selection
        clip.target_fc = c;
        clip.target_fr = r;
        clip.target_victim = SIZE_MAX;
        clip.target_place = 0;   // econ2: an entity row or none
        clip.target_staged = true;
        clip.sel_cleared = false;
        clamp_staged_crew(clip);   // 0x5B5340
        clip.order_status.clear();
    };
    clip.map_dirty = true;
    if (clip.map_zoom >= ui::kBookMapRoofLevel) {
        if (!lit(fc, fr)) {
            clip.map_dirty = false;
            return;
        }
        if (selected(fc, fr)) unstage();
        else stage(fc, fr);
        bx_.cues.play(UiCue::Click);
        return;
    }
    const int bx = fc - fc % 5, by = fr - fr % 5;
    int n_lit = 0, count = 0;
    bool cleared = false, own_cleared = false;
    for (int r = by; r < by + 5; ++r)
        for (int c = bx; c < bx + 5; ++c) {
            if (!lit(c, r)) continue;
            ++n_lit;
            if (!cleared && selected(c, r)) {
                own_cleared = true;   // L130: the selected cell clears its own bit
                continue;
            }
            cleared = true;           // the first unselected one clears the lot
            ++count;
        }
    if (count != 0) {                 // message 22: nothing is refreshed
        clip.sel_cleared = true;
        clip.map_zoom = ui::kBookMapRoofLevel;
        clip.map_cx = ui::book_cell_world(bx + 2);
        clip.map_cy = ui::book_cell_world(by + 2);
        bx_.cues.play(UiCue::Click);
        return;
    }
    if (own_cleared || clip.sel_cleared) unstage();   // message 12 on the emptied selection
    bx_.cues.play(UiCue::Click);
}

void MapPage::person_pick_refresh() const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    clip.map_dirty = true;
    clip.target_victim = SIZE_MAX;
    clip.target_place = 0;   // econ2: an entity row or none
    clip.recruit_plain_prompt = false;   // 0x5B7AD0 ran
    const auto clear = [&] {
        // 0x5B85F0(0): no selection, no target, "Select person".
        clip.area_sel.clear();
        clip.target_staged = false;
        clip.order_status = "Select person";
    };
    if (!world.grid()) return clear();
    const core::CityGrid& g = *world.grid();
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    int fc = -1, fr = -1;
    if (!clip.area_sel.empty()) {
        // 0x5B0FE0: the selected building masters; two or more is a territory.
        std::vector<std::pair<int, int>> masters;
        for (int r = 0; r < fh; ++r)
            for (int c = 0; c < fw; ++c) {
                const std::size_t i =
                    static_cast<std::size_t>(r) * fw + static_cast<std::size_t>(c);
                if (i >= clip.area_sel.size() || !clip.area_sel[i]) continue;
                const core::Cell* cc =
                    g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
                if (!cc || cc->type < 1 || cc->type > 10) continue;
                std::pair<int, int> m =
                    cc->master_col != 0xFFFF && cc->master_row != 0xFFFF
                        ? std::pair<int, int>{cc->master_col, cc->master_row}
                        : std::pair<int, int>{c, r};
                if (cc->type == 6 || cc->type == 7 || cc->type == 8) {
                    // 0x5C4610 (the 0x408AEE bit of 0x5B0FE0): a compound counts ONCE - its
                    // canonical cell (0x5C4950 / 0x5C4700 / 0x5C4A60: the least x, then least
                    // y, cell of the same type - same charity sub-kind / civic kind - in the
                    // block; CHOICE: the whole block stands for retail's 3x3 offset window).
                    const int bx0 = c - c % 5, by0 = r - r % 5;
                    std::pair<int, int> best{c, r};
                    for (int yy = by0; yy < by0 + 5 && yy < fh; ++yy)
                        for (int xx = bx0; xx < bx0 + 5 && xx < fw; ++xx) {
                            const core::Cell* o = g.at(static_cast<std::uint32_t>(xx),
                                                       static_cast<std::uint32_t>(yy));
                            if (!o || o->type != cc->type) continue;
                            if (cc->type == 7 &&
                                g.charity_subkind(static_cast<std::uint32_t>(xx),
                                                  static_cast<std::uint32_t>(yy)) !=
                                    g.charity_subkind(static_cast<std::uint32_t>(c),
                                                      static_cast<std::uint32_t>(r)))
                                continue;
                            if (cc->type == 8 && o->civic_kind != cc->civic_kind) continue;
                            if (xx < best.first || (xx == best.first && yy < best.second))
                                best = {xx, yy};
                        }
                    m = best;
                }
                if (std::find(masters.begin(), masters.end(), m) == masters.end())
                    masters.push_back(m);
            }
        (void)ui::sel_first_0x411f90(clip.area_sel, fw, fc, fr);   // 0x411F90's cell
        if (masters.size() >= 2) {
            // The territory branch ("Territory selected"): the person target is dropped.
            clip.target_staged = true;
            clip.order_status.clear();
            return;
        }
    } else {
        fc = clip.target_fc;
        fr = clip.target_fr;
    }
    if (fc < 0 || fr < 0) return clear();
    clip.strip_cover.refresh(world);
    const game::PageRow row = game::page_row_entry(clip.strip_cover.sites, clip.order_pending, g,
                                                   world.entities().all(), fc, fr,
                                                   world.economy() ? &world.economy()->state()
                                                                   : nullptr);
    const std::size_t p = row.ent;
    if (p == SIZE_MAX && row.place.place != 0) {
        // (lane econ2): a keeper / org row. 0x5B85F0 re-selects the entry's
        // own cell and its footprint (vt+0x70) and takes it as +12644, as for a person.
        clip.area_sel.clear();
        if (ui::area_pick_mode(clip.order_pending) != 0) {
            clip.area_sel.assign(static_cast<std::size_t>(fw) * fh, 0);
            game::footprint_paint(g, world.economy() ? &world.economy()->state() : nullptr,
                                  row.place.col, row.place.row, true, clip.area_sel);
            clip.area_sel[static_cast<std::size_t>(row.place.row) * fw + row.place.col] = 1;
            clip.area_sel_kind = clip.order_pending;
        }
        clip.target_fc = row.place.col;
        clip.target_fr = row.place.row;
        clip.target_victim = SIZE_MAX;
        clip.target_place = row.place.place;
        clip.target_org = row.place.org;
        clip.target_staged = true;
        clamp_staged_crew(clip);
        clip.order_status.clear();
        return;
    }
    if (p == SIZE_MAX) return clear();
    // 0x5B85F0(person): his own cell and its footprint (vt+0x70) are the selection.
    const core::Entity& e = world.entities().all()[p];
    clip.area_sel.clear();
    if (ui::area_pick_mode(clip.order_pending) != 0) {
        clip.area_sel.assign(static_cast<std::size_t>(fw) * fh, 0);
        const core::Cell* ec = g.at(e.fine_col, e.fine_row);
        clip.area_sel[static_cast<std::size_t>(e.fine_row) * fw + e.fine_col] = 1;
        if (ec && ec->type >= 1 && ec->type <= 10) {
            const int mc = ec->master_col != 0xFFFF ? ec->master_col : e.fine_col;
            const int mr = ec->master_row != 0xFFFF ? ec->master_row : e.fine_row;
            for (int r = 0; r < fh; ++r)
                for (int c = 0; c < fw; ++c) {
                    const core::Cell* cc =
                        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
                    if (!cc) continue;
                    if ((c == mc && r == mr) || (cc->master_col == mc && cc->master_row == mr))
                        clip.area_sel[static_cast<std::size_t>(r) * fw + c] = 1;
                }
        }
        clip.area_sel_kind = clip.order_pending;
    }
    clip.target_fc = e.fine_col;
    clip.target_fr = e.fine_row;
    clip.target_victim = p;
    clip.target_place = 0;   // econ2: an entity row or none
    clip.target_staged = true;
    clamp_staged_crew(clip);   // 0x5B5340
    clip.order_status.clear();
    std::printf("[stage] kind 0x%02X person %zu at %d,%d (row table)\n", clip.order_pending, p,
                static_cast<int>(e.fine_col), static_cast<int>(e.fine_row));
}

void MapPage::armed_click(const PageSpace& cps, float click_x,
                          float click_y) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    int fc = pj.cell_x(click_x - static_cast<float>(wr.x));
    int fr = pj.cell_y(click_y - static_cast<float>(wr.y));
    const int fine_w = world.grid() ? static_cast<int>(world.grid()->fine_width()) : 0;
    const int fine_h = world.grid() ? static_cast<int>(world.grid()->fine_height()) : 0;
    const bool on_map = fc >= 0 && fr >= 0 && fc < fine_w && fr < fine_h;
    const auto tgc =
        game::stage_target_class(static_cast<core::OrderKind>(
            clip.order_pending));
    // Armed-click zoom grading (ui/book_map.h): the retail two-stage GROUND
    // pick (the City-Plan click zooms to Rooftop; the Rooftop click
    // stages the pavement point).
    // U8: not for the area pages (pick modes 3 / 4 / 7: Recruit, Explore,
    // Patrol, Ambush, ...) - the City Plan child applies their band itself
    // (0x4ED4F0, the 0x755FF0 shape) and the Recruit walkthrough clicks
    // the highlighted blocks straight from the City Plan.
    // An area page's press only anchors the band (0x754E30 -> 0x755DA0):
    // no stage test, no snap, no navigation on a miss, no deny line, no Invalid cue. An
    // off-map press does nothing. The release applies the band (area_toggle).
    if (tgc != game::StageTargetClass::Person && ui::area_pick_mode(clip.order_pending) != 0 &&
        clip.order_pending != static_cast<int>(core::OrderKind::SetUpBusiness)) {
        if (!on_map) return;
        clip.area_click_pending = true;
        clip.band_c0 = fc;
        clip.band_r0 = fr;
        clip.band_plan = clip.map_zoom < ui::kBookMapRoofLevel;
        bx_.cues.play(UiCue::Click);
        return;
    }
    // Go To (page 12, mode 1) is the retail single press.
    if (clip.order_pending == static_cast<int>(core::OrderKind::GoTo)) {
        goto_press(fc, fr, on_map);
        return;
    }
    const int zstep =
        on_map && ui::area_pick_mode(clip.order_pending) == 0
            ? ui::book_pick_zoom_step(tgc, clip.map_zoom)
            : -1;
    if (zstep >= 0) {
        clip.map_zoom = zstep;
        clip.map_cx = ui::book_cell_world(fc);
        clip.map_cy = ui::book_cell_world(fr);
        clip.map_dirty = true;
        clip.order_status =
            zstep == 2
                ? "Rooftop view - place the order."
                : "City Plan - pick the target.";
        bx_.cues.play(UiCue::Click);
        return;
    }
    // The gate (game/target_gate.h —
    // ledger2 row 11 + the features obs-1 join): retail
    // gates at the target stage through known-lists, so
    // business-entity verbs stage only KNOWN (or
    // player-run) building masters, person verbs only a
    // resolved visible+identity-known person (unknown
    // rivals look like civilians — the 0x70C6F1 deny),
    // and ground verbs keep the open map. Refusals ride
    // the established off-map deny surface (status line
    // + snd_invalid — retail's 0x408C01 beep class).
    const int human = human_gang_idx(world);
    bool staged = false;
    std::size_t victim = SIZE_MAX;
    // (person click): the person pages pick through their plane and the 0x5AB150
    // row table (person_click). The recode's nearest-valid-person-within-6 staging is gone.
    if (tgc == game::StageTargetClass::Person) {
        person_click(fc, fr, on_map);
        return;
    }
    if (on_map) {
        if (tgc ==
                   game::StageTargetClass::KnownBuilding) {
            // Kind-aware — Buy Premises stages
            // only what its settlement can transfer
            // (the shared buy_target_class contract).
            const auto pk2 = static_cast<core::OrderKind>(
                clip.order_pending);
            staged = world.grid() &&
                     building_stage_ok(clip,
                         *world.grid(), fc, fr, human,
                         pk2);
            // Rooftop edge forgiveness: a
            // street-pixel miss along a business edge
            // snaps to the nearest valid cell within 2
            // (the person-pick <=6 precedent;
            // book_snap_radius = 0 below Rooftop,
            // where a miss navigates instead).
            if (!staged && world.grid()) {
                const core::CityGrid& sg = *world.grid();
                const int rad = snap_radius(sg, fc, fr, clip.map_zoom);
                int bd = INT_MAX, bc = -1, brr = -1;
                for (int dr2 = -rad; dr2 <= rad; ++dr2)
                    for (int dc2 = -rad; dc2 <= rad;
                         ++dc2) {
                        const int md = std::abs(dc2) +
                                       std::abs(dr2);
                        if (md == 0 || md > rad ||
                            md >= bd)
                            continue;
                        const int c2 = fc + dc2;
                        const int r2 = fr + dr2;
                        if (c2 < 0 || r2 < 0 ||
                            c2 >= static_cast<int>(
                                      sg.fine_width()) ||
                            r2 >= static_cast<int>(
                                      sg.fine_height()))
                            continue;
                        if (building_stage_ok(clip,
                                sg, c2, r2, human,
                                pk2)) {
                            bd = md;
                            bc = c2;
                            brr = r2;
                        }
                    }
                if (bc >= 0) {
                    fc = bc;   // snapped pick — the
                    fr = brr;  // status + red bake
                    staged = true;   // follow it
                }
            }
        } else if (clip.order_pending ==
                   static_cast<int>(core::OrderKind::SetUpBusiness)) {
            // U9.1: a site of the staged type only (pick_setup_site_ok).
            // GAPUI (0x4ED9B0 mode 6 / 0x756A60): the City Plan picks a BLOCK (the count of the
            // staged mask's cells in it equals the size; 8 / 9 always), a block that does not
            // match zooms the Rooftop onto its centre (message 22); the Rooftop picks the footprint
            // round a valid anchor cell. The staged cell is the anchor; the footprint follows it.
            if (clip.setup.kind < 0 || !on_map) {
                staged = false;
            } else if (clip.map_zoom < ui::kBookMapRoofLevel) {
                int ac = fc, ar = fr;
                staged = setup_plan_pick(clip.setup, fc, fr, &ac, &ar);
                fc = ac;   // the anchor (picked), or the block centre the zoom centres on
                fr = ar;
                if (staged && setup_footprint(clip.setup.size, fc, fr).empty()) staged = false;
                // CHOICE (kept from U9): an illegal row's land-value window still refuses at the
                // stage, and a size 8 / 9 block that is no valid site is selected as retail does
                // but the card (setup_ready) stays unconfirmable.
                if (staged && clip.setup.mode == 2)
                    staged = setup_site_ok(world, clip.setup, fc, fr, human);
            } else {
                staged = !setup_rooftop_pick(clip.setup, fc, fr).empty() &&
                         setup_site_ok(world, clip.setup, fc, fr, human);
            }
        } else {
            staged = true;
        }
    }
    // (8): an area page's single click toggles one cell / block ("added to
    // or removed from the selection using single clicks").
    if (staged && victim == SIZE_MAX &&
        ui::area_pick_mode(clip.order_pending) != 0) {
        clip.area_click_pending = true;
        clip.band_c0 = fc;
        clip.band_r0 = fr;
        bx_.cues.play(UiCue::Click);
        return;
    }
    if (staged) {
        // The pick commits ONLY on a valid stage
        // (a later misclick must not wipe a
        // held pick — retail's job card keeps its
        // target until replace/cancel/confirm).
        clip.target_fc = fc;
        clip.target_fr = fr;
        clip.target_victim = victim;
        clip.target_place = 0;   // econ2: an entity row or none
        clip.target_staged = true;
        if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
            clip.setup.mode == 2)
            setup_row_staged(clip, world);
        clamp_staged_crew(clip);
        clamp_staged_crew(clip);   // 0x5B5340
        clip.map_dirty = true;   // red target bake
        // U1: name the staged target like the retail
        // job card (venue / street form, no cells).
        clip.order_status.clear();   // Retail prints no status here
        std::printf("[stage] kind 0x%02X target %d,%d "
                    "staged%s\n",
                    clip.order_pending, fc, fr,
                    clip.target_victim != SIZE_MAX
                        ? " (person)"
                        : "");
        bx_.cues.play(UiCue::Click);
    } else {
        // Non-destructive deny: status + beep
        // only — an already-staged pick (and its red
        // bake) survives the misclick untouched.
        // The unknown-target deny gets its
        // own TEACHING line — a mask-0 building pick is
        // "you haven't scouted this", not "nothing
        // there" (the shared misclick string taught
        // nothing; retail had no deny string at all, so
        // the split is a recode-surface refinement).
        // Beep + no-stage (the retail deny surface)
        // unchanged on every arm. Phrasing sized to the
        // status band (the long report suggestion ran
        // under the roster card strip); the deck slide
        // carries the full walk-a-man-past lesson.
        const bool intel_deny =
            on_map &&
            tgc == game::StageTargetClass::KnownBuilding &&
            game::stage_reads_knownness(static_cast<core::OrderKind>(clip.order_pending)) &&
            world.grid() &&
            game::stage_deny_is_intel(*world.grid(), fc,
                                      fr, human);
        // (player report 2026-12-05: "Extort / Collect zoom the map in"):
        // not for the area pages (pick modes 3 / 4 / 7: Extort, Collect, ...). The City
        // Plan child applies their band itself (0x4ED4F0 / 0x755FF0); a press on an unlit
        // cell toggles nothing and stays on the City Plan, as the armed-click zoom above
        // already skips them.
        if (on_map && ui::area_pick_mode(clip.order_pending) == 0 &&
            ui::book_miss_navigates(clip.map_zoom,
                                    intel_deny)) {
            // A generic City-Plan miss
            // NAVIGATES — zoom to Rooftop centred on
            // the pick (the two-stage shape); a
            // plan fine cell is ~6 px, so the miss is
            // aim noise, not a target claim. Rooftop
            // misses and the intel deny (teaching
            // line) keep the beep below.
            clip.map_zoom = 2;
            clip.map_cx = ui::book_cell_world(fc);
            clip.map_cy = ui::book_cell_world(fr);
            clip.map_dirty = true;
            clip.order_status =
                "Rooftop view - pick the target.";
            std::printf("[stage] kind 0x%02X miss %d,%d"
                        " -> rooftop\n",
                        clip.order_pending, fc, fr);
            bx_.cues.play(UiCue::Click);
        } else {
        clip.order_status =
            intel_deny ? "Unknown place - scout it first."
                       : "";   // Retail only plays NotValid
        std::printf("[stage] kind 0x%02X pick %d,%d "
                    "DENIED (%s)\n",
                    clip.order_pending, fc, fr,
                    !on_map ? "off-map"
                    : tgc == game::StageTargetClass::Person
                        ? "no known person"
                    : intel_deny ? "unknown target"
                                 : "no business there");
        bx_.cues.play(UiCue::Invalid);
        }
    }
}

// The press on the map client while the Lieutenant's Area layer
// owns the pointer (nothing armed, or the layer switched on over an armed
// area card: layout's layer_press). Like an area page's single click it only
// notes the cell; the release toggles its block (0x755FF0 runs at the
// release, a one-tile pick included). It does not recentre the map: the band
// reads the press point through the same projection a moment later.
void MapPage::lt_area_click(const PageSpace& cps, float click_x,
                            float click_y, bool cue) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!world.grid()) return;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const int fc = pj.cell_x(click_x - static_cast<float>(wr.x));
    const int fr = pj.cell_y(click_y - static_cast<float>(wr.y));
    if (fc < 0 || fr < 0 || fc >= static_cast<int>(world.grid()->fine_width()) ||
        fr >= static_cast<int>(world.grid()->fine_height()))
        return;
    clip.area_click_pending = true;
    clip.band_c0 = fc;
    clip.band_r0 = fr;
    if (cue) bx_.cues.play(UiCue::Click);
}

// The unarmed, layer-off press on the book map. The
// map stands for the City Plan child at the City Plan level and the Rooftop child at the
// Rooftop level; neither scrolls on a client press.
//  * City Plan (0x4EC770): WHILE THE LEFT BUTTON IS HELD on the client, every frame
//    the block under the pointer, when on the map, gets the 0x4EC3D0 label for 4 s: its
//    zone's text (block +0x64), w = text + 6, h = font + 6, above the pointer
//    ((x - w / 2, y - h - 5)), pushed back inside the client (right / bottom edge, then
//    x < 0 -> 4, y < 0 -> 0). TextFont, plate 253, 2-px rule 213, text 134 (press_label).
//  * Rooftop (0x754E30 -> 0x754420, every frame the button is held on the client):
//    the press edge this[99] is armed while the button is up; a press inside the live chip
//    while it is armed opens the business popup 0x752BD0 on the chip's cell and swallows the
//    press (0x7659E0); else the cell under ((x + scroll) / 20, (y + scroll + 2) / 20, C++
//    truncation: idiv): none -> nothing; one -> the edge drops (the chip is not touched), then
//    a typed cell (vt+0x20 > 0) pressed while the double-click pulse dword_7B3B78 holds and
//    it is the cell the last chip was made for (dword_902C6C) opens the popup (+ swallow,
//    chip off), else gets the 0x754570 chip for 4 s and becomes dword_902C6C. A cell of type
//    0 / a negative type changes nothing: the old chip stays.
// The popup itself is the shell's (biz_open_fc / _fr): retail's factory makes
// it on top of the z-list (0x62CC00 afterSlot -1) and the book's window never
// raises itself over it (MgmtPanel ctor 0x5FC220: this[14] = 0, so the
// click raise 0x7357E0 does nothing).
// The widget's press: latch the press for the per-frame service and run its first frame.
void MapPage::plain_press(const PageSpace& cps, float click_x,
                          float click_y) const {
    BookState& clip = bx_.st;
    if (!bx_.app.world.grid()) return;
    const int level = clip.map_zoom;
    if (level != ui::kBookMapPlanLevel && level < ui::kBookMapRoofLevel) return;
    clip.plain_held = true;
    plain_service(cps, click_x, click_y);
}

// Per frame (BookScreen::input, after band_step): the held-button service 0x4EC770 / 0x754E30
// run every tick. `active` = the book's map is the thing under the keyboard (open, no
// news / save page / confirm). The press edge is armed on every frame the button is up.
void MapPage::plain_hold(const PageSpace& ps, float mx, float my, bool lmb_down, bool active) {
    BookState& clip = bx_.st;
    if (!lmb_down) {
        clip.plain_held = false;
        clip.press_edge = true;   // 0x754E30: if (!dword_7B3B70) this[99] = 1
        return;
    }
    if (!clip.plain_held) return;
    const core::World& world = bx_.app.world;
    const int level = clip.map_zoom;
    if (!active || !up() || !world.grid() || !session_.view || clip.order_pending >= 0 ||
        (level != ui::kBookMapPlanLevel && level < ui::kBookMapRoofLevel)) {
        clip.plain_held = false;
        return;
    }
    const WidgetRect wr = book_map_wrect(clip, ps);
    if (!point_in_rect(mx, my, wr.x, wr.y, wr.w, wr.h)) return;   // this[37] == 9: the client
    plain_service(ps, mx, my);
}

void MapPage::plain_service(const PageSpace& cps, float click_x, float click_y) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!world.grid()) return;
    const core::CityGrid& g = *world.grid();
    const int level = clip.map_zoom;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const float rx = click_x - static_cast<float>(wr.x);
    const float ry = click_y - static_cast<float>(wr.y);
    BookState::MapLabel& lb = clip.map_label;
    const AppAssets& as = bx_.app.assets;
    // 0x4EC3D0 / 0x754570: TextFont (dword_80C3CC, 0x62C6D0).
    const SprFont* f = as.ui_font ? &*as.ui_font : nullptr;
    const auto place = [&](std::string text, int fc, int fr) {
        const int w = ui::press_label_w(f, text);
        const int h = ui::press_label_h(f);
        int x = static_cast<int>(rx) - (w >> 1);
        int y = static_cast<int>(ry) - h - 5;
        if (x + w > wr.w) x = wr.w - w;
        if (y + h > wr.h) y = wr.h - h;
        if (x < 0) x = 4;
        if (y < 0) y = 0;
        lb.active = true;
        lb.level = level;
        lb.text = std::move(text);
        lb.wx = pj.world_x(static_cast<float>(x));
        lb.wy = pj.world_y(static_cast<float>(y));
        lb.w = w;
        lb.h = h;
        lb.fc = fc;
        lb.fr = fr;
        lb.left = 4.0;   // GetTickCount() + 4000
    };
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    if (level == ui::kBookMapPlanLevel) {
        const int fc = pj.cell_x(rx), fr = pj.cell_y(ry);
        if (fc < 0 || fr < 0 || fc >= fw || fr >= fh) return;
        const std::size_t blk = static_cast<std::size_t>(fr / 5) * g.width() +
                                static_cast<std::size_t>(fc / 5);
        // GUARD: zone_label's "" default stands for retail's null-text crash (0x4EC3D0
        // reads *a2 when the zone value is outside the switch).
        place(present::CityPlanView::zone_label(g.block_zone(blk)), fc, fr);
        return;
    }
    // The Rooftop child. A press inside the live chip while the edge is armed is its button.
    if (clip.press_edge && lb.active && lb.level == level) {
        const float lx = pj.px_x(lb.wx), ly = pj.px_y(lb.wy);
        if (rx >= lx && rx <= lx + static_cast<float>(lb.w) && ry >= ly &&
            ry <= ly + static_cast<float>(lb.h)) {
            clip.biz_open_fc = lb.fc;
            clip.biz_open_fr = lb.fr;
            lb.active = false;
            clip.plain_held = false;   // 0x7659E0: swallowed until the release
            return;
        }
    }
    // 0x75444E / 0x754463: idiv, truncation toward zero (the content point, design px).
    const int tx = static_cast<int>((static_cast<float>(pj.cam_x) + rx / pj.s) / 20.0f);
    const int ty = static_cast<int>((static_cast<float>(pj.cam_y) + ry / pj.s + 2.0f) / 20.0f);
    if (tx < 0 || ty < 0 || tx >= fw || ty >= fh) return;   // 0x664D50: 0 off the grid
    const core::Cell* cell = g.at(static_cast<std::uint32_t>(tx), static_cast<std::uint32_t>(ty));
    if (!cell) return;
    const core::Cell* kc = game::resolve_master(g, *cell);   // a part forwards (0x6B79A0)
    clip.press_edge = false;                                  // this[99] = 0; the chip stays
    if (!kc || static_cast<std::int8_t>(kc->kind_code) <= 0) return;   // (char)vt+0x20 > 0
    if (clip.dbl.pulse() && clip.last_chip_fc == tx && clip.last_chip_fr == ty) {
        clip.biz_open_fc = tx;
        clip.biz_open_fr = ty;
        lb.active = false;
        clip.plain_held = false;   // 0x7659E0
        return;
    }
    place(bx_.wq.rooftop_chip_text(*kc), tx, ty);
    clip.last_chip_fc = tx;   // dword_902C6C
    clip.last_chip_fr = ty;
}

// 0x5B7800 (@0x5B780D-@0x5B7841) + 0x5B0E10 (the inner 3x3 of every
// block set in +0x164) AND 0x412320 with the page plane (+11784); the map op follows.
void preselect_lieutenant_area(BookState& st, const core::World& w, std::size_t lieut) {
    st.area_sel.clear();
    st.target_staged = false;
    st.target_victim = SIZE_MAX;
    st.target_place = 0;   // econ2: an entity row or none
    const core::CityGrid* g = w.grid();
    if (!g || lieut == SIZE_MAX) return;
    const std::vector<std::uint8_t>* area =
        w.lieutenant_area(static_cast<std::uint32_t>(lieut) + 1);
    const int kind = st.order_pending;
    if (!area || kind < 0) return;
    const int fw = static_cast<int>(g->fine_width());
    const int fh = static_cast<int>(g->fine_height());
    const int bw = static_cast<int>(g->width());
    const std::vector<std::uint8_t> plane =
        pick_mask(st, w, *g, static_cast<int>(human_gang_slot(w)), kind);
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * fh, 0);
    bool any = false;
    int fc0 = -1, fr0 = -1;
    for (std::size_t b = 0; b < area->size(); ++b) {
        if (!(*area)[b]) continue;
        const int bc = static_cast<int>(b % static_cast<std::size_t>(bw));
        const int br = static_cast<int>(b / static_cast<std::size_t>(bw));
        for (int r = br * 5 + 1; r <= br * 5 + 3 && r < fh; ++r)
            for (int c = bc * 5 + 1; c <= bc * 5 + 3 && c < fw; ++c) {
                const std::size_t i = static_cast<std::size_t>(r) * fw + c;
                if (i < plane.size() && plane[i]) sel[i] = 1;
            }
    }
    for (int r = 0; r < fh && !any; ++r)
        for (int c = 0; c < fw; ++c)
            if (sel[static_cast<std::size_t>(r) * fw + c]) {
                any = true;
                fc0 = c;
                fr0 = r;
                break;
            }
    if (!any) return;
    st.area_sel = std::move(sel);
    st.area_sel_kind = kind;
    st.target_fc = fc0;
    st.target_fr = fr0;
    st.target_staged = true;
    st.map_dirty = true;
    clamp_staged_crew(st);
}

}  // namespace goc::game::ui::book
