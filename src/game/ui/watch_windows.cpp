#include "game/ui/watch_windows.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

#include "core/entity/entity.h"
#include "core/entity/crew_list.h"
#include "core/map/city_grid.h"
#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/chrome.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/watch_window.h"
#include "game/ui/window_stack.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui {

using assets::Rgba;

// The follow view's scroll. Retail's follow step 0x4A9380
// scrolls to his map point (96 * cell + sub, the position words read SIGNED) 48 px
// further than the centring 0x737F20: scrollY = (wy - wx) / 2 - h / 2 - 96 (flipped
// + h / 2 + 192), so through 0x7380D0 his map point sits 48 view px BELOW the client
// centre in both modes; scrollX = wx + wy -/+ w / 2, then `& ~1` (the
// picture is 1 px right (plain) / left (flipped) whenever the unquantised x is odd).
// w / h = vt+0x6C = 0x737E30 (client width, client height less the strip).
void WatchWindows::follow_scroll(const core::Entity& e, bool flipped, int vw, int vh,
                                 int& sx, int& sy) {
    const int wx = 96 * static_cast<std::int16_t>(e.fine_col) + static_cast<std::int8_t>(e.sub_x);
    const int wy = 96 * static_cast<std::int16_t>(e.fine_row) + static_cast<std::int8_t>(e.sub_y);
    if (flipped) {
        sx = wx + wy + vw / 2;
        sy = (wy - wx) / 2 + vh / 2 + 192;
    } else {
        sx = wx + wy - vw / 2;
        sy = (wy - wx) / 2 - vh / 2 - 96;
    }
    sx &= ~1;
}

// Float focus equivalent to that scroll under Camera::world_to_screen (recode view y =
// retail (wy - wx) / 2 - 49, iso_view.cpp map_to_view): plain fx = sx + vw / 2, fy =
// sy - 1 + vh / 2; flipped fx = sx - vw / 2, fy = sy - 193 - vh / 2.
void WatchWindows::follow_camera(const core::Entity& e, bool flipped, int vw, int vh,
                                 present::Camera& cam) {
    int sx = 0, sy = 0;
    follow_scroll(e, flipped, vw, vh, sx, sy);
    cam.set_scroll(sx, sy);
    if (flipped)
        cam.set_focus(static_cast<float>(sx) - 0.5f * static_cast<float>(vw),
                      static_cast<float>(sy - 193) - 0.5f * static_cast<float>(vh));
    else
        cam.set_focus(static_cast<float>(sx) + 0.5f * static_cast<float>(vw),
                      static_cast<float>(sy - 1) + 0.5f * static_cast<float>(vh));
}

// The window's own flip (0x4A9380, run by the watch
// window's draw 0x4A8D10 every frame in street mode, before the compose
// takes this[79]). The four neighbours of his cell are asked for a built
// cell (vt+0x20 != 0; 0x664D50 returns no cell off the map), in this order,
// each hit writing the flag: col - 1 -> 1, col + 1 -> 0, row + 1 -> 1,
// row - 1 -> 0 (the last hit wins). With no hit at all, the same four at
// distance 2; with none there either, the flag keeps its value. The cell
// asked is follow_target's.
bool WatchWindows::follow_flip(const core::CityGrid& grid, int col, int row,
                               bool flipped) {
    const auto built = [&](int c, int r) {
        if (c < 0 || r < 0) return false;
        const core::Cell* cell =
            grid.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return cell != nullptr && cell->type != 0;
    };
    for (int dist = 1; dist <= 2; ++dist) {
        bool hit = false;
        if (built(col - dist, row)) { flipped = true; hit = true; }
        if (built(col + dist, row)) { flipped = false; hit = true; }
        if (built(col, row + dist)) { flipped = true; hit = true; }
        if (built(col, row - dist)) { flipped = false; hit = true; }
        if (hit) break;
    }
    return flipped;
}

// The object whose position the follow step asks.
// 0x4A9DA0 (run by the window's update 0x4A97F0 and by SetTarget 0x4A91C0)
// derives this[86] from the watched object this[82] by its tag byte +10:
// 28 -> himself, 29 -> his +0xBC (+188), 31 -> himself when his +0xC0
// (+192) is himself, else his +0xBC; any other tag -> none. 0x4A9380
// then takes the position of this[86]'s +0x154 (the gangster
// class's car slot, 0x4C5810) in place of the watched man's when this[86]
// is in the normal state ((+0x24 & 0x38000000) == 0), has an order holder
// (+0x54) and its current goal is (10, phase 2) - riding hidden in the car
// (0x460AE0 case 2). Both the flip test and the scroll use it.
// The commanded man is commanded_index1's; goal (10, 2) is `aboard` with a
// bound car.
// (lane uirest): 0x4A9DA0 @0x4A9DCB switches on the class byte +0xA
// (`mov cl, [eax+0Ah]`), not the recode's raw tag: 28 -> himself, 29 -> +0xBC (@0x4A9DDF),
// 31 -> himself when +0xC0 is himself (@0x4A9DE7-@0x4A9DEF) else +0xBC; the command (class 30,
// the recode's raw-31 boss) and every other class -> none. +0xBC is head_index1 and +0xC0
// crew_leader_index1 (a lieutenant's own +0xC0 names himself; the recode keeps 0), as
// OrderSystem::bout_head_of (0x4D6060) reads them.
core::GangCommands WatchWindows::gang_commands(const core::World& world) {
    core::GangCommands c{};
    for (std::size_t g = 0; g < c.size(); ++g) c[g] = world.designated_boss_index1(g);
    return c;
}

std::uint32_t WatchWindows::commanded_index1(const std::vector<core::Entity>& all,
                                             std::size_t man, const core::GangCommands* cmd) {
    if (man >= all.size()) return 0;
    const core::Entity& e = all[man];
    const auto me1 = static_cast<std::uint32_t>(man) + 1;
    switch (core::person_class(e, me1, cmd)) {
        case 28: return me1;
        case 29: return e.head_index1;
        case 31:
            return e.crew_leader_index1 == 0 || e.crew_leader_index1 == me1 ? me1
                                                                            : e.head_index1;
        default: return 0;
    }
}

std::size_t WatchWindows::follow_target(const std::vector<core::Entity>& all,
                                        std::size_t man, const core::GangCommands* cmd) {
    if (man >= all.size()) return man;
    const std::uint32_t who1 = commanded_index1(all, man, cmd);
    if (who1 == 0 || who1 > all.size()) return man;
    const core::Entity& v = all[who1 - 1];
    if (v.kind != core::EntityKind::Person || !v.alive || !v.aboard)
        return man;
    if (v.vehicle_index1 == 0 || v.vehicle_index1 > all.size()) return man;
    return v.vehicle_index1 - 1;
}

// The mini map's camera. 0x4A9380's +332 arm reads the
// same position as the street arm (his, or the car of this[86] while that
// man rides in it: follow_target) and writes this[68] / this[69] as rooftop
// map px: 20 * cell + sub / 5 - view / 2, with the view size from vt+0x6C
// (the client less the strip). It runs every frame: the map stays centred on
// him and has no scroll or clamp of its own. The flip this[79] is not
// touched in this mode.
void WatchWindows::mini_map_camera(const core::Entity& at, int vw, int vh,
                                   int& cam_x, int& cam_y) {
    // The position words are read signed (0x4A9380).
    cam_x = 20 * static_cast<std::int16_t>(at.fine_col) +
            static_cast<std::int8_t>(at.sub_x) / 5 - vw / 2;
    cam_y = 20 * static_cast<std::int16_t>(at.fine_row) +
            static_cast<std::int8_t>(at.sub_y) / 5 - vh / 2;
}

