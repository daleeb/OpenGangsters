// / 106-107: the person WATCH WINDOWS — retail factory TYPE 6
// (class 0x4A89E0, vtable off_77EBC8; opened by 0x752820 on the tag manager
// game+0x14E0, runtime capture), as a
// Screen for the window stack. A small chrome window FOLLOWING one
// person: title " R. McGhee" (0x4A97F0 "%c%c. %s"), the style-4 strip
// (WindowIcons fr 3, 128x24) at the client top, then the live street
// viewport (124x239 in the first slot) centred on the person.
//
// Placement (0x752820, re-read):
//  * one window per person (+0x40 id match -> refused, no raise);
//  * the first candidate client rect is (4, 47)-(128, 310) = 124x263
//    (Sprites fr 3 w = 4, fr 2 h + 26 = 47, 2*4+120, WindowIcons fr 4 h
//    140 + 2*47 + 76); the outer window adds the 8x25 chrome = 132x288
//  * the candidate slides right past every overlapping window (L = its
//    right + 1, R = its right + 121 — retail's own constants, so later
//    windows are 120 wide) and, past the screen width, drops 10 px back at
//    x 4; past the screen height the open fails;
//  * at 10 windows (or on that failure) the OLDEST window is retargeted to
//    the new person and moved to the list end.
// 107 Clear Tagged Windows (0x753150) closes every type-6 window (the
// type-7 loop is dead: no type-7 class).
// Strip (0x4A97F0 press switch; captions Tooltips 63-67, 0x4A90F0): 100
// 'd' Center centres the main view on the person (vt+0x74 at 96*cell + sub,
// mode 2 - (this[79]==0)); 101 'e' Change View toggles +332 (the
// 0x4A9F60 mini map in place of the street, see draw_mini_map);
// 102 'f' Cancel Order / 103 'g' Wait / Continue / 104 'h' Get
// out of Vehicle send entity sub-commands 14 / 15 / 16 (0x4037BA ->
// 0x487EF0) for the commanded man of 0x4A9DA0 (strip_states), each dead
// (11) while its state byte is 2, with the faces 0x4A8D10 draws for them.
// The strip is on every window; what SetTarget
// 0x4A91C0 drops for a man outside the local gang's 27..31 is the ORDER BAND
// under it (has_band). A right press on the client toggles the skills panel
// (0x4AB670) and a double click on it centres the main view (0x4A97F0).
// The band reads retail's 0x68E120 line
// (WorldQueries::order_band_text) and the title's first char is 0x4A97F0's
// marker (watch_title_mark).
// Recode reductions: the
// title sits where draw_chrome_window puts it (left of centre); the base
// window's drag / edge resize mechanics are the recode's model.
// Session-transient (never serialized — like the reader/toasts). The pure
// geometry lives in ui/watch_window.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/entity/person_class.h"
#include "game/app_assets.h"
#include "game/ui/double_click.h"
#include "game/ui/screen.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::core {
class World;
class CityGrid;
struct Entity;
}  // namespace goc::core
namespace goc::platform {
struct InputFrame;
}
namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

class WindowStack;

// The title's marker +428 (0x4A97F0): the glyph 0x8D for a class
// 0x1C..0x1F man of the local gang (+0x84 & 0x1F == game+1285) whose +0x84 has
// bit 0x40 (wanted) and not bit 0x80 (arrested), else " ".
std::string watch_title_mark(const core::World& w, const core::Entity& e);

