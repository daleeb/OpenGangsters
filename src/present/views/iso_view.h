// Isometric city compositor — exact port of the original flat-cell renderer
// (render_object_flat_cell sub_5C7430 + populator sub_5C31B0 arithmetic):
//   cell (x,y): a3 = 3*(x+y) tile-columns, a4 = ceil(3*(y-x)/2) tile-rows.
//   per level: template = locations.dat[array1[level]] (52-byte record),
//   lift = array2[level]; template view-0 is a staggered grid of locations.tyl
//   atlas tiles: tile (gc,gr) -> G = a3+gc, row = a4 - (rows - even(gc)) - lift
//   - (a3 odd ? 0 : even(gc)-1) + gr; screen = (32*G, 32*row - 16*(G&1)).
// Truecolor, resolution-independent, unbounded map size.
#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "present/views/idle_poses.h"
#include "core/map/city_grid.h"
#include "core/move/birds.h"
#include "present/camera/camera.h"
#include "present/views/poi_icons.h"

namespace goc::core {
struct Projectile;   // core/fire/fire_system.h (projectile pass)
struct FireVisualTimer;   // core/fire/fire_system.h
}

namespace goc::present {

struct Framebuffer {
    int w = 0;
    int h = 0;
    std::vector<goc::assets::Rgba> px;  // row-major w*h
    void clear(goc::assets::Rgba c);
    void blit(const goc::assets::Tile& t, int dx, int dy);  // alpha over
    // Zoom-aware alpha-over: the tile's WORLD-space box [sx, sx+w*z) x
    // [sy, sy+h*z) (screen coords, z = zoom) is filled by nearest-neighbour
    // sampling. Adjacent world-aligned tiles share edges exactly (the dest
    // span is [floor(sx), floor(sx + w*z)) ), so scaled composites stay
    // seam-free at any zoom. z == 1 falls through to the fast integer blit.
    void blit_scaled(const goc::assets::Tile& t, float sx, float sy, float z);
};

// One hit-rect of the compose's pick list (retail's map+0x25D4 vector, appended by
// 0x5CC720 after each blit that carries an owner): the blitted descriptor's box clipped to
// the frame, in the frame's px, and the drawn person. A person appends one per drawn layer.
struct PickHit {
    int x = 0, y = 0, w = 0, h = 0;
    const goc::core::Entity* ent = nullptr;
};

class IsoView {
public:
    // `atlas` = locations.tyl tiles; `templates` = locations.dat content table.
    IsoView(const goc::core::CityGrid& grid, const goc::assets::TileBank& atlas,
            const goc::assets::LocationsDat& templates);

    // Optional street-furniture bank (VehicleAndStreetFurnitureSprites.dat);
    // when set, per-cell props (trees/lamps/hydrants/...) composite over the
    // ground. The bank must outlive the view.
    void set_furniture(const goc::assets::FurnitureBank* bank) { furniture_ = bank; }

    // Optional fire/damage decal bank (Graphics/Damage.dat): when set,
    // burning cells (Cell::fire_flags) draw the animated flame overlay and
    // blazing-rebuild sites keep a scorch frame. App hook (one-liner next to
    // the other banks): view->set_damage(&damage_bank).
    void set_damage(const goc::assets::DamageBank* bank) { damage_ = bank; }

