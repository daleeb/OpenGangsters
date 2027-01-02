// The ROOFTOP VIEW window (retail factory type 1, class
// 0x7534F0; -§9.3). The views
// are mutually exclusive full-screen windows: the Street view's 103 (and
// Space, 0x709380) replaces the street by a Rooftop centred on the
// street camera's world point (0x707B80 -> vt+0x74 0x754180 mode 1,
// the 2-s flash of the street footprint); on the Rooftop, Space (0x754E30)
// and a 104-armed footprint click (0x753FD0) replace it by a
// Street view centred on the view centre / the footprint centre.
//
// The window owns the type-1 object's state (camera this[70]/[71], filter
// word +0x200, footprint this[74..78]/[86]/[87], flash this[80..85], the
// 0x800 plane phase +484) and draws the map below the strip through
// present::RooftopView at the HUD scale S (design px x S). Recode
// reductions:
//  * the window frame (8x25 border + title bar) is drawn by WorldStripWindow::draw
//    for every style (0x736FA0; only the street sets a title); the strip sits at
//    (4,21) and the map starts at y 45 (kOriginX / kOriginY below);
//  * the drag-pan rides the recode's map-drag button (RMB, as the street)
//    with retail's sign (0x753C80: cam += mouse - anchor);
//  * the picker modes (+528) are not ported;
//  * the view centre for Space is the map rect's centre.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "game/app_assets.h"
#include "game/ui/map_drag.h"
#include "game/ui/legend_windows.h"
#include "present/views/iso_view.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui {

// 0x756FA0, the Rooftop's vt+24 (the cursor for a hit) over the window base
// 0x735F80 (`base`): the book's pending verb (this[133] = +0x214, set by 0x754E30 from
// dword_80C9E0 and the type-13 window's +272) -> 9 (deny); the street-footprint tool armed
// (this[74] = +0x128) over the client (hit 9) -> -1 (0x62D850 draws no pointer); else `base`.
inline int rooftop_cursor_0x756FA0(bool book_busy, bool footprint_armed, int hit, int base) {
    if (book_busy) return 9;
    if (footprint_armed && hit == 9) return -1;
    return base;
}

class RooftopWindow {
public:
    static constexpr int kStripH = 24;   // the style-2 strip (WindowIcons fr 1)
    // The window's frame (ctor 0x7534F0, as the street's): the strip
    // starts at (4,21), cw = screen - 8 and ch = screen - 25 with the strip in.
    static constexpr int kOriginX = 4, kOriginY = 21;
    static constexpr int kFrameW = 8, kFrameH = 25;

    // Mouse Reversal (dword_902C54, SP_MOUSE) flips the drag's vertical axis; the cursor
    // warp (design px) is the platform's (0x4090CF -> 0x765940).
    bool mouse_rev = false;
    std::function<void(int x, int y)> warp_cursor;
    bool drag_active() const { return drag_.active; }

    explicit RooftopWindow(const AppAssets& assets)
        : legends(assets), assets_(assets) {}

    bool active() const { return active_; }
    std::uint32_t layers = 0;   // +0x200 (the 108-117 filter word)
    present::poi::GangRows gang_rows = present::poi::kIdentityRows;   // map+0x214
    const std::vector<core::GangDef>* gangs = nullptr;   // The gang commands
    core::CivicMoods civic;
    // The playing game's business table (a mod may bring its own); null draws with the player's.
    const data::EconomicsTable* econ = nullptr;

    // Open centred on a world point (96 px per cell). `flash` = 0x754180
    // modes 1/2 (the street footprint flash, 2 s).
    void open(const core::CityGrid& grid, int world_x, int world_y, int fbw,
              int fbh, int S, bool flash);
    // The view's legend windows go with it; a new view opens them anew (0x707B80).
    void close() { active_ = false; fp_armed_ = false; fp_x0_ = -1; plate_on_ = plate_hold_ = false; legends.close_all(); }
    // The world point at the map's centre (Space -> the Street view).
    void centre_world(int fbw, int fbh, int S, int& wx, int& wy) const;
    // The sound listener's world point (0x754E30): the view centre
    // (vt+108 size >> 1) at speed byte +0x16D8 >= 5 (`fast`) or while the drag runs (this[35]),
    // else the client-relative pointer below the strip (0x407EEB -> 0x738280); plus the camera
    // this[70] / this[71], times 96 / 20 (C division).
    void listener_world(float mx, float my, int fbw, int fbh, int S, bool fast, int& wx,
                        int& wy) const;