struct WatchWin {
    // A type-6 window is its own z node (0x62CC00). `key` names the instance for the window
    // stack (never 0: key 0 is the tag list); `z` is its open / raise stamp (screen.h next_open_stamp).
    std::uint32_t key = 0;
    std::uint64_t z = 0;
    std::uint32_t ent_index1 = 0;
    float x = 0.0f, y = 0.0f;     // outer top-left (screen px)
    int cw = 124, ch = 263;       // client size (design px)
    // The base window's drag / resize state (0x7360C0 / 0x736110 / 0x7361B0 and
    // 0x7361E0 / 0x736230 / 0x7366F0). `dragging` = this[34]; `resize_code` = the press's hit
    // 1..8 (this[36] set), `edge_*` = this[30..33] (L, R, T, B) as the press left them and
    // the corner acquisition grows them; `last_x / last_y` = the previous frame's mouse
    // (design px; the move keeps the raw press point, the resize the quantised one);
    // `cursor_code` = dword_80CA10, the hit the cursor shows while the button is held.
    bool dragging = false;
    int resize_code = 0;          // 0 none; else WSS 1..8
    bool edge_l = false, edge_r = false, edge_t = false, edge_b = false;
    int last_x = 0, last_y = 0;
    int cursor_code = 0;
    present::Framebuffer wfb;     // client render target
    // ((e)): the per-window rotate flag +0x13C
    // (this[79]) — the ctor 0x706E30 zeroes it, so every window opens
    // UNFLIPPED whatever the others do; its own rotate glide arrival
    // 0x707EB0 toggles it (armed by its strip 108; the recode's style-4
    // watch strip carries no 108 slot). The street-mode draw
    // also writes it every frame from the built cells around the man
    // (0x4A9380, follow_flip) - "only the rotate" was wrong - or
    // around the car he (his leader) rides in (follow_target). The
    // render reads it per window (never a global), and the flip is not
    // persisted (0x707460 hands it to the sound re-listen only).
    bool flipped = false;
    // +332 (this[83]), the 101 Change View toggle (0x4A97F0 'e').
    // The ctor 0x4A89E0 copies byte_7C0084 (never written: 0), so every
    // window opens in the street mode. Set, the client draws the 0x4A9F60
    // mini map in place of the street (0x4A8D10).
    bool mini_map = false;
    // The base window's 400 ms colour cycle (0x7368C0, run first by the
    // update 0x4A97F0): this[54] (0 / 1 -> palette this[55] 177 / this[56]
    // 182) and the deadline this[58] as seconds left (0 at the ctor, long
    // past: the first update cycles). The mini map's marker reads it.
    int blink = 0;
    double blink_left = -1.0;
    // The skills panel +408 (0x4AB670), toggled by a right press
    // on the client (hit 9, 0x4A97F0). Retail renders it into a
    // bitmap when it opens, so its figures are the ones of that press:
    // `skills_rows` holds the label / star text pairs built then.
    bool skills = false;
    std::vector<std::pair<std::string, std::string>> skills_rows;
    // The order band as retail keeps it - four fields the window holds between
    // events (0x4A89E0 zeroes them): this[91] `band` (the bitmap), this[93] `band_h`,
    // this[94] `band_line` (a heap copy of the RAW 0x68E120 line the band was built from, with
    // any leading tab; nullopt = NULL) and the drawn text (the line less its tab). SetTarget
    // 0x4A91C0 builds / clears it, the update 0x4A97F0 rebuilds it when the line changes (class
    // 0x1B..0x1F of the local gang only), the relayout 0x4A9C20 rebuilds it while it is set;
    // nothing else clears it, so a man who leaves the gang keeps his last band.
    bool band = false;
    int band_h = 0;
    std::optional<std::string> band_line;
    std::string band_text;
};

// 106: the TAGGED CHARACTERS list - retail factory TYPE 8 (class
// 0x68C320, vtable off_780F68). 106 raises it
// when up, else opens it at (400,70) 96x96 when the local gang has members
// (gang+0x108); create 0x68DD00 auto-sizes it to its listbox (width + 3,
// height = list + one TagButtons frame + 4). Rows (mode 1, 0x68C450): one
// per living local-gang character WITH an order: name + order text; mode 0
// (0x68D330) two rows per specialist or lieutenant, one per head.
// No rows -> "No current orders." The two
// TagButtons tabs on the client foot (left fr (mode==0), right fr
// 3-(mode==0); 0x68DF50 / 0x68E010) switch mode 1 / 0 (408 / 409); a row
// press opens that character's watch window (0x68E7C0 -> 0x752820). The
// list re-populates as orders change (0x68EB00; the recode rebuilds per
// frame). The accountant and lawyer precede the lieutenants and their
// heads. Mode 1 includes each ordered head's +0x114 men. REDUCTION:
// the padding run / colour chars of the row
// format are not drawn; the title is the Tooltips caption; it shares the
// watch windows' screen slot (drawn and asked first).
struct TagList {
    bool open = false;
    bool dragging = false;
    float grab_x = 0, grab_y = 0;       // pointer offset from the outer title
    int first = 0, visible = 0;         // visible range in rows
    int mode = 1;                       // this[71]
    float x = 0.0f, y = 0.0f;           // outer top-left (screen px)
    int cw = 96, ch = 96;               // client (design px)
    std::vector<std::string> rows;      // the listbox text
    std::vector<std::uint32_t> row_ent; // ent_index1 per row (0 = none)
};

