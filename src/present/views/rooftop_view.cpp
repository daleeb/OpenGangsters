// The Rooftop view's draw (0x756FE0) — see rooftop_view.h
// for the retail model and anchors.
//
// Recode notes (reductions, each documented against the retail line):
//  * Tint chain (first match wins, in retail's order 8, 4, 2,
//    0x1000, 1+mode 7, 0x20, 0x100, 0x10, 0x80, 0x200, 0x400, 1): drawn are
//    0x10 Land Value and 0x80 Security, 0x200 Hostility
//    and 0x400 Crime Hot Spots. Bits 8 (the lieutenant legend's follow
//    target v200), 0x20 / 0x100 (the Controlled / Business
//    legend picks v198/v199 over the business-kind bases map[614..630],)
//    are drawn. The view-request grids 4
//    (selection 0xBC), 2 (site mask 0xB7), 1 + mode 7 (the protection
//    ramp) and 1 (eligible 0xE3, the last arm), with the bit-1 co-gate
//    `(layers & 1) == 0 || 0x411D30(+0x1F8)` on 2 and every layer arm; the
//    book map installs them (game/ui/book/map_page.cpp). The 0x1000 plane
//    (+0x1FC, Employ Police's crime-type pick, 0xD6): lane police2.
//  * Security: a type 1..10 cell known to the local gang shades
//    ramp[vt+0xE4 >> 1]; vt+0xE4 = 0x524720 on the master (0x6FDB50
//    forwards a part): owner = the racket gang (vt+0xB0, cell+0x30), else
//    the vt+0xA8 person's gang (kinds 28-31: the recode's runner_gang),
//    else 15; it counts the cell's occupant chain - police/FBI kinds
//    0x11-0x14 when the owner is 15, gang kinds 0x1C-0x1F of the owner's
//    gang - capped at 15. The chain = the persons standing on the master
//    cell (riders and the jailed are off it; corpses stay on it).
//  * Hostility: the same gate plus a vt+0xA8 record; shade
//    ramp[0x5A4400(record, local) >> 5] = ((h - f + 256) >> 1) >> 5 of the
//    runner person (runner_entity) or the tag-15 occupier (occ_hostility /
//    occ_fear), or the gang command of a gang-run lot
//    (cmd+0x18+local = GangDef::hostility, +0x1C = 0; 0x525700 returns
//    cell+0x2C = the kind-0x1E occupier, 0x61FB40 0x527640).
//  * Crime Hot Spots: a content cell (GetType != 0) in a block
//    whose event counter +0x76 != 0 shades ramp[block +0x74 >> 5]
//    (CityGrid::block_events).
//  * The 0x40 event icons: every map cell's event byte (cell
//    vt+0x28 = Cell::event_flags) draws one Headquarters.spr frame (the
//    window+0xA8 bank) at the cell's top-left: value 2 (a death) fr 7, else
//    1 (bomb) fr 6, else 4 (fire) fr 5, else 0x40 fr 4.
//  * Trams carry the +0x4A heading nudge (A, 0x4A9F60): north x - 1,
//    east y - 1, south x + 2, west y + 2.
//  * the 0x800 planes map[610..613] are the STORED bytes
//    CityGrid::zone_plane_at (core/map/territory_planes.h: 0x5C3C80 run at
//    session start / load / each week's management-screen entry, never per
//    frame); the draw reads all eight bits - the four 2-px edges and the 2x2
//    corners (L1454 / L1412 / L1516 / L1547) - from the first plane carrying
//    each in the +484 rotation.
//  * B: the mobile / train passes are skipped while map[1466] (city+0x16E8, the
//    week-complete latch) is set: RooftopFrame::mobiles (0x4A9F60 L358 / L678, 0x756FE0
//    L828 / L1137); the rail deck draws either way.
//  * the mobile pass walks the TRUNCATED cam / 20 start (0x4A9F60), the
//    rail column test is inclusive and the train cars walk the rows
//    row0 - 1 .. row0 + nrows - 1 only.
#include "present/views/rooftop_view.h"

#include "core/sim/block_overlays.h"
#include "core/sim/business_rows.h"
#include "core/sim/lot_security.h"