// 0x7368C0, the base window's colour cycle: past the
// deadline this[58], it is re-armed 400 ms from now and this[54] steps
// through this[55..] (177, 182) until the -1 stop (this[57]) wraps it to 0.
void WatchWindows::tick(double dt) {
    clock_ += dt;
    for (WatchWin& w : wins) {
        w.blink_left -= dt;
        if (w.blink_left < 0.0) {
            w.blink_left = 0.4;
            w.blink = w.blink == 0 ? 1 : 0;
        }
    }
    update_bands();   // 0x4A97F0, every window every frame
}

// The Change View client, 0x4A9F60 (4,601 bytes
// U14). It is the Rooftop view's draw 0x756FE0 cut down, over the same map
// tables (map+500 roofs, +503 templates, +522 the rail LUT, +532 the colour
// binding, +183 the rail block) and the same passes, so it renders through
// present::RooftopView with:
//  * no filter layers (no tint chain, event icons, territory planes or
//    legend) and no flash / footprint tail;
//  * no medborders ring: every off-map cell is the black COLORFILL
//  * the watched man's marker: 8x8, 2 px, the cycle colour.
// The client origin is this[46] / this[47] after the strip (0x4A8D10),
// clipped to the client below the strip (this[42..45], top +
// this[93]). The map is drawn in design px and scaled by S.
// Recorded reductions:
//  * the cell loop's floor split is retail's (0x4A9C20 writes the margin cells
//    this[89] / this[90] = ((W / 20) >> 1) + 1 / ((H / 20) >> 1) + 1 rounded up to a multiple of 5,
//    so div(cam + 20 m, 20) floors); the mobile pass walks the truncated cam / 20 (rooftop_view.cpp);
//  * the tram nudge (A) and the map[1466] gate on the mobile passes (B) are ported; the
//    0x5D8160 position step on each drawn person (C) waits on.
void WatchWindows::draw_mini_map(present::Framebuffer& fbr, int S, WatchWin& w,
                                 const core::Entity& at,
                                 const core::Entity& watched, int cx0,
                                 int my0, int clip_b) {
    if (!world_.grid()) return;
    const int vw = w.cw, vh = w.ch - kStripH;
    if (vw <= 0 || vh <= 0) return;
    present::RooftopArt art;
    art.roofs = assets_.roof_tiles ? &*assets_.roof_tiles : nullptr;
    art.templates = assets_.templates ? &*assets_.templates : nullptr;
    art.dots = assets_.dots_bank ? &*assets_.dots_bank : nullptr;
    art.hq = assets_.hq_bank ? &*assets_.hq_bank : nullptr;
    art.medmap = assets_.medmap_bank ? &*assets_.medmap_bank : nullptr;
    art.pal = assets_.pal ? &*assets_.pal : nullptr;
    present::RooftopFrame f;
    mini_map_camera(at, vw, vh, f.cam_x, f.cam_y);
    f.local_gang = human_gang_idx(world_);
    f.gang_rows = gang_rows(world_);   // map+0x214
    f.borders = false;
    f.mobiles = !world_.planning();   // B: city+0x16E8
    f.marker = &watched;
    f.marker_colour = w.blink == 0 ? present::RooftopFrame::kMarkerColour0
                                   : present::RooftopFrame::kMarkerColour1;
    w.wfb.w = vw;
    w.wfb.h = vh;
    w.wfb.px.assign(static_cast<std::size_t>(vw) * vh, Rgba{0, 0, 0, 255});
    const present::RooftopView view(*world_.grid(), art);
    view.render(w.wfb, 0, 0, vw, vh, f, &world_.entities().all());
    for (int yy = 0; yy < vh * S; ++yy) {
        const int dy = my0 + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        const Rgba* src = w.wfb.px.data() + static_cast<std::size_t>(yy / S) * vw;
        Rgba* row = fbr.px.data() + static_cast<std::size_t>(dy) * fbr.w;
        for (int xx = 0; xx < vw * S; ++xx) {
            const int dx = cx0 + xx;
            if (dx < 0 || dx >= fbr.w) continue;
            row[dx] = src[xx / S];
        }
    }
}

WatchWindows::StripStates WatchWindows::strip_states(const core::World& world,
                                                     std::size_t watched) {
    // 0x4A9DA0 (run by the update 0x4A97F0 through 0x402E41).
    StripStates st;
    const auto& all = world.entities().all();
    if (watched >= all.size()) return st;
    const core::GangCommands cmd = gang_commands(world);
    const std::uint32_t who1 = commanded_index1(all, watched, &cmd);
    if (who1 == 0 || who1 > all.size()) return st;
    st.man = who1 - 1;
    const core::Entity& m = all[st.man];
    const int hg = human_gang_idx(world);
    if (hg < 0 || m.gang != hg || m.arrested || m.custody) return st;
    const core::OrderQueue* q = world.orders().queue(st.man);
    const core::Order* cur = q ? q->current() : nullptr;
    if (!cur) return st;
    if (cur->kind != core::OrderKind::ReturnToBase) st.s102 = 0;
    st.s103 = cur->kind == core::OrderKind::Stand ? 1 : 0;
    if (m.aboard && m.vehicle_index1 != 0) st.s104 = 0;
    return st;
}

// SetTarget 0x4A91C0. A target whose tag byte is 0x1B..0x1F
// and whose +0x84 & 0x1F is the local gang (game+1285) gets the band built
// (0x40538A -> 0x4AB250); any other gets this[93] = 0. Read per frame here
// (retail settles it at the retarget; a man changes gang only by dying or
// being sacked, which closes or keeps the window - recorded reduction).
// The separate 0x4A91C0 AI-rival bit is wired through scatter_mark.
bool WatchWindows::has_band(const core::World& world, std::size_t watched) {
    const auto& all = world.entities().all();
    if (watched >= all.size()) return false;
    const core::Entity& e = all[watched];
    const int hg = human_gang_idx(world);
    return e.kind == core::EntityKind::Person && e.raw_tag > 0x1A &&
           e.raw_tag <= 0x1F && hg >= 0 && e.gang == hg;
}

// 0x4AB480 (run first by SetTarget) sizes the panel: rows for a
// local-gang 26 / 27 (Intelligence alone) or 28..31 (eleven); +420 = 0
// otherwise, so the right press opens nothing. 0x4AB670 writes the rows:
// the label, then 0x4ABAF0's stars of the byte (+128 >> 4 for
// Intelligence, +172 + i >> 2 for the rest, through the 16-entry table
// 1,2,2,3,3,4,4,5,6,7,8,8,8,9,10,10 of half stars): a full star is glyph
// 142, a trailing half 141. The row order and bytes are the hire page's
// keys 0..10 (0x602560; Organization +181, Business +175, Firearms +179,
// Fists +173, Knives +180, Arson +172, Explosives +177, Intimidation
// +178, Driving +174, Stealth +176).
std::vector<std::pair<std::string, std::string>> WatchWindows::skills_lines(
    const core::World& world, std::size_t watched) {
    std::vector<std::pair<std::string, std::string>> out;
    const auto& all = world.entities().all();
    if (watched >= all.size()) return out;
    const core::Entity& e = all[watched];
    const int hg = human_gang_idx(world);
    if (e.kind != core::EntityKind::Person || hg < 0 || e.gang != hg) return out;
    int n = 0;
    if (e.raw_tag == 26 || e.raw_tag == 27) n = 1;
    else if (e.raw_tag >= 0x1C && e.raw_tag <= 0x1F) n = 11;
    // 0x4AB670's labels (retail spells "Organization").
    static constexpr const char* kLabels[11] = {
        "Intelligence", "Organization", "Business",     "Firearms",
        "Fists",        "Knives",       "Arson",        "Explosives",
        "Intimidation", "Driving",      "Stealth"};
    for (int k = 0; k < n; ++k) {
        const int h = book::hp_half_stars(k, book::hp_skill(e, k));
        std::string s(static_cast<std::size_t>(h / 2), '\x8E');
        if (h % 2 != 0) s += '\x8D';
        out.emplace_back(kLabels[k], std::move(s));
    }
    return out;
}