    // Cut-away ("see inside") mode: buildings in the chevron band below the view
    // centre are drawn with upper floors removed and the top visible level
    // replaced by the cell's roofless-interior template (sub_5C7430 wedge model).
    // The renderer primitive defaults OFF (dumps / goc_render_scene opt in with
    // --cutaway); the live session turns it ON at every scene build (retail
    // 0x650EE0 map+0x2534 = 1) and B toggles it.
    void set_cutaway(bool on) { cutaway_ = on; }
    bool cutaway() const { return cutaway_; }
    // Remove Buildings (street strip 109 = map+0x984 == 0, toggled
    // by 0x709380 'm'): the wedge band test is skipped (every cell counts as
    // inside, ring 0) and every CORE sub-cell keeps 0 levels — the ground
    // plus its interior cap — while the 5x5 block edges keep 1 (0x5C7430).
    // Gated by the cut-away master like the wedge
    // (map+0x2534, 0x5C7430 L285). Defaults OFF (map+0x984 ctor 1).
    void set_buildings_removed(bool on) { buildings_removed_ = on; }
    bool buildings_removed() const { return buildings_removed_; }
    // The 0x5C7430 keep rule after the band test (pure; test-pinned): the
    // 5x5 feather of sub-cell (col%5, row%5) on `ring`, the Remove Buildings
    // core override, clamped to `levels`-2. Returns the levels to draw
    // (the top one swaps to the interior cap).
    // Inside the cut, level 0 drawn with its own record (retail v114 == 1, v155 set):
    // no masked-level cap and no bit-14 post-pass (0x5C7430 L448 / L743). cut_levels returns it
    // for a special or non-core single-level cell; the stub swap (1) is the same state.
    static constexpr int kCutKeepOwn = -2;
    static bool cut_single_keep(int cut) { return cut == 1 || cut == kCutKeepOwn; }
    // The count <= 1 arm of 0x5C7430 for a SINGLE-level cell: 1 = level 0 swapped to
    // the ground stub, kCutKeepOwn = kept (special / non-core). Byte +6 is a signed test.
    static int cut_single(const goc::core::Cell& c, int ring, bool removed, bool flip);
    static int cut_keep(int sx, int sy, bool flip, int ring,
                        bool buildings_removed, std::size_t levels);
    // The 0x5C7430 5x5 feather alone: the keep for `ring` and whether the
    // sub-cell is CORE (the v137 flag; edges keep 1). The count==1
    // arm swaps a core cell's level 0 to the ground stub.
    static int cut_feather(int sx, int sy, bool flip, int ring, bool& core);
    // The cut-away wedge of one frame, in map px (u = wx, v = wy),
    // built as retail builds it (0x5C5400 step 2, the eighths 0x5C2B20):
    // the near / far apexes are the map points under the client points
    // (viewW / 2, fNear) and (viewW / 2, fFar), fNear = viewH * 45 / 100
    // (viewH / 2 without the band), fFar = viewH * 10 / 100 + viewH, from
    // the scroll that centres the camera's map point on the client
    // (0x737F20). See Camera::ComposeWindow for the inputs.
    struct CutWedge {
        int u_near = 0, v_near = 0, u_far = 0, v_far = 0;
        int u_34 = 0, v_34 = 0, u_78 = 0, v_78 = 0;
        bool flip = false;
        bool band = true;
    };
    static CutWedge cut_wedge(const Camera& cam, int fb_w, int fb_h);
    // 0x5C7430: where cell (col, row)'s 5x5 block centre
    // (96 (c - c % 5) + 240 per axis) falls against the wedge: -1 outside
    // (drawn whole), else the ring 0..2 (the keep the feather starts from).
    static int cut_ring(const CutWedge& w, int fine_col, int fine_row);