class WatchWindows final : public Screen {
public:
    static constexpr int kMaxWindows = 10;   // 0x752820: this[62] >= 10
    static constexpr int kStripH = 24;       // style 4, WindowIcons fr 3
    static constexpr int kStripFrame = 3;
    // The first slot's client rect (0x752820, the shipped art).
    static constexpr int kFirstL = 4, kFirstT = 47, kFirstR = 128,
                         kFirstB = 310;

    // `view` is the session's world view (rebuilt with every world build —
    // held by reference to its owner).
    WatchWindows(const core::World& world, const AppAssets& assets,
                 const WorldQueries& wq,
                 const std::unique_ptr<present::IsoView>& view)
        : world_(world), assets_(assets), wq_(wq), view_(view) {}

    // The TRACKED ARRAY of the world panel (0x752820 scans it, the recycle at
    // rotates its OLDEST entry to the end): creation / recycle order, NOT the z order. The
    // z order is the window stack's (one entry per window); standalone, `z` stamps order the windows.
    std::vector<WatchWin> wins;
    // 100 'd': centre the main view on the watched person.
    std::function<void(std::uint32_t)> locate;
    // 102..104 send sub-command 14 / 15 / 16 for man (entity
    // index) - the frame driver's SimCommands watch verbs.
    std::function<void(int id, std::size_t man)> strip_cmd;
    // SetTarget 0x4A91C0 (on) and the window's
    // 0x4A8C90 (off) write the man's +0x84 0x800000 - the frame driver's SimCommands
    // watch_scatter_mark / _clear (the core decides who qualifies).
    std::function<void(std::size_t man, bool on)> scatter_mark;

    // 0x4A9DA0: the strip state bytes +348 / +349 / +350 (102 / 103 / 104:
    // 0 live, 1 lit, 2 dead) and the man they command (+344; SIZE_MAX none)
    // for the watched entity `watched` (index). The man: a 28 himself, a 29
    // his +0xBC (squad_leader1), a 31 himself when he heads his crew, else
    // his +0xBC. With him of the human gang, not arrested and on a current
    // order: 102 live unless the order is ReturnToBase (0x10); 103 lit on a
    // Stand (kind 4, verbatim), else live; 104 live while he rides a car
    // (sub-goal type 10; the recode's `aboard` on a bound car).
    struct StripStates {
        std::uint8_t s102 = 2, s103 = 2, s104 = 2;
        std::size_t man = SIZE_MAX;
    };
    static StripStates strip_states(const core::World& world,
                                    std::size_t watched);