// 0x4A97F0 the class byte +10 in 0x1C..0x1F,
// +0x84 bit 0x40 set and bit 0x80 clear, +0x84 & 0x1F the local gang (game+1285)
// -> +428 := 0x8D, else ' '. The recode: raw_tag, wanted, arrested, the human gang.
std::string watch_title_mark(const core::World& w, const core::Entity& e) {
    const int local = human_gang_idx(w);
    const bool mark = e.raw_tag >= 0x1C && e.raw_tag <= 0x1F && e.wanted && !e.arrested &&
                      local >= 0 && e.gang == local;
    return std::string(1, mark ? '\x8D' : ' ');
}

// 0x4AB250 (thunk 0x40538A). The gate 0x712D30 is the class 0x1A..0x1F (L25); 0x68E120's
// raw line is kept in this[94], a leading tab is dropped for the drawing only
//this[93] = the font height (L39).
void WatchWindows::build_band(WatchWin& w) {
    if (w.ent_index1 == 0) return;
    const auto& all = world_.entities().all();
    if (w.ent_index1 > all.size()) return;
    const core::Entity& e = all[w.ent_index1 - 1];
    if (e.kind != core::EntityKind::Person || e.raw_tag < 0x1A || e.raw_tag > 0x1F) return;
    std::string line = wq_.order_band_text(w.ent_index1 - 1);
    w.band_text = line;
    if (!w.band_text.empty() && w.band_text[0] == '	') w.band_text.erase(0, 1);
    w.band_line = std::move(line);
    w.band_h = assets_.tip_font ? assets_.tip_font->line_height() : 0;
    w.band = true;
}

// 0x4A91C0: only a local-gang 0x1B..0x1F target keeps a band; any other clears the
// bitmap and the height (this[94] is never touched).
void WatchWindows::set_target_band(WatchWin& w) {
    if (w.ent_index1 != 0 && has_band(world_, w.ent_index1 - 1)) {
        build_band(w);
    } else {
        w.band = false;
        w.band_h = 0;
    }
}

// 0x4A97F0 (@0x4A9B87-@0x4A9BF2).
void WatchWindows::update_bands() {
    for (WatchWin& w : wins) {
        if (w.ent_index1 == 0 || !has_band(world_, w.ent_index1 - 1)) continue;
        const std::string line = wq_.order_band_text(w.ent_index1 - 1);
        // Retail's strcmp reads this[94] without a NULL test (@0x4A9BC9: an access violation
        // for a window that never built a band); here a missing line counts as "differs".
        if (!w.band_line || *w.band_line != line) build_band(w);
    }
}

// The band (0x4AB250), drawn at the view origin below the strip.
void WatchWindows::draw_band(present::Framebuffer& fbr, int S, const WatchWin& w, int cx0,
                             int y0) const {
    const SprFont* f = assets_.tip_font ? &*assets_.tip_font : nullptr;
    const int band_h = w.band ? w.band_h : 0;
    if (f == nullptr || !assets_.pal || band_h <= 0) return;
    // The text the band was built with, not the live line (0x4A8D10 blits
    // the stored bitmap).
    const std::string& text = w.band_text;
    present::Framebuffer band;
    band.w = w.cw * S;
    band.h = band_h * S;
    band.px.assign(static_cast<std::size_t>(band.w) * band.h, (*assets_.pal)[251]);
    const int tw = f->text_width(text);
    const int tx = tw < w.cw ? (w.cw - tw) >> 1 : 0;
    f->draw(band, tx * S, 0, text, (*assets_.pal)[136], S);
    // this[92] x this[93] at (this[46], this[47]), in the client rect.
    const int clip_b = static_cast<int>(w.y) + (21 + w.ch) * S;
    for (int yy = 0; yy < band.h; ++yy) {
        const int dy = y0 + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        for (int xx = 0; xx < band.w; ++xx) {
            const int dx = cx0 + xx;
            if (dx < 0 || dx >= fbr.w) continue;
            fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                band.px[static_cast<std::size_t>(yy) * band.w + xx];
        }
    }
}

// The skills panel +408 (0x4A8D10: the bitmap this[104] at
// (this[46] + 2, this[47] + 2), after the view). 0x4AB480 / 0x4AB670: width
// = the widest label + a space (this[103]) + five full stars + 6, height =
// rows x the tooltip font's height + 6; filled with palette 3, a 2-px frame
// of palette 168 (0x7386D0), each row at (3, 3 + i x height) and its stars
// at (this[103] + 3, same), ink palette 0.
void WatchWindows::draw_skills(present::Framebuffer& fbr, int S,
                               const WatchWin& w, int cx0, int y0,
                               int clip_b) const {
    const SprFont* f = assets_.tip_font ? &*assets_.tip_font : nullptr;
    if (!w.skills || w.skills_rows.empty() || f == nullptr || !assets_.pal) return;
    const auto& pal = *assets_.pal;
    const int fh = f->line_height();
    int lw = 0;
    for (const auto& r : w.skills_rows) lw = std::max(lw, f->text_width(r.first));
    const int col = f->text_width(" ") + lw;
    const int pw = col + f->text_width(std::string(5, '\x8E')) + 6;
    const int ph = static_cast<int>(w.skills_rows.size()) * fh + 6;
    present::Framebuffer p;
    p.w = pw * S;
    p.h = ph * S;
    p.px.assign(static_cast<std::size_t>(p.w) * p.h, pal[3]);
    outline_rect(p, 0, 0, p.w, p.h, 2 * S, pal[168]);
    // Index 0 is black ink here, but the sprite palette marks it transparent.
    // A zero-alpha SprFont tint draws the native white glyphs on white.
    auto ink = pal[0];
    ink.a = 255;
    for (std::size_t i = 0; i < w.skills_rows.size(); ++i) {
        const int ry = (3 + static_cast<int>(i) * fh) * S;
        f->draw(p, 3 * S, ry, w.skills_rows[i].first, ink, S);
        f->draw(p, (col + 3) * S, ry, w.skills_rows[i].second, ink, S);
    }
    const int ox = cx0 + 2 * S, oy = y0 + 2 * S;
    const int clip_r = cx0 + w.cw * S;
    for (int yy = 0; yy < p.h; ++yy) {
        const int dy = oy + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        for (int xx = 0; xx < p.w; ++xx) {
            const int dx = ox + xx;
            if (dx < 0 || dx >= fbr.w || dx >= clip_r) continue;
            fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                p.px[static_cast<std::size_t>(yy) * p.w + xx];
        }
    }
}

bool WatchWindows::right_press(const FrameContext& fc, float mx, float my) {
    // 0x4A97F0 on the right button (dword_7B3B74, the
    // DirectInput button 1 of 0x765760): on its press edge over the client
    // (hit 9; the strip answers 100..104), +408 shuts (freeing the bitmap)
    // or, with +420 set, opens and 0x4AB670 renders the rows. The window is
    // the front one under the press (the walk click() uses). The
    // press raises it (0x7357E0 -> this[2] -> 0x62E830), as a left press does.
    // The raise is the window stack's (WindowStack::press_right, before this runs); the
    // window is the newest-z one under the press.
    for (const std::size_t wi : front_to_back()) {
        WatchWin& w = wins[wi];
        const int code = hit_code(w, fc.wnd_scale, mx, my);
        if (code == 0) continue;
        // Standalone (no stack ahead of us) the press raises it too; after the stack's raise it is
        // already the newest and keeps its stamp.
        if (wi != front_to_back().front()) w.z = next_open_stamp();
        if (code == 9) {   // 0x735820: 9 is the client below the strip
            if (w.skills) {
                w.skills = false;
                w.skills_rows.clear();
            } else if (w.ent_index1 != 0) {
                w.skills_rows = skills_lines(world_, w.ent_index1 - 1);
                w.skills = !w.skills_rows.empty();
            }
        }
        return true;
    }
    return false;
}