    // R7 flipped map (the original's 180-degree rotated view; "flip"
    // threaded through every composition layer, IDA-adjudicated 2026-07-15).
    // The retail model — NOT a screen rotation and NOT pixel mirroring:
    //   * the render walks the world MIRRORED (entry ctors 0x71FBC0/0x71FDF0/
    //     0x71FEE0/0x71FFB0 @0x71FD5E: negate worldX/worldY/depth/railCol/
    //     fineCol/fineRow; the walker 0x5C31B0 steps cells (x-1,y-1));
    //   * anchors use the flipped variants (0x5C8F80 @0x5C902A/0x5C9071:
    //     x = 32*e5 + (192-subX) - subY, y0 = 32*(e6+2) + ((subX-subY)>>1),
    //     per-subtype NEGATIVE y biases; same block inline in 0x5C35D0
    //     case 4);
    //   * built cells / the tag-7 overlay draw the PRE-BAKED mirrored grids
    //     (52-byte record dwords [3..5] = the recode's views[1]; 0x5C3964);
    //   * directional art picks the OPPOSITE-FACING row (obj+0x10, maintained
    //     as (dir+4)&7 / (dir+8)&15 by 0x5D7BE0 @0x5D7CF9/0x5D7E21; props
    //     carry the authored flip-facing byte = CellProp::facing_flip). No
    //     sprite pixels are ever mirrored.
    // Mode control = Camera::set_flipped (the retail flag is per-VIEW —
    // street-view window +0x13C — so the recode keys the mirror on the
    // CAMERA: the app camera flips, the minimap/clipboard cameras stay
    // north-up like the original's independently-flagged map windows).
    // The app camera focus stays a NORMAL-frame world point in both modes;
    // render() derives the mirrored frame internally (fcM = -fc,
    // frM = -fr, subM = 96-sub, camM = (96*(FW+FH)-x, 48*(FH-FW)-y)),
    // so the same city spot stays centred across a toggle — the retail
    // pivot-on-centre-block behaviour (0x709380 request -> 0x707EB0 glide
    // -> 0x738070 camera transform + flag toggle).

    // Facing remap for the flipped view (retail 0x5D7BE0/0x5D7E30 opposite-
    // direction maintenance, generalized): direction-row art (8/16 facings)
    // rotates half a turn; axis/orientation rows (< 8 facings: tram axes,
    // pole orientations) are direction-agnostic and keep their row.
    static std::size_t flip_facing(std::size_t facing, std::size_t n_facings) {
        if (n_facings == 8 || n_facings == 16)
            return (facing + n_facings / 2) % n_facings;
        return facing;
    }

    // Retail's street view (0x7074E0) draws no territory /
    // Land Value layer; the layer word is carried by the app (street window
    // +0x214, app.cpp), the Rooftop and City Plan draw it.

    // Sprite-detail option (high draws the full detail
    // level + tag-4 ground slices; low forces details[0] and no slices).
    void set_sprite_detail(bool high) { sprite_detail_ = high; }
    bool sprite_detail() const { return sprite_detail_; }

    // Animation timebase (sim ticks). Drives the view-side deterministic
    // animations (the fire/scorch decal frames). The app hook is one line
    // before render():
    //   view->set_anim_time(world.sim_ticks());
    // Never set (0) = static frame — dumps stay reproducible.
    // (Retail has no junction signal heads: furniture records 10/11/12 are
    // the in-flight PROJECTILE sprites — 0x721AC0 picks 10 for a molotov,
    // 11 for a planted bomb/incendiary, 12 for the scatter bomb. The
    // / "signals" that cycled record-10 frames on lamp posts were
    // removed in v0.13.232; the projectiles draw from set_projectiles.)
    void set_anim_time(std::uint64_t sim_ticks) { anim_tick_ = sim_ticks; }
    std::uint64_t anim_time() const { return anim_tick_; }