    // 104: toggle the street-footprint tool (0x753DD0).
    void toggle_footprint() { fp_armed_ = !fp_armed_; if (!fp_armed_) fp_x0_ = -1; }
    bool footprint_armed() const { return fp_armed_; }

    // Per frame: the drag-pan, the footprint follow (0x754E30),
    // the clamp, the flash timer and the 0x800 plane phase.
    void tick(const core::CityGrid& grid, double dt, float mx, float my,
              bool rmb, int fbw, int fbh, int S);
    // The held arrow keys / WASD / stick (a recode extension: retail pans this view with the right
    // button only): window px, before tick(), which clamps. Not while the drag runs.
    void scroll(float dx, float dy, int S);
    // A client press at screen (x,y): with the footprint armed this is
    // 0x753FD0 — true + the world point the Street view opens on.
    bool click(float x, float y, int S, int& wx, int& wy);

    // B04: 0x754E30 -> 0x754420, every frame the left button is held on the client: the name
    // plate of the lot under the pointer (`name`, 0x754570) for 4 s. True with (fc, fr) = its business
    // window is asked for: a press on the plate, or the double click on the lot of the last plate.
    // `fresh` = the button went down on the client this frame; `name` = "" for a cell that gets no plate.
    using PlateName = std::function<std::string(int fc, int fr)>;
    bool plate_input(const core::CityGrid& grid, float x, float y, int S, bool down, bool fresh, bool dbl,
                     const PlateName& name, int& fc, int& fr);
    const std::string& plate() const { static const std::string none; return plate_on_ ? plate_ : none; }

    void draw(present::Framebuffer& fb, int S, const core::CityGrid& grid,
              const std::vector<core::Entity>* entities, int local_gang,
              bool mobiles = true) const;

    // The 109 / 110 / 114 legend windows + the mask-8 grid the street
    // screen resolves for the picked lieutenant.
    LegendWindows legends;
    const std::vector<std::uint8_t>* lt_blocks = nullptr;

    // Pure conversions (test-pinned): the recode's street camera focus
    // (the view-world point) <-> a world (map px) point, through
    // IsoView::map_to_view / view_to_map.
    static void focus_to_world(float fx, float fy, int& wx, int& wy);
    static void world_to_focus(int wx, int wy, float& fx, float& fy);

    int cam_x() const { return cam_x_; }
    int cam_y() const { return cam_y_; }

private:
    void clamp(const core::CityGrid& grid, int cw, int ch);

    const AppAssets& assets_;
    bool active_ = false;
    int cam_x_ = 0, cam_y_ = 0;
    bool fp_armed_ = false;
    int fp_x0_ = -1, fp_y0_ = 0;          // footprint rect origin (map px)
    bool flash_ = false;
    double flash_t_ = 0.0;
    int fl_x0_ = 0, fl_y0_ = 0, fl_x1_ = 0, fl_y1_ = 0;
    int phase_ = 0;
    double phase_t_ = 0.0;
    // The base window's 400 ms colour cycle (0x7368C0, run first by
    // the update 0x754E30): this[54] 0 / 1 -> palette 177 / 182, the deadline
    // this[58] as seconds left (0 at the ctor 0x736DA0, so the first update
    // steps it). The flash rect reads it.
    int blink_ = 0;
    double blink_left_ = -1.0;
    bool dragging_ = false;
    MapDrag drag_;
    int last_cw_ = 0, last_ch_ = 0;
    // this[88..99]: the plate (map px), its lot, the 4 s, the press edge; dword_902C6C the last plate's lot.
    std::string plate_;
    int pl_x_ = 0, pl_y_ = 0, pl_w_ = 0, pl_h_ = 0, pl_fc_ = 0, pl_fr_ = 0;
    int last_fc_ = -1, last_fr_ = -1;
    double plate_left_ = 0.0;
    bool plate_on_ = false, plate_hold_ = false, plate_edge_ = true;
    mutable present::Framebuffer scratch_;
};

}  // namespace goc::game::ui