bool WatchWindows::over(const FrameContext& fc, float mx, float my) const {
    for (const WatchWin& w : wins)
        if (hit_code(w, fc.wnd_scale, mx, my) != 0) return true;
    return false;
}

void WatchWindows::route_pointer(const FrameContext& fc, platform::InputFrame& in, WindowStack& stack) {
    const float x = in.mouse_x, y = in.mouse_y;
    if (in.right_clicked || in.zoom_mul != 1.0f) {
        const bool raised = !in.right_clicked || stack.press_right(fc, x, y) == WindowId::Watch;
        std::uint32_t key = 0;
        const bool watch = stack.topmost(fc, x, y, &key) == WindowId::Watch;
        if (watch && key == 0 && in.zoom_mul != 1.0f && scroll_tags(fc, x, y, in.zoom_mul))
            in.zoom_mul = 1.0f;
        // right_press walks cameras only. A list or another window above
        // the camera must not let the press toggle the hidden skills panel.
        if (in.right_clicked && (!raised || !watch || key == 0)) {
            right_held_ = false;
            return;
        }
    }
    route_right(fc, in);
}

bool WatchWindows::route_right(const FrameContext& fc, platform::InputFrame& in) {
    bool took = false;
    if (in.right_clicked && right_press(fc, in.mouse_x, in.mouse_y)) {
        took = true;
        in.right_clicked = false;
        right_held_ = true;
    }
    // The hold stays the window's while the pointer is over a watch window;
    // a release, or the pointer off them, hands the button back.
    if (!in.rmb_down || !over(fc, in.mouse_x, in.mouse_y)) right_held_ = false;
    if (right_held_) {
        in.rmb_down = false;
        in.pan_x = 0.0f;   // the platform's right-drag pan (sdl_platform)
        in.pan_y = 0.0f;
    }
    return took;
}

bool WatchWindows::find_slot(const std::vector<Rect>& outers, int scr_w,
                             int scr_h, Rect& out) {
    // 0x752820: slide the candidate past every overlapping window
    // (inclusive edges), dropping 10 px back at x 4 past the screen width.
    Rect c{kFirstL, kFirstT, kFirstR, kFirstB};
    int top = kFirstT, bot = kFirstB;
    bool placed = false;
    for (int guard = 0; guard < 1000 && !placed; ++guard) {
        std::size_t k = 0;
        for (; k < outers.size(); ++k) {
            const Rect& o = outers[k];
            if (o.l <= c.r && o.r >= c.l && o.t <= c.b && o.b >= c.t) break;
        }
        if (k == outers.size()) {
            placed = true;
            break;
        }
        c.l = outers[k].r + 1;
        c.r = outers[k].r + 121;
        if (scr_w < c.r) {
            top += 10;
            bot += 10;
            c = Rect{kFirstL, top, kFirstR, bot};
        }
    }
    if (scr_h < c.b) placed = false;
    out = c;
    return placed;
}

bool WatchWindows::open(std::uint32_t ent_index1, int scr_w, int scr_h,
                        int S) {
    // One window per person: a second request is refused (no raise).
    for (const WatchWin& w : wins)
        if (w.ent_index1 == ent_index1) return false;
    const int s = std::max(1, S);
    Rect slot{};
    bool ok = false;
    if (static_cast<int>(wins.size()) < kMaxWindows) {
        std::vector<Rect> outers;
        for (const WatchWin& w : wins) {
            const int l = static_cast<int>(w.x) / s;
            const int t = static_cast<int>(w.y) / s;
            outers.push_back({l, t, l + w.cw + 8, t + w.ch + 25});
        }
        ok = find_slot(outers, scr_w, scr_h, slot);
    }
    if (ok) {
        WatchWin w;
        w.key = next_key_++;
        w.z = next_open_stamp();   // 0x62CC00: the new window enters at the front
        w.ent_index1 = ent_index1;
        w.x = static_cast<float>(slot.l * s);
        w.y = static_cast<float>(slot.t * s);
        w.cw = slot.r - slot.l;
        w.ch = slot.b - slot.t;
        set_target_band(w);   // SetTarget 0x4A91C0
        layout(w, s);         // The ctor tail's vt+0x24: x &= ~3, w &= ~3
        wins.push_back(std::move(w));
        if (scatter_mark) scatter_mark(ent_index1 - 1, true);   // SetTarget
        return true;
    }
    // the oldest window takes the new person and moves to the end.
    if (!wins.empty()) {
        WatchWin w = std::move(wins.front());
        wins.erase(wins.begin());
        w.ent_index1 = ent_index1;
        w.z = next_open_stamp();   // 0x752820 L160 (0x62E830): the recycled window is raised
        w.dragging = false;
        w.resize_code = 0;
        set_target_band(w);   // SetTarget 0x4A91C0
        // SetTarget's 0x4AB480 shuts the skills panel.
        w.skills = false;
        w.skills_rows.clear();
        wins.push_back(std::move(w));
        // SetTarget on the new man; the old one keeps his bit (no 0x4A8C90).
        if (scatter_mark) scatter_mark(ent_index1 - 1, true);
    }
    return false;
}

void WatchWindows::close(std::size_t idx) {
    if (idx >= wins.size()) return;
    // The window's 0x4A8C90 clears the man's +0x84 0x800000.
    if (scatter_mark && wins[idx].ent_index1 != 0) scatter_mark(wins[idx].ent_index1 - 1, false);
    wins.erase(wins.begin() + static_cast<std::ptrdiff_t>(idx));
}

bool WatchWindows::open_tag_list(int S) {
    if (tags.open) {
        tags_z_ = next_open_stamp();   // raise (0x62ED80): it is drawn on top
        return true;
    }
    const int hg = human_gang_idx(world_);
    // 0x709380 opens the type-8 window only when gang +0x108 (the +0xFC
    // list count) is non-zero: core::command_tabs, the gang page's list.
    if (hg < 0 || core::command_tabs(world_, hg, 1).empty()) return false;
    const int s = std::max(1, S);
    tags = {};
    tags.open = true;
    tags_z_ = next_open_stamp();   // 0x62CC00: created at the front
    tags.mode = 1;
    tags.x = static_cast<float>(400 * s);
    tags.y = static_cast<float>(70 * s);
    populate_tags();
    return true;
}