    // The live projectile list (FireSystem::projectiles(); must
    // outlive the view). Retail registers each projectile on its cell's
    // STATIC chain (0x721AC0 / 0x721DD0 attach through cell vt+0x30 =
    // 0x61EEA0, the cell+0x20 head) with object subtype 5 (0x7219F0
    // @0x721A38), so populate 0x5C2C30 emits it only on a FLAT cell (branch
    // B: GetType == 0, anchored there) as one tag-0 content entry — no tag-4
    // ground slice (0x5C35D0 case 4 skips subtype 5) — and nothing on a
    // built cell (branch A emits subtypes 9/10/6/4 only), cut-away or not.
    // Drawn by 0x5C8F80's subtype-5 anchor (+5 / flipped -105, then minus
    // the arc byte +0x1E) through the generic furniture body: record
    // `sprite`, model row +0x11, facing +0x0E (+0x10 flipped), part = the
    // frame +0x0F. App hook (one line beside set_entities):
    //   view->set_projectiles(&world.fire().projectiles());
    void set_projectiles(const std::vector<goc::core::Projectile>* list) {
        projectiles_ = list;
    }
    // The FireVisual timers (FireSystem::fire_visuals(); must outlive the
    // view). Each one stands for retail's 0x51CC80 object and the 0x30 decal particles (subtype 4,
    // vtable 0x77F670) its 0x51D1A0 updates spawned from the Damage.dat section-A record of its
    // track; the view derives the live particles from the timer's frame (see FireVisualTimer) and
    // draws them with 0x5C8F80's subtype-4 arm (GAPMISC round 8). Replaces the
    // fire_flags stand-in (draw_fire_decal, review4).
    void set_fire_visuals(const std::vector<goc::core::FireVisualTimer>* list) {
        fire_visuals_ = list;
    }
    // The bird flocks (class 6, list +0xC4). Populate 0x5C2C30 emits each part
    // on its own cell as a tag-9 entry, built cell (branch A) or flat (branch B, with a tag-4
    // ground entry that draws nothing: record 20 has one detail), and tag 9 paints over every
    // other class (0x720080). Drawn by 0x5C8F80's default anchor (+0x35 / flipped -0x48) plus
    // the wobble +0x1C, through the generic body (record 20, row +0x11, facing +0x0E / +0x10,
    // part = frame +0x0F). App hook: view->set_birds(&world.birds().flocks());
    void set_birds(const std::vector<goc::core::BirdFlock>* list) { birds_ = list; }

    // --- Train family line followers (fix) -----------------------
    // The section-14 train stock (tag-8 trams, tag-9 master + tag-10
    // carriages) renders at its REAL entity positions: the sim-side
    // RailSystem movers (core/move/rail) replaced the view-era synthetic
    // line followers (train_pose/goods_train, retired).


    // Optional person sprite bank (PeopleSprites.dat); when set, Person-kind
    // entities render as layered paper-doll sprites instead of markers.
    void set_people(const goc::assets::PeopleBank* bank) { people_ = bank; }
    // B48: the clock of the standing people's poses (idle_poses.h); without it they hold the simulation's picture.
    void set_idle_clock(const goc::data::ActionsTable* actions, std::uint64_t updates, int speed) {
        idle_.set_clock(actions, updates, speed);
    }
    // 6id.spr is never drawn in retail (checksum read only, 0x5946E0).
    // Optional person shadow blob (shadow.spr, 1 frame 29x16), drawn under the
    // paper-doll layers (people bank full reader 0x71F0B0 loads it alongside).
    void set_shadow(const goc::assets::SpriteBank* bank) { shadow_ = bank; }
    // Section-11 walk-quadrant rows as 94 per-shape 4-bit masks (bit 2*qx+qy,
    // qx = subX>=48 — MovementSystem::walk_quad_rows().data()). Enables the
    // retail +3 kerb drop: person-family sprites
    // and their marker ellipse draw 3 px lower when the position is NOT a
    // raised pavement quadrant (0x5C8F80 @0x5C9342 gate = T:0x4080DF ->
    // 0x606450; the peoplesprites §4.1 "timer bob" reading is dead).
    void set_walk_quadrants(const std::uint8_t* rows94) { quad_rows_ = rows94; }
    // Entity source for the in-cell person pass. Flat cells show their
    // people; people on built cells are indoors and are never drawn, in the
    // cut-away either (U3: retail populate 0x5C2C30 branch A).
    void set_entities(const goc::core::EntityStore* store) { entities_ = store; }