    // 0x752820: open a window following entity ent_index1 on a screen of
    // `scr_w` x `scr_h` design px at chrome scale S. False when refused
    // (already watched) or when the oldest window was retargeted.
    bool open(std::uint32_t ent_index1, int scr_w, int scr_h, int S);
    // 0x752820's slot search (pure; test-pinned): the client rect (L,T,R,B
    // design px) for a new window given the open windows' outer rects.
    // False when the slot falls past the screen height.
    struct Rect { int l, t, r, b; };
    static bool find_slot(const std::vector<Rect>& outers, int scr_w,
                          int scr_h, Rect& out);
    // The follow step's integer scroll (0x4A9380; test-pinned) for
    // person `e` in a view of vw x vh (vt+0x6C: client width, client less the strip):
    // wx = 96 * int16(col) + sub_x, wy = 96 * int16(row) + sub_y; plain sx = wx + wy -
    // vw / 2, sy = (wy - wx) / 2 - vh / 2 - 96; flipped sx = wx + wy + vw / 2, sy =
    // (wy - wx) / 2 + vh / 2 + 192 (C truncation); then sx &= ~1. Through 0x7380D0 his
    // map point lands at x vw/2 + ((X - vw/2) & 1) and 48 px below the client centre.
    static void follow_scroll(const core::Entity& e, bool flipped, int vw, int vh,
                              int& sx, int& sy);
    // The camera for that scroll: the scroll itself (Camera::set_scroll) and the float
    // focus that makes world_to_screen reproduce 0x7380D0 at every chrome scale.
    static void follow_camera(const core::Entity& e, bool flipped, int vw, int vh,
                              present::Camera& cam);
    // The window's own flip for a man at (col, row) (0x4A9380;
    // test-pinned): a built cell at col - 1 / row + 1 flips, at col + 1 /
    // row - 1 unflips (the last hit wins), distance 2 only when distance 1
    // has none, else `flipped` unchanged.
    static bool follow_flip(const core::CityGrid& grid, int col, int row,
                            bool flipped);
    // The entity whose position the follow step asks for the watched man
    // `man` (entity index; test-pinned): his own index, or the car
    // of this[86] (0x4A9DA0: a 28 himself, a 29 his +0xBC, a 31 himself when
    // his own +0xC0 head, else his +0xBC) while that man rides in it
    // (goal (10, 2), 0x4A9380). `cmd` = the gangs' command objects (the class-30 test).
    static std::size_t follow_target(const std::vector<core::Entity>& all,
                                     std::size_t man, const core::GangCommands* cmd = nullptr);
    // 0x4A9DA0's this[86] for the watched man `man` (entity index + 1;
    // 0 = none), by his CLASS byte (person_class): 28 himself, 29 his +0xBC, 31 himself when his
    // +0xC0 is himself else his +0xBC, the command (30) and the rest none. test-pinned.
    static std::uint32_t commanded_index1(const std::vector<core::Entity>& all, std::size_t man,
                                          const core::GangCommands* cmd);
    // The four gangs' command objects (World::designated_boss_index1).
    static core::GangCommands gang_commands(const core::World& world);
    // The mini map's camera (rooftop map px, 20 per cell) for the
    // follow target `at` in a view of vw x vh (the client less the strip,
    // vt+0x6C): 0x4A9380, 20 * cell + sub / 5 - view / 2 (C integer
    // division), every frame; no scroll, no clamp. test-pinned.
    static void mini_map_camera(const core::Entity& at, int vw, int vh,
                                int& cam_x, int& cam_y);
    // The 0x7368C0 colour cycle of every window (seconds).
    // Also the clock of the double-click latch (see track).
    void tick(double dt);
    // 0x4A97F0 for every window (run by tick): for a local-gang 0x1B..0x1F
    // target, 0x68E120's line is compared with the stored raw line (retail has no NULL test and
    // faults on a window that never built one; the recode builds it instead: CHOICE, a necessary
    // deviation) and the band rebuilt when they differ. The band is never cleared here.
    void update_bands();
    // 0x4AB250: build the band of window `w` (class 0x1A..0x1F gate).
    void build_band(WatchWin& w);
    // 0x4A91C0: the band after SetTarget: built for a local 0x1B..0x1F man, else cleared
    // (this[91] freed, this[93] = 0) with this[94] kept.
    void set_target_band(WatchWin& w);
    // 0x4A9C20: the layout's band rebuild (a drag / resize frame, the ctor tail).
    void relayout_band(WatchWin& w) { if (w.band) build_band(w); }