void WatchWindows::populate_tags() {
    tags.rows.clear();
    tags.row_ent.clear();
    const int hg = human_gang_idx(world_);
    const auto& all = world_.entities().all();
    // 0x68C450 0x68D330: +0x488, +0x48C, then +0xFC.
    // +0x54 gates each entry. Only the lieutenant himself has a life gate.
    const auto append = [&](std::uint32_t id1, bool head) {
        if (id1 == 0 || id1 > all.size()) return false;
        const auto i = static_cast<std::size_t>(id1 - 1);
        const auto* q = world_.orders().queue(i);
        if (!q || !q->has_current()) return false;
        const auto& e = all[i];
        std::string nick, sur;
        const std::string ord = wq_.order_band_text(i);
        if (tags.mode == 1 || !head) {
            const std::string nm = wq_.person_ident(e, nick, sur)
                                       ? leader_initial_name(nick, sur)
                                       : wq_.person_name(e);
            tags.rows.push_back(tags.mode == 1 ? nm + " " + ord : nm);
            tags.row_ent.push_back(id1);
        }
        if (tags.mode == 0) {
            tags.rows.push_back(ord);
            tags.row_ent.push_back(id1);
        }
        return true;
    };
    if (hg >= 0 && static_cast<std::size_t>(hg) < world_.gangs().size()) {
        const auto& gang = world_.gangs()[static_cast<std::size_t>(hg)];
        append(gang.accountant_index1, false);
        append(gang.attorney_index1, false);
        const auto group = [&](std::uint32_t id1, bool head) {
            if (append(id1, head) && tags.mode == 1)
                for (const auto member : core::crew_list(all, id1)) append(member, false);
        };
        for (const auto i : core::command_tabs(world_, hg, SIZE_MAX)) {
            const auto lt = static_cast<std::uint32_t>(i + 1);
            if (all[i].alive) group(lt, false);
            // 0x68C450 walks +0x1C0 from the head, in 0x45C970
            // append order. Old saves without stamps retain the relative
            // store order of those earlier heads, ahead of new appends.
            const auto heads = core::ordered_squad_heads(all, i);
            for (auto j : heads) group(static_cast<std::uint32_t>(j + 1), true);
        }
    }
    if (tags.rows.empty()) {
        tags.rows.push_back("No current orders.");
        tags.row_ent.push_back(0);
    }
    // 0x68DD00: width = the list + 3, height = the list + one TagButtons
    // frame + 4 (never narrower than the two tabs).
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    int lw = 0;
    for (const std::string& r : tags.rows)
        lw = std::max(lw, f ? f->text_width(r) : static_cast<int>(r.size()) * 6);
    const int lh = f ? f->line_height() : 9;
    int tw = 0, th = 0;
    if (assets_.tag_buttons && assets_.tag_buttons->size() >= 4) {
        tw = (*assets_.tag_buttons)[0].w + (*assets_.tag_buttons)[3].w;
        th = (*assets_.tag_buttons)[0].h;
    }
    tags.cw = std::max(lw + 3, tw);
    tags.ch = static_cast<int>(tags.rows.size()) * lh + th + 4;
}

// Keep the title and both mode buttons reachable. Long lists reserve a
// navigation line above the buttons and room to move below the top strip.
void WatchWindows::fit_tags(const FrameContext& fc) {
    const int scale = std::max(1, fc.wnd_scale);
    const int lh = assets_.ui_font ? std::max(1, assets_.ui_font->line_height()) : 9;
    const int tabs = assets_.tag_buttons && assets_.tag_buttons->size() >= 4 ? (*assets_.tag_buttons)[0].h : 0;
    const int count = static_cast<int>(tags.rows.size());
    const int room = std::max(2, (fc.fb.h / scale - 70 - 25 - tabs - 4) / lh);
    tags.visible = count > room ? room - 1 : count;
    tags.first = std::clamp(tags.first, 0, count - tags.visible);
    tags.ch = (tags.visible + (tags.visible < count ? 1 : 0)) * lh + tabs + 4;
    tags.x = std::clamp(tags.x, 0.0f, static_cast<float>(std::max(0, fc.fb.w - (tags.cw + 8) * scale)));
    tags.y = std::clamp(tags.y, 0.0f, static_cast<float>(std::max(0, fc.fb.h - (tags.ch + 25) * scale)));
}

bool WatchWindows::scroll_tags(const FrameContext& fc, float mx, float my, float zoom) {
    if (!tags.open || zoom == 1.0f || tags.dragging || hit_instance(fc, 0, mx, my) < 0) return false;
    fit_tags(fc);
    const int limit = static_cast<int>(tags.rows.size()) - tags.visible;
    if (!limit) return false;
    tags.first = std::clamp(tags.first + (zoom > 1.0f ? -3 : 3), 0, limit);
    return true;
}

void WatchWindows::draw_tags(FrameContext& fc) {
    if (!tags.open) return;
    present::Framebuffer& fbr = fc.fb;
    const int S = fc.wnd_scale;
    populate_tags();   // 0x68EB00 re-populates on any order change
    fit_tags(fc);
    draw_chrome_window(fbr, assets_, S, static_cast<int>(tags.x),
                       static_cast<int>(tags.y), tags.cw, tags.ch,
                       "Tagged Characters");
    const int cx0 = static_cast<int>(tags.x) + 4 * S;
    const int cy0 = static_cast<int>(tags.y) + 21 * S;
    // 0x68DF50: the client fill is palette 240.
    if (assets_.pal)
        fill_rect(fbr, cx0, cy0, tags.cw * S, tags.ch * S, (*assets_.pal)[240]);
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int lh = f ? f->line_height() : 9;
    for (int r = 0; r < tags.visible; ++r) {
        const int ry = cy0 + static_cast<int>(r) * lh * S;
        if (f)
            f->draw(fbr, cx0 + 2 * S, ry, tags.rows[static_cast<std::size_t>(tags.first) + static_cast<std::size_t>(r)], Rgba{20, 14, 8, 255},
                    static_cast<float>(S));
    }
    if (f && tags.visible < static_cast<int>(tags.rows.size())) {
        const int y = cy0 + tags.visible * lh * S;
        fill_rect(fbr, cx0, y, tags.cw * S, lh * S, Rgba{72, 51, 36, 255});
        const std::string label = "< Prev    " + std::to_string(tags.first + 1) + "-" +
            std::to_string(tags.first + tags.visible) + " / " + std::to_string(tags.rows.size()) + "    Next >";
        f->draw_centred(fbr, cx0 + tags.cw * S / 2, y, label, Rgba{255, 234, 175, 255}, static_cast<float>(S));
    }
    // The two tabs on the client foot (0x68E010: left half / right half,
    // y = clientH - frameH - 2).
    if (assets_.tag_buttons && assets_.tag_buttons->size() >= 4) {
        const int lf = tags.mode == 0 ? 1 : 0;
        const int rf = 3 - (tags.mode == 0 ? 1 : 0);
        const assets::Sprite& a =
            (*assets_.tag_buttons)[static_cast<std::size_t>(lf)];
        const assets::Sprite& b =
            (*assets_.tag_buttons)[static_cast<std::size_t>(rf)];
        const int ty = cy0 + (tags.ch - a.h - 2) * S;
        draw_sprite_scaled(fbr, a, cx0, ty, a.w * S, a.h * S);
        draw_sprite_scaled(fbr, b, cx0 + (tags.cw / 2) * S, ty, b.w * S,
                           b.h * S);
    }
}

bool WatchWindows::click_tags(FrameContext& fc, float mx, float my) {
    if (!tags.open) return false;
    const int S = fc.wnd_scale;
    fit_tags(fc);
    const float ox = tags.x, oy = tags.y;
    const float ow = static_cast<float>((tags.cw + 8) * S);
    const float oh = static_cast<float>((tags.ch + 25) * S);
    if (mx < ox || my < oy || mx >= ox + ow || my >= oy + oh) return false;
    const int title = chrome_hit(S, static_cast<int>(ox), static_cast<int>(oy), mx, my);
    if (title == 400) {
        tags.open = tags.dragging = false;
        return true;
    }
    if (title == 402) {
        tags.dragging = true;
        tags.grab_x = mx - ox;
        tags.grab_y = my - oy;
        return true;
    }
    const float lx = (mx - ox) / static_cast<float>(S) - 4.0f;
    const float ly = (my - oy) / static_cast<float>(S) - 21.0f;
    if (ly < 0.0f) return true;
    int th = 0;
    if (assets_.tag_buttons && assets_.tag_buttons->size() > 0)
        th = (*assets_.tag_buttons)[0].h;
    if (ly >= static_cast<float>(tags.ch - th - 2)) {
        // 408 -> mode 1 (the left tab), 409 -> mode 0 (the right tab).
        tags.mode = lx < static_cast<float>(tags.cw / 2) ? 1 : 0;
        tags.first = 0;
        populate_tags();
        fit_tags(fc);
        return true;
    }
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int lh = f ? f->line_height() : 9;
    const int row = static_cast<int>(ly) / std::max(1, lh);
    if (row >= tags.visible) {
        const int step = lx < tags.cw / 2.0f ? -tags.visible : tags.visible;
        tags.first = std::clamp(tags.first + step, 0, static_cast<int>(tags.rows.size()) - tags.visible);
        return true;
    }
    const auto r = static_cast<std::size_t>(tags.first) + static_cast<std::size_t>(row);
    if (r < tags.row_ent.size() && tags.row_ent[r] != 0)
        open(tags.row_ent[r], fc.fb.w / S, fc.fb.h / S, S);
    return true;
}