    // --- Selection rings + status markers (sub_5C8F80 §5.5 overlay pass,).
    // The marker bank resolves STATICALLY to furniture TYPE
    // RECORD 33 (closed: mk = dword(map+0x940ptr + 532) =
    // &typeRecords[33].details — 532 = 33*16 + 4 — so the "8-byte player
    // stride" is the DetailItem array of record 33). Slot map (detail idx =
    // (byteOff - 4) / 8):
    //   D[p]      person static ring (one 22x11 diamond; p = player 0..3,
    //             5 = none)          — mk[8p+4]
    //   D[p+6]    person pulse ring, 6 phase parts — mk[8p+52]
    //   D[4]      police/FBI (HQ) marker           — mk+36 (no stride)
    //   D[10]     incident marker (status bit 7)   — mk+84
    //   D[11]     guard / stand hand mk+92
    //   D[p+12]   vehicle static ring (4 corner brackets) — mk[8p+100]
    //   D[p+16]   vehicle pulse ring, 6 phase parts x 4   — mk[8p+132]
    // Local-gang units always carry the static ring; selection makes it
    // pulse (the exact bits 12..16 + dir 17 ping-pong). Rivals ring while
    // their visible-to-me byte +0x5C+local (Entity::seen_cooldown) is set.
    // Incident marker = flags84 bit 7 (Entity::arrested).
    void set_local_gang(int gang) { local_gang_ = gang; }
    // The D[p] / D[p+6] / D[p+12] / D[p+16] marker
    // index p is the gang's colour row, map+0x214[gang] (0x5C8F80 @L1427 /
    // @L973: `v23 = 0x666AB0(flags84 & 0x1F)`), not its slot.
    void set_gang_rows(const poi::GangRows& rows) { gang_rows_ = rows; }
    bool seen_by_local(const goc::core::Entity& e) const {
        return local_gang_ >= 0 && local_gang_ <= 3 &&
               e.seen_cooldown[static_cast<std::size_t>(local_gang_)] != 0;
    }
    // Entity ids carrying the selection pulse (the app's selected units).
    void set_selection(const std::vector<std::uint32_t>& ids);
    // Entity ids whose current order draws the
    // D[11] guard / stand marker (0x5C8F80: order +0x10 ==
    // 0x1E GuardPosition, or 4 Stand on its stand goal). The app passes
    // them (the view has no order book); local-gang, not-arrested units.
    void set_guard_markers(const std::vector<std::uint32_t>& ids) {
        guard_ids_ = ids;
        std::sort(guard_ids_.begin(), guard_ids_.end());
    }

    // While a sink is set, render() appends one PickHit per drawn layer of every
    // pickable person (0x5CC720 f.187-f.190 / f.440-f.454), in DRAW order (back to front); the
    // owner of the sink reverses it to retail's front-to-back list. Markers / rings add none
    // (their blits pass owner 0). nullptr = record nothing (watch windows, dumps).
    void set_pick_sink(std::vector<PickHit>* sink) const { pick_sink_ = sink; }

    // Render into fb using the camera (world = iso pixel space). fb must be sized.
    void render(Framebuffer& fb, const Camera& cam) const;