    // The order band this[91] / this[93]. SetTarget 0x4A91C0 keeps
    // it only for a 27..31 person (tag > 0x1A, <= 0x1F) of the local gang;
    // any other target gets this[93] = 0 and no band (the style-4 strip is
    // set at the open, 0x752820 -> 0x62EA80(4), and stays on every window).
    // The band (0x4AB250): 0x68E120's line less its leading tab, in the
    // tooltip font, on palette 251 at the client width and the font's
    // height, ink palette 136, centred when narrower than the client, else
    // at x 0. It is blitted at the client origin below the strip, and the
    // view moves down by its height (0x4A8D10; the view keeps its
    // size and is clipped at the client bottom).
    static bool has_band(const core::World& world, std::size_t watched);
    // The skills panel's rows (0x4AB480 / 0x4AB670): none unless
    // the man is of the local gang; a 26 / 27 has one (Intelligence), a
    // 28..31 has eleven. Each row: the label and 0x4ABAF0's star string
    // (glyph 142 a full star, 141 a half).
    static std::vector<std::pair<std::string, std::string>> skills_lines(
        const core::World& world, std::size_t watched);
    // The right press: on a window's client (hit 9) it toggles
    // +408 when the panel has rows (0x4A97F0; +420 the panel
    // width, 0 for every other man). True = a window took the press.
    // Any hit raises that window (0x7357E0, the base vt+0x2C: a
    // left or right press over a window with this[14] set - the watch ctor
    // 0x4A89E0 sets it - writes this[2]; 0x62D850 then raises it, 0x62E830).
    bool right_press(const FrameContext& fc, float x, float y);
    // The frame's right button as the
    // window manager 0x62D850 routes it. Only the top window under the pointer
    // gets this[3] (the walk's first vt+0x28 hit), and the street / Rooftop /
    // City Plan updates return before their input without it (0x709380 L591,
    // 0x754E30 L405, 0x4EC770). So a right press on a watch window is the
    // window's (right_press), and `in` loses it (right_clicked); the button
    // held from that press, while the pointer stays over a watch window, is
    // not the street's either (rmb_down and the frame's drag pan cleared). Off
    // the windows the hold is the street's again (each view's right press
    // 0x736740 runs every held frame and starts its drag where it is top).
    // True = a window took this frame's right press.
    bool route_right(const FrameContext& fc, platform::InputFrame& in);
    // Route wheel and right-button input before the street camera sees it.
    void route_pointer(const FrameContext& fc, platform::InputFrame& in, WindowStack& stack);
    // Any watch window's outer frame under (x, y) (hit code != 0).
    bool over(const FrameContext& fc, float x, float y) const;
    // The double-click latch dword_7B3B78 of this frame (0x765550,
    // set by track): a left press before the deadline the previous release
    // armed (GetDoubleClickTime).
    bool double_click() const { return dbl_latch_.pulse(); }
    // The input object's this[663] = GetDoubleClickTime() (read once at
    // WM_CREATE, 0x764A70) and this[664] = 4 * it (the lock), integer ms
    // as retail. Default 500 ms (the Windows default; QA / fixed-dt runs keep it).
    static constexpr double kDoubleClickS = 0.5;
    void set_double_click_ms(unsigned ms) {
        dbl_time_s_ = ms / 1000.0;
        dbl_lock_s_ = (4u * ms) / 1000.0;
    }
    double double_click_time_s() const { return dbl_time_s_; }
    double double_click_lock_s() const { return dbl_lock_s_; }
    // Destroy window idx.
    void close(std::size_t idx);
    // 107 (0x753150): close every watch window.
    void close_all() {
        while (!wins.empty()) close(wins.size() - 1);   // B44: each lets go of its man
    }

    TagList tags;
    // 106: raise / open the tagged-characters list (false = no members).
    bool open_tag_list(int S);
    // Rebuild the list rows + size from the world (0x68C450 / 0x68D330).
    void populate_tags();
    bool scroll_tags(const FrameContext& fc, float mx, float my, float zoom);
    // Per-frame drag/resize follow (the 0x736110/0x736230 model: x-drag
    // quantised & ~3; resize min client 96x96, max = the window).
    void track(const platform::InputFrame& in, const FrameContext& fc);