// 0x4A90F0 = 0x40826F -> 0x735820 plus the strip mask (ids 102..104 answer 11 while
// their state byte is 2). The strip art's width is WindowIcons fr 3's (128).
int WatchWindows::hit_code(const WatchWin& w, int S, float mx, float my) const {
    int strip_w = 128;
    if (assets_.winicons_bank &&
        assets_.winicons_bank->size() > static_cast<std::size_t>(kStripFrame))
        strip_w = (*assets_.winicons_bank)[static_cast<std::size_t>(kStripFrame)].w;
    const int code = wnd_hit(S, static_cast<int>(w.x), static_cast<int>(w.y), w.cw, w.ch, kStripH,
                             strip_w, mx, my);
    if (code >= 102 && code <= 104 && w.ent_index1 != 0) {
        const StripStates ss = strip_states(world_, w.ent_index1 - 1);
        const std::uint8_t b = code == 102 ? ss.s102 : code == 103 ? ss.s103 : ss.s104;
        if (b == 2) return 11;
    }
    return code;
}

// 0x736B90 (the base layout, themed borders: x &= ~3, w &= ~3) then 0x4A9C20.
void WatchWindows::layout(WatchWin& w, int S) {
    const int s = std::max(1, S);
    int xd = static_cast<int>(w.x) / s;
    xd &= ~3;
    w.x = static_cast<float>(xd * s);
    w.cw &= ~3;
    relayout_band(w);
}

// 0x735F80 over the hit codes (the watch is resizable, this[12] = 1).
int WatchWindows::hit(const FrameContext& fc, float mx, float my) const {
    // The tag list answers first (it was asked first before the stack split the entries).
    {
        const int c = hit_instance(fc, 0, mx, my);
        if (c >= 0) return c;
    }
    for (const std::size_t wi : front_to_back()) {
        const int c = hit_instance(fc, wins[wi].key, mx, my);
        if (c >= 0) return c;
    }
    return -1;
}

// The stack's per-entry cursor ask. A held move / resize answers for its window wherever
// the pointer is (0x735F80 with the latched code); the other windows then stay silent.
int WatchWindows::hit_instance(const FrameContext& fc, std::uint32_t key, float mx, float my) const {
    const auto frame = [](int code) {
        switch (code) {
            case 402: return 11;
            case 1: case 4: return 14;
            case 2: case 3: return 15;
            case 5: case 6: return 12;
            case 7: case 8: return 13;
            case 9: return 10;
            case 11: return 9;
            default: return 8;   // 100..131, 400, 401
        }
    };
    if (key == 0) {
        if (!tags.open) return -1;
        if (tags.dragging) return frame(402);
        const int scale = std::max(1, fc.wnd_scale);
        if (locked() || mx < tags.x || mx >= tags.x + (tags.cw + 8) * scale ||
            my < tags.y || my >= tags.y + (tags.ch + 25) * scale) return -1;
        return frame(chrome_hit(scale, static_cast<int>(tags.x), static_cast<int>(tags.y), mx, my));
    }
    const std::size_t i = index_of(key);
    if (i >= wins.size()) return -1;
    const WatchWin& w = wins[i];
    if (w.dragging || w.resize_code != 0) return frame(w.dragging ? 402 : w.cursor_code);
    if (locked()) return -1;
    const int code = hit_code(w, fc.wnd_scale, mx, my);
    return code != 0 ? frame(code) : -1;
}

// GAPBOOK: vt+0x78 of the watch window (type 6, 0x4A9780: 100 -> 534,
// 101..104 -> 535..538, the title 402 and the client 9 -> 506). CHOICE (named): the tag list
// (type 8, 0x68EA30: 9 / 402 -> 518, 408 -> 546, 409 -> 547) has no zone hit here and answers 0.
int WatchWindows::help_id_at(const FrameContext& fc, float mx, float my) const {
    for (const std::size_t wi : front_to_back()) {
        const int code = hit_code(wins[wi], fc.wnd_scale, mx, my);
        if (code == 0) continue;
        if (code == 100) return 534;
        if (code >= 101 && code <= 104) return 535 + (code - 101);
        if (code == 402 || code == 9) return 506;
        return 0;
    }
    return 0;
}

// The whole-window press (standalone, without the window stack): the tag list, then the
// windows newest-z first; a consuming window is raised (0x62E830) by taking a fresh stamp.
bool WatchWindows::click(FrameContext& fc, float mx, float my) {
    if (click_instance(fc, 0, mx, my)) {
        tags_z_ = next_open_stamp();
        return true;
    }
    for (const std::size_t wi : front_to_back()) {
        const std::uint32_t key = wins[wi].key;
        if (!click_instance(fc, key, mx, my)) continue;
        const std::size_t i = index_of(key);   // the press may have closed it (400)
        if (i < wins.size()) wins[i].z = next_open_stamp();
        return true;
    }
    return false;
}

// The stack's per-entry press: the window `key` (0 = the tag list) takes it when the point is on it.
bool WatchWindows::click_instance(FrameContext& fc, std::uint32_t key, float mx, float my) {
    if (key == 0) return click_tags(fc, mx, my);
    const int S = std::max(1, fc.wnd_scale);
    const std::size_t i = index_of(key);
    if (i >= wins.size()) return false;
    const int code = hit_code(wins[i], fc.wnd_scale, mx, my);
    if (code == 0) return false;
    WatchWin& fw = wins[i];
    // The style-4 strip slots 100..104 (0x735820: 100 + (mx - x - 4) / 24): 100 'd' locates
    // the person; 101 'e' Change View; 102..104 the order verbs (a dead slot answered 11).
    if (code >= 100 && code <= 104) {
        const int id = code;
        if (id == 100 && locate) locate(fw.ent_index1);
        // 101 'e' Change View: +332 = (+332 == 0) (0x4A97F0),
        // on the press, in either mode.
        if (id == 101) fw.mini_map = !fw.mini_map;
        // 102..104 (0x4A97F0 'f' / 'g' / 'h').
        if (id >= 102 && id <= 104 && fw.ent_index1 != 0) {
            const StripStates ss = strip_states(world_, fw.ent_index1 - 1);
            const std::uint8_t b =
                id == 102 ? ss.s102 : id == 103 ? ss.s103 : ss.s104;
            if (b != 2 && ss.man != SIZE_MAX && strip_cmd)
                strip_cmd(id, ss.man);
        }
        return true;
    }
    // A double click on the client (hit 9 with the latch
    // dword_7B3B78) centres the main view on the watched man, the call
    // 100 makes (0x4A97F0).
    if (code == 9 && dbl_latch_.pulse() && locate) locate(fw.ent_index1);
    const int mxd = static_cast<int>(mx) / S, myd = static_cast<int>(my) / S;
    if (code == 400) {
        close(i);
    } else if (code == 402) {
        // 0x7360C0: this[34] = 1, last := the raw mouse, the input lock.
        fw.dragging = true;
        fw.last_x = mxd;
        fw.last_y = myd;
        fw.cursor_code = 402;
    } else if (code >= 1 && code <= 8) {
        // 0x7361E0 with the edge flags the hit test left (0x735820).
        fw.resize_code = code;
        fw.edge_l = mx < fw.x + 4.0f * S;
        fw.edge_r = mx > fw.x + static_cast<float>(fw.cw * S);
        fw.edge_t = my < fw.y + 4.0f * S;
        fw.edge_b = my > fw.y + static_cast<float>((fw.ch + 17) * S);
        fw.last_x = mxd;
        fw.last_y = myd;
        fw.cursor_code = code;
    }
    return true;   // 9/11 = inside dead zone: consumed, no action
}