    // Fine cell -> iso pixel of the cell's 96px anchor (pre-camera, patch
    // top-left). NOT a point on the cell's diamond: anchor + (48, 16) lies 48 px
    // left of and 65 px below the diamond's centre camera
    // and pick code takes map_to_view below.
    static void cell_to_iso(int fine_col, int fine_row, int& sx, int& sy);
    // Where a map point is in the view's world frame
    // (the frame Camera::world_to_screen takes and set_focus is given). Retail
    // 0x7380D0 unflipped: x = wx + wy - scrollX, y = (wy - wx) / 2 - 48 -
    // scrollY, wx = 96 * col + subX, wy = 96 * row + subY (the inverse
    // 0x7381B0 and the centring 0x737F20 agree); the compose is handed
    // scrollY - 1 (0x5C5400), so the drawn point is one row lower:
    // (wx + wy, (wy - wx) / 2 - 49). The / 2 truncates, as retail's does.
    // A camera focused here puts the point at the client centre in both the
    // plain and the flipped view (render_cam mirrors about the same points).
    static constexpr int kMapViewDrop = 49;
    static void map_to_view(int wx, int wy, float& vx, float& vy);
    // The same for a fine cell + a sub offset in map px (0..95 on the cell).
    static void cell_to_view(int fine_col, int fine_row, int sub_x, int sub_y,
                             float& vx, float& vy);
    // The centre of a cell's ground diamond (sub 48, 48):
    // (96 (c + r) + 96, 48 (r - c) - 49). Its W corner is sub (0, 0) at
    // (-96, 0) from it, N (96, 0) at (0, -48), E (96, 96) at (+96, 0), S
    // (0, 96) at (0, +48).
    static void cell_centre_view(int fine_col, int fine_row, float& vx,
                                 float& vy);
    // The inverse (0x7381B0 unflipped, continuous): a view-world point -> the
    // map point under it, in map px.
    static void view_to_map(float vx, float vy, float& wx, float& wy);
    // The street's scroll clamp (retail 0x7079B0 / 0x7078E0 /
    // 0x7090C0): the camera's map point (the client centre's, in integers)
    // is kept on the map rectangle [0, 96 fine_w] x [0, 96 fine_h], bounds
    // inclusive; a focus on the map is left exactly as it is (false), a
    // clamped one is re-centred on the clamped point (true) with the scroll
    // x quantised & ~3 against the client width `client_w` (world px; 0 =
    // no quantisation).
    static bool clamp_focus_to_grid(float& wx, float& wy, int fine_w,
                                    int fine_h, int client_w = 0);
    // Inverse: screen pixel (through camera) -> nearest fine cell. Returns false if
    // the point maps outside the grid. Flip-aware (inverts the flipped
    // projection back to a normal-frame point first).
    // The same inverse with no map test (0x7381B0 alone: the street's title
    // asks for the cell under a pointer that may be off the map), the cell
    // by C's truncating divide as retail's (map px -95..-1 off the
    // top / left edge is the edge cell; screen_to_cell floors).
    void screen_to_fine(float screen_x, float screen_y, const Framebuffer& fb,
                        const Camera& cam, int& fine_col, int& fine_row) const;
    bool screen_to_cell(float screen_x, float screen_y, const Framebuffer& fb,
                        const Camera& cam, int& fine_col, int& fine_row) const;
    // The cell whose picture is under the pointer: the front-most one render() paints there, with the
    // cut-away as drawn; on bare street the cell of the ground point. False off the map.
    static constexpr int kPickCols = 16;   // the widest template reaches this many tile columns at most
    bool pick_cell(float screen_x, float screen_y, const Framebuffer& fb,
                   const Camera& cam, int& fine_col, int& fine_row) const;

    // Pixel bounds of the whole map in iso screen space (for centering the camera).
    void iso_extent(int& min_x, int& min_y, int& max_x, int& max_y) const;

    // Tag-7 ground-overlay LUT (map+0x828): cell byte6 -> locations.dat template,
    // or -1 if that LUT entry hasn't been recovered yet.
    static int overlay_template(std::uint8_t byte6);