#include <algorithm>
#include <cstddef>
#include <limits>

#include "present/views/poi_icons.h"

namespace goc::present {

using goc::assets::Rgba;

namespace {

int floor_div(int a, int b) {
    int q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

struct Clip {
    int x0, y0, x1, y1;   // [x0,x1) x [y0,y1)
};

void fill(Framebuffer& fb, const Clip& c, int x, int y, int w, int h,
          Rgba col) {
    const int ax = std::max(x, c.x0), ay = std::max(y, c.y0);
    const int bx = std::min(x + w, c.x1), by = std::min(y + h, c.y1);
    col.a = 255;
    for (int py = ay; py < by; ++py) {
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        for (int px = ax; px < bx; ++px) row[px] = col;
    }
}

// A 20x20 tile at (x,y): opaque (BltFast mode 16) or keyed on index 0
// (mode 17, SRCCOLORKEY; the decoded index-0 texel has alpha 0).
void tile(Framebuffer& fb, const Clip& c, const goc::assets::Tile& t, int x,
          int y, bool keyed) {
    for (int ty = 0; ty < t.h; ++ty) {
        const int py = y + ty;
        if (py < c.y0 || py >= c.y1) continue;
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        const Rgba* src = t.pixels.data() + static_cast<std::size_t>(ty) * t.w;
        for (int tx = 0; tx < t.w; ++tx) {
            const int px = x + tx;
            if (px < c.x0 || px >= c.x1) continue;
            Rgba s = src[tx];
            if (keyed) {
                if (s.a == 0) continue;
            } else {
                s.a = 255;
            }
            row[px] = s;
        }
    }
}

// 0x40658C: a sprite frame at its top-left (callers apply the centring).
void sprite(Framebuffer& fb, const Clip& c, const goc::assets::SpriteBank& b,
            int frame, int x, int y) {
    if (frame < 0 || static_cast<std::size_t>(frame) >= b.size()) return;
    const goc::assets::Sprite& s = b[static_cast<std::size_t>(frame)];
    for (int sy = 0; sy < s.h; ++sy) {
        const int py = y + sy;
        if (py < c.y0 || py >= c.y1) continue;
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        const Rgba* src = s.pixels.data() + static_cast<std::size_t>(sy) * s.w;
        for (int sx = 0; sx < s.w; ++sx) {
            const int px = x + sx;
            if (px < c.x0 || px >= c.x1) continue;
            if (src[sx].a != 0) row[px] = src[sx];
        }
    }
}

// The mobile passes' centring: the frame's middle on the position. The callers pass
// pos - (hot + (dim+1)/2) (0x4A9F60, 0x756FE0 likewise) to 0x40658C =
// 0x6A0820, which adds the frame's hotspot back (+4 / +6) before the blit. ROOF-CAR-ALIGN: it was
// left out here, so every vehicle sat a whole hotspot (half its frame) up and left of its road.
void sprite_centred(Framebuffer& fb, const Clip& c,
                    const goc::assets::SpriteBank& b, int frame, int x,
                    int y) {
    if (frame < 0 || static_cast<std::size_t>(frame) >= b.size()) return;
    const goc::assets::Sprite& s = b[static_cast<std::size_t>(frame)];
    sprite(fb, c, b, frame, x - ((s.w + 1) >> 1), y - ((s.h + 1) >> 1));
}

void outline(Framebuffer& fb, const Clip& c, int x0, int y0, int x1, int y1,
             int t, Rgba col) {
    fill(fb, c, x0, y0, x1 - x0, t, col);
    fill(fb, c, x0, y1 - t, x1 - x0, t, col);
    fill(fb, c, x0, y0, t, y1 - y0, col);
    fill(fb, c, x1 - t, y0, t, y1 - y0, col);
}

}  // namespace

int RooftopView::margin_cells(int client_px) {
    int m = ((client_px / kCell) >> 1) + 1;
    if (m % 5) m = m - m % 5 + 5;
    return m;
}

void RooftopView::clamp_camera(int fine_w, int fine_h, int client_w,
                               int client_h, int strip_h, int& cam_x,
                               int& cam_y) {
    const int mx = margin_cells(client_w);
    const int my = margin_cells(client_h);
    const int xmax = kCell * (mx + fine_w) - client_w;
    if (cam_x > xmax) cam_x = xmax;
    if (cam_x < -kCell * mx) cam_x = -kCell * mx;
    const int ymax = kCell * (my + fine_h) + strip_h - client_h;
    if (cam_y > ymax) cam_y = ymax;
    if (cam_y < -kCell * my) cam_y = -kCell * my;
}

void RooftopView::centre_camera(int world_x, int world_y, int map_w,
                                int map_h, int& cam_x, int& cam_y) {
    cam_x = kCell * world_x / 96 - map_w / 2;
    cam_y = kCell * world_y / 96 - map_h / 2;
}

int RooftopView::footprint_w(int client_w) {
    return (kCell * ((client_w << 12) / 192)) >> 12;
}

int RooftopView::footprint_h(int client_h) {
    return (kCell * ((client_h << 12) / 96)) >> 12;
}

int RooftopView::border_frame(int col, int row, int fine_w, int fine_h) {
    const bool row_in = row >= 0 && row < fine_h;
    const bool col_in = col >= 0 && col < fine_w;
    if (col == -1) {
        if (row == -1) return 4;
        if (row == fine_h) return 6;
        return row_in ? 0 : -1;
    }
    if (col == fine_w) {
        if (row == -1) return 5;
        if (row == fine_h) return 7;
        return row_in ? 1 : -1;
    }
    if (col_in) {
        if (row == -1) return 2;
        if (row == fine_h) return 3;
    }
    return -1;
}

int RooftopView::security(const goc::core::Cell& m,
                          const std::vector<goc::core::Entity>* entities) {
    // The one body is core's lot_security (0x524720); the view has no recruit lists, so
    // a free man on an unowned lot counts as faction 15 (the lists only name a recruiter k).
    return goc::core::lot_security(m, entities, nullptr);
}

int RooftopView::hostility(const goc::core::Cell& m, int g,
                           const std::vector<goc::core::Entity>* entities,
                           const std::vector<goc::core::GangDef>* gangs, const goc::core::CivicMoods* civic) {
    // 0x5A4400 on the vt+0xA8 record (the gang command included).
    return goc::core::lot_record_hostility(m, g, entities, gangs, civic);
}

int RooftopView::rail_col() const {
    // Rail column 5*map[183]+2: the el-line's block centre column (the
    // IsoView rail fence rule: the first byte-6 cell's block).
    int col = std::numeric_limits<int>::max();
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    for (int r = 0; r < fh; ++r)
        for (int c2 = 0; c2 < fw && c2 < col; ++c2) {
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(c2),
                                                static_cast<std::uint32_t>(r));
            if (c && c->ground_overlay != 0xFF) col = c2;
        }
    if (col == std::numeric_limits<int>::max()) return -1;
    return 5 * (col / 5) + 2;
}

void RooftopView::render(Framebuffer& fb, int x0, int y0, int w, int h,
                         const RooftopFrame& f,
                         const std::vector<goc::core::Entity>* entities) const {
    if (w <= 0 || h <= 0 || !art_.roofs || !art_.templates || !art_.pal)
        return;
    const Clip clip{std::max(0, x0), std::max(0, y0), std::min(fb.w, x0 + w),
                    std::min(fb.h, y0 + h)};
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) return;
    const auto& pal = *art_.pal;
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const int col0 = floor_div(f.cam_x, kCell);
    const int row0 = floor_div(f.cam_y, kCell);
    const int remx = f.cam_x - kCell * col0;
    const int remy = f.cam_y - kCell * row0;
    const int ncols = (w + kCell - 1) / kCell + 1;
    // The shared kind index, once per frame (0x756FE0).
    goc::core::BusinessRows biz_rows;
    if (f.econ && (f.layers & (kLayerControlled | kLayerTypes)) != 0)
        biz_rows = goc::core::BusinessRows::of(*f.econ);
    const int nrows = (h + kCell - 1) / kCell + 1;
    const std::size_t nroofs = art_.roofs->size();