void WatchWindows::on_raised(std::uint32_t key, std::uint64_t stamp) {
    if (key == 0) {
        tags_z_ = stamp;
        return;
    }
    const std::size_t i = index_of(key);
    if (i < wins.size()) wins[i].z = stamp;
}

std::size_t WatchWindows::index_of(std::uint32_t key) const {
    for (std::size_t i = 0; i < wins.size(); ++i)
        if (wins[i].key == key) return i;
    return wins.size();
}

std::vector<std::size_t> WatchWindows::front_to_back() const {
    std::vector<std::size_t> order(wins.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(),
                     [this](std::size_t a, std::size_t b) { return wins[a].z > wins[b].z; });
    return order;
}

void WatchWindows::z_instances(std::vector<ZInstance>& out) const {
    if (tags.open) out.push_back(ZInstance{0, tags_z_});
    for (const WatchWin& w : wins) out.push_back(ZInstance{w.key, w.z});
}

// 0x736110, every frame while this[34]: delta-based, x quantised on the PREVIOUS
// mouse (`last_x & ~3`), the clamps in the retail order, last := the mouse, then vt+0x24.
void WatchWindows::move_step(WatchWin& w, int mx, int my, int sw, int sh, int S) {
    int x = static_cast<int>(w.x) / S;
    int y = static_cast<int>(w.y) / S;
    x = x - (w.last_x & ~3) + mx;
    y = y - w.last_y + my;
    x = std::min(x, sw);        // x <= this[29] - w
    x = std::max(x, -w.cw);     // x >= this[28]
    y = std::min(y, sh);        // y <= this[27] - h
    y = std::max(y, 0);         // y >= this[26]
    w.last_x = mx;
    w.last_y = my;
    w.x = static_cast<float>(x * S);
    w.y = static_cast<float>(y * S);
    layout(w, S);
}

// 0x736230 (thunk 0x4070BD; @0x736247-@0x7366DB), every frame while this[36].
void WatchWindows::resize_step(WatchWin& w, int mx, int my, int sw, int sh, int S) {
    int x = static_cast<int>(w.x) / S, y = static_cast<int>(w.y) / S;
    int cw = w.cw, ch = w.ch;
    const int x0 = x, y0 = y, cw0 = cw, ch0 = ch;
    const int rout = x + cw + 8, bout = y + ch + 25;
    const int mxq = mx & 0xFFFC;   // L67; y stays raw
    const auto warp = [&](int wx, int wy) {
        if (warp_cursor) warp_cursor(wx, wy);
        w.last_x = wx;
        w.last_y = wy;
    };
    // Corner acquisition: a flag, the cursor warped onto the corner, its code, and no resize
    // that frame.
    const auto acquire = [&](bool& flag, int wx, int wy, int code) {
        flag = true;
        warp(wx, wy);
        w.cursor_code = code;
    };
    const auto t_checks = [&]() -> bool {
        if (!w.edge_l && x >= mxq) { acquire(w.edge_l, x, y, 1); return true; }
        if (!w.edge_r && rout <= mxq) { acquire(w.edge_r, rout, y, 3); return true; }
        return false;
    };
    if (w.edge_l) {
        if (!w.edge_b && bout <= my) { acquire(w.edge_b, x, bout, 2); return; }
        if (!w.edge_t && y >= my) { acquire(w.edge_t, x, y, 1); return; }
    } else if (w.edge_r) {
        if (!w.edge_b && bout <= my) { acquire(w.edge_b, rout, bout, 4); return; }
        if (!w.edge_t && y >= my) { acquire(w.edge_t, rout, y, 3); return; }
        if (w.edge_t && t_checks()) return;
    } else if (w.edge_t) {
        if (t_checks()) return;
    } else if (w.edge_b) {
        if (!w.edge_l && x >= mxq) { acquire(w.edge_l, x, bout, 2); return; }
        if (!w.edge_r && rout <= mxq) { acquire(w.edge_r, rout, bout, 4); return; }
    }
    // Apply.
    if (w.edge_r) cw += mxq - w.last_x;
    if (w.edge_b) ch += my - w.last_y;
    if (w.edge_l) { const int d = mxq - w.last_x; x += d; cw -= d; }
    if (w.edge_t) { const int d = my - w.last_y; y += d; ch -= d; }
    // Clamps: each reverts its whole axis.
    bool rev_x = false, rev_y = false;
    if (cw < 96 || cw > sw - 6) { x = x0; cw = cw0; rev_x = true; }
    if (ch < 96 || ch > sh - 24) { y = y0; ch = ch0; rev_y = true; }
    // A reverted axis warps the cursor back to last (L231 / L235); else last := the mouse.
    if (rev_x || rev_y) {
        if (warp_cursor)
            warp_cursor(rev_x ? w.last_x : mx, rev_y ? w.last_y : my);
    }
    if (!rev_x) w.last_x = mxq;
    if (!rev_y) w.last_y = my;
    w.x = static_cast<float>(x * S);
    w.y = static_cast<float>(y * S);
    w.cw = cw;
    w.ch = ch;
    layout(w, S);   // L238: vt+0x24
}

void WatchWindows::track(const platform::InputFrame& in,
                         const FrameContext& fc) {
    // The double-click latch, polled every frame as 0x765550 does:
    // a held button stays held until it is up and the lock dword_902C78 has
    // passed, which arms dword_902C7C = now + GetDoubleClickTime; a press
    // before that deadline sets dword_7B3B78 for this frame and locks for 4x
    // the time. The time is the OS setting read once at start
    // (set_double_click_ms; 0x764A70), not a fixed 500 ms.
    dbl_latch_.step(in.lmb_down || in.clicked, clock_, dbl_time_s_, dbl_lock_s_);   // ui/double_click.h
    if (tags.open && tags.dragging) {
        tags.x = (in.left_released ? in.release_x : in.mouse_x) - tags.grab_x;
        tags.y = (in.left_released ? in.release_y : in.mouse_y) - tags.grab_y;
        fit_tags(fc);
        if (!in.lmb_down || in.left_released) tags.dragging = false;
    }
    if (wins.empty()) return;
    // 0x7368C0 (run first by each window's update): the move step, the resize step, then the
    // releases (0x7361B0 / 0x7366F0), in that order, every frame.
    const int S = std::max(1, fc.wnd_scale);
    const int sw = fc.fb.w / S, sh = fc.fb.h / S;
    const int mxd = static_cast<int>(in.mouse_x) / S, myd = static_cast<int>(in.mouse_y) / S;
    for (WatchWin& w : wins) {
        if (w.dragging) move_step(w, mxd, myd, sw, sh, S);
        if (w.resize_code != 0) resize_step(w, mxd, myd, sw, sh, S);
        if (!in.lmb_down) {
            if (w.dragging) w.dragging = false;
            if (w.resize_code != 0) {
                // 0x7366F0: warp to (last_x, last_y); the lock is released.
                if (warp_cursor) warp_cursor(w.last_x, w.last_y);
                w.resize_code = 0;
                w.edge_l = w.edge_r = w.edge_t = w.edge_b = false;
            }
        }
    }
}

// Chrome + the follow view + the 0x68E120 status line band.
// No per-frame clamp (retail has none); the drag bounds apply once when the
// framebuffer size changes (the windowed / resizable OS window), so a shrink cannot
// strand a window.
void WatchWindows::clamp_to_framebuffer(const present::Framebuffer& fbr, int S) {
    if (fbr.w != last_fb_w_ || fbr.h != last_fb_h_) {
        const int sw = fbr.w / std::max(1, S), sh = fbr.h / std::max(1, S);
        for (WatchWin& v : wins) {
            const int xd = std::clamp(static_cast<int>(v.x) / std::max(1, S), -v.cw, sw);
            const int yd = std::clamp(static_cast<int>(v.y) / std::max(1, S), 0, sh);
            v.x = static_cast<float>(xd * S);
            v.y = static_cast<float>(yd * S);
        }
        last_fb_w_ = fbr.w;
        last_fb_h_ = fbr.h;
    }
}