    // The vehicle kinds' y anchor bias (0x5C8F80, @0x5C9199-
    // @0x5C922D): kind 9 (head) 0x32 + bob unflipped, flipped -(0x4B + bob)
    // (here the retail negative variant + the 128 re-seat = 53 - bob);
    // kind 10 (carriage) 0x38 + bob / flipped 56 - bob; both then -0x7B.
    // `bob` = the object's +0x54 bit 0. Other kinds as before.
    static int vehicle_y_bias(std::uint8_t raw_tag, bool flip, int bob);

private:
    // view: 0 normal / 1 flipped / 2 and 3 the record's two extra grids
    // (retail takes them for a cell the fire's block notify flagged;
    // no caller asks for them); falls back to view 0 when the requested
    // view is empty.
    void draw_template(Framebuffer& fb, const Camera& cam, std::size_t tidx,
                       int a3, int a4, int lift, int view = 0) const;
    // Tag-4 ground slice (details[1] slab) / tag-0 standing part of one prop
    // (split so the painter's sort can interleave them with other classes).
    // `flip` selects the flipped anchor/facing variant; a3/a4 arrive already
    // mirrored by the sweep.
    void draw_prop_slab(Framebuffer& fb, const Camera& cam,
                        const goc::core::CellProp& p, int a3, int a4,
                        bool flip) const;
    void draw_prop_standing(Framebuffer& fb, const Camera& cam,
                            const goc::core::CellProp& p, int a3, int a4,
                            bool flip) const;
    // One projectile (see set_projectiles); a3/a4 arrive mirrored in
    // flip mode like the prop draws.
    void draw_projectile(Framebuffer& fb, const Camera& cam,
                         const goc::core::Projectile& p, int a3, int a4,
                         bool flip) const;
    // One bird part (see set_birds).
    void draw_bird(Framebuffer& fb, const Camera& cam, const goc::core::BirdPart& p, int a3,
                   int a4, bool flip) const;
    // One live decal particle (0x51D1A0's 0x30 object: +0x0C sprite, +0x18 / +0x1C offsets, +4 / +6
    // cell, +8 / +9 sub-cell point, +0x0F frame, +0x20 orientation, +0x28 exterior flag).
    struct FlameDecal {
        std::uint16_t col = 0, row = 0;
        int xoff = 0, yoff = 0;   // +0x18, +0x1C (the section-A y minus 48)
        int sub_x = 0, sub_y = 0;   // +8, +9
        int frame = 0;            // +0x0F
        int type = 0;             // +0x0C (the bank's frameset)
        bool second = false;      // +0x20: block 2's (the x + 1 cell's) particles
        bool interior = false;    // +0x28 == 0
    };
    // 0x5C8F80's subtype-4 arm (GAPMISC round 8): the anchor with the 2/3/4 bias, the
    // particle's offsets, the descriptor anchor 5.2 on the bank's frame.
    void draw_flame_decal(Framebuffer& fb, const Camera& cam, const FlameDecal& d, int a3, int a4,
                          int stagger, bool flip) const;
    // `art`: another picture of the same size in its place.
    void draw_prop_sprite(Framebuffer& fb, const Camera& cam, std::size_t sprite_idx,
                          int anchor_x, int anchor_y, const goc::assets::Tile* art = nullptr,
                          const goc::core::Entity* owner = nullptr) const;
    // Cut-away level cap for a cell: -1 = draw all levels; otherwise the count of
    // levels to draw where the TOP one's template is replaced by def_lo/def_hi.
    // `wedge` = the frame's cut_wedge (built from the APP camera).
    int cut_levels(const goc::core::Cell& c, const CutWedge& wedge) const;
    // Layered person sprite draw. Returns false if
    // the entity's sprite state doesn't resolve (caller falls back to a marker).
    bool draw_person(Framebuffer& fb, const Camera& cam,
                     const goc::core::Entity& e, bool flip) const;
    // T5: the tag-4 selection ellipse (shadow.spr, map+0x844) under a
    // static marker-family entity at its person anchor.
    void draw_marker_shadow(Framebuffer& fb, const Camera& cam,
                            const goc::core::Entity& e, bool flip) const;
    // The retail +3 kerb drop for the person-family standing anchor
    // (0 on a raised pavement quadrant, else 3; world-position based, flip
    // independent — 0x606450 reads the raw pos header).
    int kerb_drop(const goc::core::Entity& e) const;
    // Vehicle/train sprite draw via the furniture bank's type records
    // (4.3, kinds 8-13). Falls back like above.
    bool draw_vehicle(Framebuffer& fb, const Camera& cam,
                      const goc::core::Entity& e, bool flip) const;
    // One marker part: furniture type 33, details[didx].facings[0].parts[pidx]
    // — every descriptor slice, alpha 0..m-1 (the original's m-1..0 first-wins).
    // A gang's ring: the marker of its colour row in the group that starts at `first`.
    void draw_gang_marker(Framebuffer& fb, const Camera& cam, std::size_t first, int row, std::size_t pidx, int ax,
                          int ay) const;
    void draw_marker(Framebuffer& fb, const Camera& cam, std::size_t didx,
                     std::size_t pidx, int ax, int ay) const;
    bool is_selected(std::uint32_t id) const;
    // Advance-and-fetch the selection pulse for one entity: exact 0x5C8F80
    // ping-pong on status bits 12..16 (phase 1..5, transient 6) + bit 17
    // (direction). Returns the pulse PART index 0..5.
    std::size_t pulse_part(std::uint32_t id) const;
    // The map point (map px, continuous) under a screen pixel (0x7381B0).
    void screen_to_map(float screen_x, float screen_y, const Framebuffer& fb,
                       const Camera& cam, float& wx, float& wy) const;
    // The internal render-frame camera: identity for normal views; for a
    // flipped camera, the mirrored focus (see render()'s constants note).
    Camera render_cam(const Camera& cam) const;