    // Draw back-to-front; windows whose person died close themselves.
    void draw(FrameContext& fc) override;
    // Front-to-back: consume any press inside a window; close box closes,
    // title starts the 4-px quantised drag, an edge band starts the resize,
    // a strip slot fires its action, a double click on the client centres
    // Any hit raises.
    bool click(FrameContext& fc, float x, float y) override;
    // One z entry per window (and key 0 for the tag list while it is open).
    bool multi_instance() const override { return true; }
    void z_instances(std::vector<ZInstance>& out) const override;
    void draw_instance(FrameContext& fc, std::uint32_t key) override;
    int hit_instance(const FrameContext& fc, std::uint32_t key, float x, float y) const override;
    bool click_instance(FrameContext& fc, std::uint32_t key, float x, float y) override;
    void on_raised(std::uint32_t key, std::uint64_t stamp) override;
    // The cursor frame 0x735F80 maps the hit to (402 -> 11, 1/4 -> 14, 2/3 -> 15, 5/6 ->
    // 12, 7/8 -> 13, 9 -> 10, 11 -> 9, 100..131 / 400 / 401 -> 8); while a move / resize is held
    // the latched code. -1 = the point misses every window.
    int hit(const FrameContext& fc, float x, float y) const override;
    int help_id_at(const FrameContext& fc, float x, float y) const override;   // GAPBOOK
    // dword_7B3B7C: a move / resize holds the input lock (no raise, press or tooltip elsewhere).
    bool locked() const {
        if (tags.open && tags.dragging) return true;
        for (const WatchWin& w : wins)
            if (w.dragging || w.resize_code != 0) return true;
        return false;
    }
    // 0x62EB10 / 0x62EB30 / 0x62EB50 (the mouse globals + the DirectInput cursor): the resize's
    // cursor warps, in design px. The frame driver maps them through the letterbox.
    std::function<void(int x, int y)> warp_cursor;
    // 0x4A90F0 on 0x735820: the window's hit code for a screen point (0 outside); the strip slots
    // 102..104 answer 11 while their state byte is 2. Test-pinned.
    int hit_code(const WatchWin& w, int S, float mx, float my) const;
    // 0x736B90 + 0x4A9C20: x &= ~3, w &= ~3 (themed borders), then the band rebuild.
    using Screen::layout;   // the Screen hook stays visible beside the window's own layout
    void layout(WatchWin& w, int S);

private:
    std::size_t index_of(std::uint32_t key) const;
    std::vector<std::size_t> front_to_back() const;   // `wins` indices, newest z first
    void clamp_to_framebuffer(const present::Framebuffer& fbr, int S);
    void draw_mini_map(present::Framebuffer& fbr, int S, WatchWin& w,
                       const core::Entity& at, const core::Entity& watched,
                       int cx0, int my0, int clip_b);
    void fit_tags(const FrameContext& fc);
    void draw_tags(FrameContext& fc);
    void move_step(WatchWin& w, int mx, int my, int sw, int sh, int S);
    void resize_step(WatchWin& w, int mx, int my, int sw, int sh, int S);
    bool click_tags(FrameContext& fc, float x, float y);
    void draw_band(present::Framebuffer& fbr, int S, const WatchWin& w, int cx0, int y0) const;
    void draw_skills(present::Framebuffer& fbr, int S, const WatchWin& w,
                     int cx0, int y0, int clip_b) const;

    // The 0x765550 double-click state (seconds on clock_).
    double clock_ = 0.0;
    int last_fb_w_ = 0, last_fb_h_ = 0;   // Item 9: bounds re-applied on a size change
    double dbl_time_s_ = kDoubleClickS;
    double dbl_lock_s_ = 4.0 * kDoubleClickS;
    DoubleClick dbl_latch_;      // dword_902C7C / 902C78 / 7B3B78 (ui/double_click.h)
    // The right button held since a press on a watch window
    // (route_right).
    bool right_held_ = false;
    std::uint32_t next_key_ = 1;   // The instance serial
    std::uint64_t tags_z_ = 0;     // the tag list's open / raise stamp

    const core::World& world_;
    const AppAssets& assets_;
    const WorldQueries& wq_;
    const std::unique_ptr<present::IsoView>& view_;
};

}  // namespace goc::game::ui