// Whole-window paint (standalone): back to front by z, the tag list on top.
void WatchWindows::draw(FrameContext& fc) {
    std::vector<std::size_t> order = front_to_back();
    std::vector<std::uint32_t> keys;
    for (auto it = order.rbegin(); it != order.rend(); ++it) keys.push_back(wins[*it].key);
    for (const std::uint32_t key : keys) draw_instance(fc, key);
    draw_tags(fc);
}

// The stack's per-entry paint (key 0 = the tag list). A window whose person died closes itself.
void WatchWindows::draw_instance(FrameContext& fc, std::uint32_t key) {
    if (key == 0) {
        draw_tags(fc);
        return;
    }
    const std::size_t i = index_of(key);
    if (i >= wins.size()) return;
    present::Framebuffer& fbr = fc.fb;
    const int S = fc.wnd_scale;
    clamp_to_framebuffer(fbr, S);
    const core::GangCommands cmds = gang_commands(world_);
    WatchWin& w = wins[i];
    const auto& all = world_.entities().all();
    if (w.ent_index1 == 0 || w.ent_index1 > all.size() || !all[w.ent_index1 - 1].alive) {
        close(i);
        return;
    }
    const core::Entity& e = all[w.ent_index1 - 1];
    // 0x4A97F0: "%c%c. %s" = the marker char, the forename's initial,
    // ". ", the surname (U17: the marker, watch_title_mark).
    std::string nick, sur;
    const std::string mark = watch_title_mark(world_, e);
    std::string title = wq_.person_ident(e, nick, sur)
                            ? mark + leader_initial_name(nick, sur)
                            : mark + wq_.person_name(e);
    // The title is centred between the cap and the right border (0x736FA0,
    // align 0) in palette 255 (0x4A97F0 L78: 0x7389C0(text, 255, 0)).
    draw_chrome_window(fbr, assets_, S, static_cast<int>(w.x),
                       static_cast<int>(w.y), w.cw, w.ch, "");
    if (assets_.pal)
        draw_chrome_title_centred(fbr, assets_, S, static_cast<int>(w.x),
                                  static_cast<int>(w.y), w.cw, title, (*assets_.pal)[255]);
    const int cx0 = static_cast<int>(w.x) + 4 * S;
    const int cy0 = static_cast<int>(w.y) + 21 * S;
    // The style-4 strip (WindowIcons fr 3) at the client top, clipped
    // to the client width.
    if (assets_.winicons_bank &&
        assets_.winicons_bank->size() > static_cast<std::size_t>(kStripFrame)) {
        const assets::Sprite& st =
            (*assets_.winicons_bank)[static_cast<std::size_t>(kStripFrame)];
        for (int yy = 0; yy < st.h && yy < kStripH; ++yy)
            for (int xx = 0; xx < st.w && xx < w.cw; ++xx) {
                const Rgba c = st.pixels[static_cast<std::size_t>(yy) * st.w + xx];
                if (c.a == 0) continue;
                fill_rect(fbr, cx0 + xx * S, cy0 + yy * S, S, S, c);
            }
    }
    // The follow view: an IsoView pass into the client target below
    // the strip, centred on the person (the type-6 street viewport).
    const int vw = w.cw * S, vh = (w.ch - kStripH) * S;
    // The order band (0x4A8D10): blitted at the client
    // origin below the strip, then this[47] += this[93], so the view
    // (either mode) starts under it at its own size, clipped at the
    // client bottom.
    const int band_h = w.band ? w.band_h : 0;   // this[91] / this[93]
    draw_band(fbr, S, w, cx0, cy0 + kStripH * S);
    const int my0 = cy0 + (kStripH + band_h) * S;
    const int clip_b = cy0 + w.ch * S;
    if (w.mini_map) {
        // +332 set: 0x4A8D10 runs the follow step's map
        // arm and 0x4A9F60 in place of the street compose (no flip step,
        // no flip badge).
        draw_mini_map(fbr, S, w, all[follow_target(all, w.ent_index1 - 1, &cmds)],
                      e, cx0, my0, clip_b);
    } else if (view_ && vw > 0 && vh > 0) {
        if (w.wfb.w != vw || w.wfb.h != vh) {
            w.wfb.w = vw;
            w.wfb.h = vh;
        }
        w.wfb.px.assign(static_cast<std::size_t>(vw) * vh,
                        Rgba{12, 10, 8, 255});
        // The position asked - his, or his (leader's) car
        // while that man rides in it (0x4A9DA0 / 0x4A9380).
        const core::Entity& at = all[follow_target(all, w.ent_index1 - 1, &cmds)];
        // 0x4A9380's flip step comes before the compose.
        if (world_.grid())
            w.flipped = follow_flip(*world_.grid(), at.fine_col, at.fine_row,
                                    w.flipped);
        present::Camera wc;
        wc.set_zoom(static_cast<float>(S));
        wc.set_flipped(w.flipped);   // This window's +0x13C
        // The watch window composes with rebuildPick 0 and its
        // client (less the strip) as viewW / viewH (0x4A8D10 ->
        // 0x5C5400 via vt+0x6C): one V at the client centre, no band.
        {
            present::Camera::ComposeWindow cwin;
            cwin.view_w = cwin.client_w = w.cw;
            cwin.view_h = cwin.client_h = w.ch - kStripH;
            cwin.band = false;
            wc.set_compose_window(cwin);
        }
        follow_camera(at, w.flipped, w.cw, w.ch - kStripH, wc);
        view_->render(w.wfb, wc);
        for (int yy = 0; yy < vh; ++yy) {
            const int dy = my0 + yy;
            if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
            for (int xx = 0; xx < vw; ++xx) {
                const int dx = cx0 + xx;
                if (dx < 0 || dx >= fbr.w) continue;
                fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                    w.wfb.px[static_cast<std::size_t>(yy) * vw + xx];
            }
        }
        // The flip badge after the compose (0x4A8D10)
        // : the view's top-left below the strip, its client width.
        if (w.flipped) draw_flip_badge(fbr, assets_, S, cx0, my0, vw);
    }
    // The skills panel after the view, in either mode (0x4A8D10).
    draw_skills(fbr, S, w, cx0, my0, clip_b);
    // The strip faces 0x4A8D10 draws through 0x737990
    // (style 4): face c < 105 = fr c-70 at slot c-100, 105..109 = fr
    // c-72 at slot c-105, from the strip origin plus the frame hotspot,
    // clipped to the client. 101 while +332 == 0 (the street
    // mode); 107 / 108 / 109 = 102 / 103 / 104 dead; 103 lit.
    if (assets_.winicons_bank) {
        const auto& bank = *assets_.winicons_bank;
        const auto face = [&](int fr, int slot) {
            if (static_cast<std::size_t>(fr) >= bank.size()) return;
            const assets::Sprite& sp = bank[static_cast<std::size_t>(fr)];
            if (sp.w <= 0 || sp.h <= 0) return;
            const int px = cx0 + (24 * slot + sp.hotspot_x) * S;
            if (px >= cx0 + w.cw * S) return;
            draw_sprite_clipped(fbr, sp, px, cy0 + sp.hotspot_y * S, S,
                                cx0 + w.cw * S);
        };
        const StripStates ss = strip_states(world_, w.ent_index1 - 1);
        if (!w.mini_map) face(31, 1);
        if (ss.s102 == 2) face(35, 2);
        if (ss.s103 == 2) face(36, 3);
        else if (ss.s103 == 1) face(33, 3);
        if (ss.s104 == 2) face(37, 4);
    }
}

}  // namespace goc::game::ui