    // ---- 1. the cell loop (rows outer) --------------------------------
    for (int i = 0; i < nrows; ++i) {
        const int row = row0 + i;
        const int sy = y0 + kCell * i - remy;
        for (int j = 0; j < ncols; ++j) {
            const int col = col0 + j;
            const int sx = x0 + kCell * j - remx;
            if (col < 0 || row < 0 || col >= fw || row >= fh) {
                const int bf = f.borders ? border_frame(col, row, fw, fh) : -1;
                if (bf >= 0 && art_.borders &&
                    static_cast<std::size_t>(bf) < art_.borders->size())
                    tile(fb, clip, (*art_.borders)[static_cast<std::size_t>(bf)],
                         sx, sy, false);
                else
                    fill(fb, clip, sx, sy, kCell, kCell, pal[0]);
                continue;
            }
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(col),
                                                static_cast<std::uint32_t>(row));
            if (c == nullptr || c->levels.empty()) {
                fill(fb, clip, sx, sy, kCell, kCell, pal[0]);
                continue;
            }
            const goc::core::Cell* m = c;
            if (c->master_col != 0xFFFF && c->master_row != 0xFFFF) {
                const goc::core::Cell* mm = grid_.at(c->master_col, c->master_row);
                if (mm) m = mm;
            }
            const int lg = f.local_gang;
            // The tint chain (implemented arms only; see the file notes).
            int tint = -1;
            const bool lot = c->type >= 1 && c->type <= 10;
            // The job-card grids, tested on THIS fine cell by
            // 0x411D30 (T:0x401CC1), ecx = view +0x1F0 / +0x1F4 / +0x1F8
            // (@00757678 / @007576A0 / @007576BD).
            const auto on = [&](const std::vector<std::uint8_t>* gm) {
                const std::size_t ix =
                    static_cast<std::size_t>(row) * static_cast<std::size_t>(fw) +
                    static_cast<std::size_t>(col);
                return gm != nullptr && ix < gm->size() && (*gm)[ix] != 0;
            };
            const bool bit1 = (f.layers & kLayerEligible) != 0;
            // `(+512 & 1) == 0 || 0x411D30(+0x1F8)`: every layer arm below
            // the grids shows only on eligible cells while bit 1 is on.
            const bool gate = !bit1 || on(f.elig);
            //  (mask 8) ahead of (0x20, 0x100).
            bool picked = false;
            if ((f.layers & kLayerLieutenant) && c->type != 0 && f.lt_blocks) {
                const std::size_t bi =
                    static_cast<std::size_t>(c->fine_row / 5u) * grid_.width() +
                    c->fine_col / 5u;
                if (bi < f.lt_blocks->size() && (*f.lt_blocks)[bi]) {
                    tint = 0xFF;
                    picked = true;
                }
            }
            // bit 4, the selection (+0x1F0) -> 0xBC. Not gated on
            // the bit-8 pick: it overrides it.
            if ((f.layers & kLayerSelection) && on(f.sel)) {
                tint = kTintSelection;
                picked = true;
            }
            // bit 2, the site mask (+0x1F4) -> 0xB7, bit-1 gated.
            if (!picked && (f.layers & kLayerSites) && on(f.sites) && gate) {
                tint = kTintSites;
                picked = true;
            }
            // bit 0x1000 / +0x1FC -> 0xD6, the Employ Police type plane
            // (lane police2). No bit-1 gate.
            if (!picked && (f.layers & kLayerEmployPolice) && on(f.emp)) {
                tint = kTintEmployPolice;
                picked = true;
            }
            // bit 1 + eligible + mode 7 (Adjust Protection) + bit 4
            // -> ramp[block+0x79+localGang + 1] (v174[n + 1]).
            if (!picked && bit1 && on(f.elig) && f.pick_mode == kPickModeProtection &&
                (f.layers & kLayerSelection)) {
                const auto* pl = grid_.block_prot_levels(c->fine_col / 5u, c->fine_row / 5u);
                const int lv = (pl && is_gang(lg))
                                   ? (*pl)[static_cast<std::size_t>(lg)]
                                   : 0;
                // Retail indexes unbounded (levels are 0..4); the
                // clamp only keeps a corrupt byte inside the 8-entry ramp.
                tint = kRamp[std::min(lv + 1, 7)];
                picked = true;
            }
            if (!picked && gate && lot && f.econ &&
                (f.layers & (kLayerControlled | kLayerTypes)) != 0) {
                const int kind = biz_rows.row_of(grid_, *m);
                if (f.layers & kLayerControlled) {
                    // vt+0x5C "owned" (a member of the local gang runs it, or
                    // its command), vt+0x64 "protected" (the racket).
                    const bool owned = m->runner_gang == lg;
                    const bool prot = m->racket_gang == lg;
                    const bool ok = (f.control_mode <= 1 && owned) ||
                                    ((f.control_mode == 0 || f.control_mode == 2) &&
                                     prot && !owned);
                    if (ok && kind != -1 &&
                        (f.kind_pick == kind || f.kind_pick == -1)) {
                        tint = 8;
                        picked = true;
                    }
                }
                if (!picked && (f.layers & kLayerTypes) && f.kind_pick == kind &&
                    kind != -1) {
                    tint = 8;
                    picked = true;
                }
            }
            if (picked || !gate) {
            } else if ((f.layers & kLayerLandValue) && c->type != 0) {
                tint = kRamp[c->land_value >> 5];
            } else if ((f.layers & kLayerSecurity) && lot && m->known_to(lg)) {
                tint = kRamp[security(*m, entities) >> 1];
            } else if ((f.layers & kLayerHostility) && lot && m->known_to(lg) &&
                       hostility(*m, lg, entities, f.gangs, f.civic) >= 0) {
                tint = kRamp[hostility(*m, lg, entities, f.gangs, f.civic) >> 5];
            } else if ((f.layers & kLayerHotSpots) && c->type != 0) {
                const auto be = grid_.block_events(c->fine_col / 5u,
                                                   c->fine_row / 5u);
                if (be.count != 0) tint = kRamp[be.heat >> 5];
            }
            // nothing tinted, bit 1, eligible, mode != 7 -> 0xE3
            // ("highlighted in blue").
            if (tint < 0 && bit1 && on(f.elig) && f.pick_mode != kPickModeProtection)
                tint = kTintEligible;
            // The base tile: the top level's template roof byte.
            const int tpl = c->levels.back();
            int roof = art_.templates->valid(tpl)
                           ? (*art_.templates)[static_cast<std::size_t>(tpl)].roof
                           : -1;
            const std::size_t ia = 2 * static_cast<std::size_t>(roof);
            if (roof >= 0 && ia + 1 < nroofs) {
                if (tint < 0) {
                    tile(fb, clip, (*art_.roofs)[ia], sx, sy, false);
                } else {
                    fill(fb, clip, sx, sy, kCell, kCell,
                         pal[static_cast<std::uint8_t>(tint)]);
                    tile(fb, clip, (*art_.roofs)[ia + 1], sx, sy, true);
                }
            }
            if (!art_.hq) continue;
            // The block-centre icon, sub (2,2) only.
            int icon = -1;
            if (c->fine_col % 5 != 2 || c->fine_row % 5 != 2) {
                // not a block centre: no icon
            } else if (c->type == 8) {
                icon = poi::civic_icon(c->civic_kind);
            } else if (c->type == 2) {
                const int owner = (m->premises && m->premises->owner_gang >= 0)
                                      ? m->premises->owner_gang
                                      : m->runner_gang;
                if (owner >= 0 && m->known_to(lg)) {
                    if (m->premises && m->premises->ill_type == 10)
                        icon = poi::hq_circle_row(poi::row_of(f.gang_rows, owner));
                    else if (owner == lg)
                        icon = 38;
                    else
                        icon = poi::gang_star_row(poi::row_of(f.gang_rows, owner));
                }
            } else if (c->type == 3 || c->type == 9) {
                if (lg >= 0 && m->runner_gang == lg) icon = 38;
            }
            if (icon >= 0) sprite(fb, clip, *art_.hq, icon, sx, sy);
            // The 0x40 event icons, every cell.
            if (f.layers & kLayerEvents) {
                const int ev = c->event_flags;
                const int efr = (ev & 2) ? 7 : (ev & 1) ? 6 : (ev & 4) ? 5
                                : (ev & 0x40) ? 4 : -1;
                // 0x6A0820 adds the frame's hotspot (fr 5/6/7).
                if (efr >= 0 && static_cast<std::size_t>(efr) < art_.hq->size()) {
                    const goc::assets::Sprite& es = (*art_.hq)[static_cast<std::size_t>(efr)];
                    sprite(fb, clip, *art_.hq, efr, sx + es.hotspot_x, sy + es.hotspot_y);
                }
            }
        }
    }

    // ---- 2. the mobile pass --------------------------------
    if (entities && f.mobiles && (art_.dots || art_.medmap)) {
        // (0x4A9F60 0x756FE0): div(cam, 20) with NO margin,
        // C truncation: for a negative camera that is not a multiple of 20 retail starts one
        // column / row further on than the floor split (the tile loop's floor is exact, 0x4A9C20
        // margin cells).
        const int mc0 = f.cam_x / kCell;
        const int mr0 = f.cam_y / kCell;
        const int vc1 = mc0 + w / kCell + 2;
        const int vr1 = mr0 + h / kCell + 2;
        // Retail walks the visible cells row-major and each cell's chain:
        // bucket the entities in that order (store order within a cell).
        std::vector<const goc::core::Entity*> vis;
        // A rider is not on a cell chain (boarding, 0x460AE0
        // case 1 -> 0x712810, takes him off the cell's vt+0x34 list), so the
        // pass never meets him: no dot. The jailed are off it by the recode's
        // chain rule (security() above).
        for (const goc::core::Entity& e : *entities)
            if (e.fine_col >= mc0 && e.fine_row >= mr0 && e.fine_col < vc1 &&
                e.fine_row < vr1 &&
                !(e.kind == goc::core::EntityKind::Person && (e.aboard || e.custody || e.detached)))   // B82
                vis.push_back(&e);
        std::stable_sort(vis.begin(), vis.end(),
                         [](const goc::core::Entity* a, const goc::core::Entity* b) {
                             return a->fine_row != b->fine_row
                                        ? a->fine_row < b->fine_row
                                        : a->fine_col < b->fine_col;
                         });
        // One chain entry's draw (returns early where retail jumps to
        // LABEL_135 without a draw).
        const auto draw_one = [&](const goc::core::Entity& e,
                                  const goc::core::Cell& cell) {
            const int col = e.fine_col, row = e.fine_row;
            const bool street = cell.type == 0;
            const int px = x0 + kCell * col - f.cam_x + kCell * e.sub_x / 96;
            const int py = y0 + kCell * row - f.cam_y + kCell * e.sub_y / 96;
            const int t = e.raw_tag;
            if (t == 8 || t == 0xC || t == 0xD) {
                if (!art_.medmap) return;
                int vx = px, vy = py;
                if (t == 8) {
                    // A (0x4A9F60, 0x756FE0): the tram's +0x4A
                    // heading nudge; n = kTramHeadings = 4 (s14 type record byte 0).
                    switch (e.heading) {
                        case 0: vx -= 1; break;
                        case 1: vy -= 1; break;   // n >> 2
                        case 2: vx += 2; break;   // n >> 1
                        default: vy += 2; break;
                    }
                }
                sprite_centred(fb, clip, *art_.medmap,
                               poi::medmap_vehicle_frame(t, e.sprite_row,
                                                         e.facing),
                               vx, vy);
                return;
            }
            if (!art_.dots || !street) return;
            const bool alive = e.alive;
            const int crowd = poi::dots_crowd(e.id);
            int fr = -1;
            switch (t) {
                case 0x10: case 0x19: case 0x23: case 0x24:
                    if (alive) fr = crowd;
                    break;
                case 0x11: case 0x12: case 0x21:
                    if (alive) fr = poi::kDotsRingPolice;
                    break;
                case 0x13: case 0x14: case 0x22:
                    if (alive) fr = poi::kDotsRingFbi;
                    break;
                case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1F: {
                    if (!alive) break;
                    const int g = e.gang;
                    const bool known = f.local_gang >= 0 &&
                                       e.identity_known_to(f.local_gang);
                    if (!is_gang(g)) {
                        fr = known ? poi::kDotsRingUnknown : crowd;
                    } else if (g != f.local_gang && !known) {
                        fr = crowd;
                    } else {
                        fr = poi::dots_ring_row(poi::row_of(f.gang_rows, g));
                    }
                    break;
                }
                case 0x1E: {   // no alive gate on this arm
                    const int g = e.gang;
                    const bool known = f.local_gang >= 0 &&
                                       e.identity_known_to(f.local_gang);
                    if (g == f.local_gang || known)
                        fr = is_gang(g)
                                 ? poi::dots_ring_row(poi::row_of(f.gang_rows, g))
                                 : poi::kDotsRingUnknown;
                    else
                        fr = crowd;
                    break;
                }
                default:
                    break;
            }
            if (fr >= 0) sprite_centred(fb, clip, *art_.dots, fr, px, py);
        };
        for (const goc::core::Entity* ep : vis) {
            const goc::core::Entity& e = *ep;
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(e.fine_col),
                                                static_cast<std::uint32_t>(e.fine_row));
            if (c == nullptr) continue;
            draw_one(e, *c);
            // 0x4A9F60 LABEL_135, after every chain
            // entry whether it drew or not: the watched man's 2-px 8x8 rect.
            // Only while he is on a cell chain: boarding (0x460AE0 case 1 ->
            // 0x712810, cell vt+0x34) takes a rider off it; the jailed are
            // off it by the recode's chain rule (security() above).
            if (ep == f.marker && !e.aboard && !e.custody) {
                const int mx = x0 + kCell * e.fine_col - f.cam_x + e.sub_x / 5 - 4;
                const int my = y0 + kCell * e.fine_row - f.cam_y + e.sub_y / 5 - 4;
                outline(fb, clip, mx, my, mx + 8, my + 8, 2, pal[f.marker_colour]);
            }
        }
    }

    // ---- 3./4. the elevated-rail deck + its train cars ------------------
    const int rc = rail_col();
    // (0x4A9F60, 0x756FE0): the column test is inclusive,
    // `0 <= j <= ncols` with j = rail column - first column.
    if (rc >= 0 && rc >= col0 && rc <= col0 + ncols) {
        const int sx = x0 + kCell * rc - f.cam_x;
        for (int i = 0; i < nrows; ++i) {
            const int row = row0 + i;
            if (row < 0 || row >= fh) continue;
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(rc),
                                                static_cast<std::uint32_t>(row));
            if (c == nullptr || c->ground_overlay == 0xFF) continue;
            const int tpl = IsoView::overlay_template(c->ground_overlay);
            if (!art_.templates->valid(tpl)) continue;
            const std::size_t ia = static_cast<std::size_t>(
                2 * (*art_.templates)[static_cast<std::size_t>(tpl)].roof);
            if (ia < nroofs)
                tile(fb, clip, (*art_.roofs)[ia], sx, y0 + kCell * row - f.cam_y,
                     true);
        }
        // The train cars of the rows row0 - 1 .. row0 + nrows - 1, in
        // row order (retail walks rows, then the chain). B: skipped while frozen.
        if (entities && f.mobiles && art_.medmap) {
            std::vector<const goc::core::Entity*> cars;
            for (const goc::core::Entity& e : *entities) {
                if (e.fine_col != rc || (e.raw_tag != 9 && e.raw_tag != 10)) continue;
                const int er = static_cast<std::int16_t>(e.fine_row);
                if (er < row0 - 1 || er > row0 + nrows - 1) continue;
                cars.push_back(&e);
            }
            std::stable_sort(cars.begin(), cars.end(),
                             [](const goc::core::Entity* a, const goc::core::Entity* b) {
                                 return a->fine_row < b->fine_row;
                             });
            for (const goc::core::Entity* ep : cars) {
                const goc::core::Entity& e = *ep;
                const int fr = e.raw_tag == 10 ? 118 : (e.facing == 0 ? 114 : 116);
                sprite_centred(fb, clip, *art_.medmap, fr,
                               sx + kCell * e.sub_x / 96,
                               y0 + kCell * e.fine_row - f.cam_y +
                                   kCell * e.sub_y / 96);
            }
        }
    }

    // ---- 5. the 0x800 territory edge planes ---------------
    if (f.layers & kLayerTerritory) {
        const int bw = static_cast<int>(grid_.width());
        const int bh = static_cast<int>(grid_.height());
        const int b0x = floor_div(f.cam_x, kBlock);
        const int b0y = floor_div(f.cam_y, kBlock);
        const int nbx = (w + kBlock - 1) / kBlock + 1;
        const int nby = (h + kBlock - 1) / kBlock + 1;
        for (int i = 0; i < nby; ++i) {
            const int br = b0y + i;
            if (br < 0 || br >= bh) continue;
            for (int j = 0; j < nbx; ++j) {
                const int bc = b0x + j;
                if (bc < 0 || bc >= bw) continue;
                // The STORED planes city[610..613] (rebuilt by 0x5C3C80
                // only at the HUD's creation), all eight bits.
                const int planes = grid_.gang_slots().n;
                PerGang<int> bits{};
                for (int g = 0; g < planes; ++g) bits[static_cast<std::size_t>(g)] = grid_.zone_plane_at(g, bc, br);
                const int bx = x0 + kBlock * bc - f.cam_x;
                const int by = y0 + kBlock * br - f.cam_y;
                // Each edge takes the first gang (rotation from +484)
                // whose plane carries it.
                const auto edge = [&](int bit, int ex, int ey, int ew, int eh) {
                    for (int k = 0; k < planes; ++k) {
                        const int g = (f.plane_phase + k) % planes;
                        if (bits[static_cast<std::size_t>(g)] & bit) {
                            fill(fb, clip, ex, ey, ew, eh,
                                 border_colour(pal, poi::row_of(f.gang_rows, g)));
                            return;
                        }
                    }
                };
                edge(1, bx, by, kBlock, 2);
                edge(2, bx, by + kBlock - 2, kBlock, 2);
                edge(4, bx, by, 2, kBlock);
                edge(8, bx + kBlock - 2, by, 2, kBlock);
                // The 2x2 inner corners (L1454 0x10, L1412+ 0x20, L1516 0x40,
                // L1547 0x80): the same first-plane-in-rotation pick.
                edge(0x10, bx, by, 2, 2);
                edge(0x20, bx, by + kBlock - 2, 2, 2);
                edge(0x40, bx + kBlock - 2, by, 2, 2);
                edge(0x80, bx + kBlock - 2, by + kBlock - 2, 2, 2);
            }
        }
    }

    // ---- 6. the tail ---------------------------------------
    if (f.flash) {
        outline(fb, clip, x0 + f.fl_x0 - f.cam_x, y0 + f.fl_y0 - f.cam_y,
                x0 + f.fl_x1 - f.cam_x, y0 + f.fl_y1 - f.cam_y, 2,
                pal[f.flash_colour]);
        if (f.flash_inner)
            outline(fb, clip, x0 + f.fl_x0 + 20 - f.cam_x, y0 + f.fl_y0 + 20 - f.cam_y,
                    x0 + f.fl_x1 - 20 - f.cam_x, y0 + f.fl_y1 - 20 - f.cam_y, 2,
                    pal[f.flash_colour]);
    }
    if ((f.layers & 0x690u) && art_.hq && art_.hq->size() > 8) {
        const goc::assets::Sprite& lg = (*art_.hq)[8];
        sprite(fb, clip, *art_.hq, 8, x0 + w - lg.w - 16, y0);
    }
    if (f.fp_x0 != -1)
        outline(fb, clip, x0 + f.fp_x0, y0 + f.fp_y0, x0 + f.fp_x1,
                y0 + f.fp_y1, 1, pal[kFootprintColour]);
}

}  // namespace goc::present