    const goc::core::CityGrid& grid_;
    const goc::assets::TileBank& atlas_;
    const goc::assets::LocationsDat& templates_;
    const goc::assets::FurnitureBank* furniture_ = nullptr;
    const goc::assets::DamageBank* damage_ = nullptr;
    const goc::assets::PeopleBank* people_ = nullptr;
    const goc::assets::SpriteBank* shadow_ = nullptr;
    const std::uint8_t* quad_rows_ = nullptr;   // 94 per-shape quadrant masks
    const goc::core::EntityStore* entities_ = nullptr;
    mutable IdlePoses idle_;
    const std::vector<goc::core::Projectile>* projectiles_ = nullptr;
    const std::vector<goc::core::FireVisualTimer>* fire_visuals_ = nullptr;
    const std::vector<goc::core::BirdFlock>* birds_ = nullptr;
    bool cutaway_ = false;
    bool buildings_removed_ = false;   // map+0x984 == 0 (109)
    bool sprite_detail_ = true;
    // §5.5 marker state: local player's gang (rings), selected entity ids
    // (sorted; pulse), per-id pulse word (bits 12..17, view-local animation
    // state — the original stores it in the entity status dword and the DRAW
    // pass advances it, so the recode's equivalent lives in the view).
    int local_gang_ = 0;
    poi::GangRows gang_rows_ = poi::kIdentityRows;   // map+0x214
    std::vector<std::uint32_t> selection_;
    std::vector<std::uint32_t> guard_ids_;   // D[11]
    mutable std::vector<PickHit>* pick_sink_ = nullptr;
    mutable std::unordered_map<std::uint32_t, std::uint32_t> pulse_;
    mutable std::unordered_map<std::uint32_t, goc::assets::Tile> gang_markers_;   // rows 4 to 7: row << 16 | picture
    // View animation timebase (sim ticks; see set_anim_time).
    std::uint64_t anim_tick_ = 0;
    // Back-to-front paint order (ascending fc+fr), built once (grid is immutable).
    std::vector<const goc::core::Cell*> order_;
    // Diagonal slices over order_: order_ is sorted by d = fr-fc
    // then s = fc+fr, and the window cull is separable (ay depends on d
    // alone, ax = 96*s exactly), so render() walks only the slices whose
    // diagonal can intersect the window instead of all cells. The per-cell
    // float window test still runs unchanged inside the narrowed range —
    // the visited set and order are identical, just found faster.
    struct DiagSlice {
        int d = 0;                   // fine_row - fine_col
        std::uint32_t begin = 0;     // [begin, end) into order_
        std::uint32_t end = 0;
    };
    std::vector<DiagSlice> diag_;
    // Rail-band fence fine column (5*map[183]+2); INT_MAX when the map has no
    // elevated track. See the painter's-sort notes in render().
    int rail_col_ = 0;
};

}  // namespace goc::present
