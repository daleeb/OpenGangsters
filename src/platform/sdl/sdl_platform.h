// Window/renderer backend behind a thin interface. SDL3 concrete backend when
// GOC_HAVE_SDL3=1; otherwise a headless stub so pure layers and CI build without a
// display. Exposes just enough for the P1 city view: upload one RGBA texture and
// present a pan/zoom sub-view of it, plus per-frame input deltas.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace goc::platform {

struct WindowConfig {
    std::string title = "OpenGangsters";
    int width = 1280;
    int height = 720;
    bool resizable = true;
};

// One display mode (client-pixel size). Refresh-rate/format variants of the
// same size are collapsed by the enumeration — the windowed renderer only
// cares about sizes.
struct DisplayMode {
    int w = 0;
    int h = 0;
};

// A message with two buttons. True when the player chose `yes`; false for
// `no`, for closing the box, and when no box can be shown.
bool ask_yes_no(const std::string& title, const std::string& message,
                const std::string& yes, const std::string& no);

// The system's folder dialog (blocks until it closes). The chosen folder in
// UTF-8, or an empty string when it was cancelled or cannot be shown. Call it
// from the main thread.
std::string choose_folder();

// Window presentation modes. BorderlessFullscreen is SDL3's borderless
// fullscreen-desktop (SDL_SetWindowFullscreen with a NULL fullscreen mode):
// the window covers the desktop at the desktop resolution, no display mode
// switch. TRUE EXCLUSIVE fullscreen is deliberately not offered: it is the
// modern default to skip it — this renderer presents a window-sized
// streaming texture (present_frame) and scales on the GPU, so an exclusive
// mode switch would buy nothing (no fixed-resolution swapchain to speed up)
// while adding real costs: display re-mode on every alt-tab, black-flash
// transitions, and other-monitor disturbance. Retail ran exclusive DirectDraw
// 640x480 because 1998 blitters needed the mode; the recode's free-size
// renderer does not.
enum class WindowMode : std::uint8_t {
    Windowed,
    BorderlessFullscreen,
};

// Named non-text key events (pressed this frame, in press order; key-repeat
// events included, matching Win32 EDIT caret behaviour). Additive: append new
// enumerators as consumers need them - existing consumers switch on the values
// they know and ignore the rest (same growth pattern as the screenshot
// bool, without a new bool per key).
enum class Key : std::uint8_t {
    Left,   // caret left (menu edit fields)
    Right,  // caret right
    Home,   // caret to start of field
    End,    // caret to end of field / in-game STOP-selection
    F1,     // armed-order modes (retail DIK 0x3B-0x3E)
    F2,
    F3,
    F4,
    NumPad5,  // rotate-glide abort (retail DIK 0x4C)
    // The retail F5-F8 — the Organizer's
    // News/Graphs/City Maps/Game Options section keys (0x593080 -> 704-707)
    // and, on the street, the telegram reader per category (0x709380 ->
    // 0x482770; with Ctrl held, centre on the category's newest message).
    F6,
    F7,
    F8,
    F5,
    // The retail Organizer Ctrl+L / Ctrl+S chords (0x593080 ->
    // widgets 418 / 419: the save & load spread).
    CtrlL,
    CtrlS,
    // Ctrl+Q = widget 420 in the Organizer (0x593080): the quit
    // to the main menu with no confirm (street: still the ESC overlay).
    CtrlQ,
    // Insert forces 102 City Plan on the street / Rooftop (retail
    // byte_8FCCE2, sc 0xD2); PgUp arms the City Plan's street footprint
    // (byte_8FCCD9, sc 0xC9; Home = sc 0xC7 the rooftop one).
    Insert,
    PageUp,
    PageDown,
    Up,
    Down,
    // The edit control's 0x89 Delete
    // (0x5FAAF0 -> 0x5FB400, the character at the caret).
    Delete,
    // Lane MAN1 (user request 2026-12-01; no retail counterpart): F9 opens
    // the player's own Manual.pdf from the game folder (game/manual.h).
    // Retail binds nothing to F9. Repeats are dropped at the source.
    F9,
    // The multiplayer chat's keys (0x625FB0: F9 / F10 / F11 = one player; 0x625D70: Tab closes).
    F10,
    F11,
    F12,
    Tab,
};

// Gamepad buttons (SDL3 SDL_GamepadButton, positional names —
// South = A on an Xbox pad). Retail had no pad support; the recode's pad is
// a modern-input extension that drives the SAME action table as the keys
// (game/input_router) plus a virtual cursor, and is inert without a pad.
enum class PadButton : std::uint8_t {
    South, East, West, North, Back, Start, LeftShoulder, RightShoulder,
    DpadUp, DpadDown, DpadLeft, DpadRight, LeftStick, RightStick,
};

// Per-frame input deltas (camera control) + click events.
struct InputFrame {
    bool quit = false;      // window close (pump also returns false)
    bool escape = false;    // Esc pressed this frame (app decides: menu/quit)
    // The window was minimized this frame (retail WM_SIZE SIZE_MINIMIZED, 0x69F1E0).
    bool minimized = false;
    // Space pressed this frame: the book map's City Plan <-> Rooftop key
    // (retail ReadMe; dropped the recode Space pause — retail's
    // street Space is the street/rooftop view swap, the view).
    bool space = false;
    // QA-ONLY: no key sets this — retail opens the management
    // book only through the week-ended interstitial (0x738AA0
    // 4.1), so the recode's TAB-anytime binding is gone. The --qa-script
    // driver's `key tab` still raises it so the golden in-week leg can shoot
    // the book over a running week (tooling, not gameplay).
    bool qa_book_toggle = false;
    // A Ctrl key is held this frame (retail DIK 0x1D / 0x9D, byte_8FCC2D /
    // byte_8FCCAD — the street F5-F8 centre modifier, 0x709380).
    bool ctrl = false;
    std::vector<Key> keys;  // named key events this frame (see enum Key)
    float pan_x = 0.0f;     // world px to move the focus this frame
    float pan_y = 0.0f;
    float zoom_mul = 1.0f;  // multiplicative zoom this frame (1 = none)
    bool clicked = false;   // a left-click (press) happened this frame
    bool left_released = false;
    float release_x = 0.0f, release_y = 0.0f;  // before any later motion in this frame
    float click_x = 0.0f;   // screen px of the click
    float click_y = 0.0f;
    // Right-button PRESS this frame (armed-order/rotate disarm).
    // Fires at right-drag-pan start too — disarm-on-pan is acceptable; the
    // pan itself still rides the motion path.
    bool right_clicked = false;
    float mouse_x = 0.0f;   // current cursor position (hover states)
    float mouse_y = 0.0f;
    bool lmb_down = false;  // left button currently held (drags)
    // Right button currently held: lets the book map tell an RMB
    // drag-pan from a right-click TAP (tap = back out one targeting stage;
    // drag must NOT back out, or panning-while-armed dies).
    bool rmb_down = false;
    std::string text;       // UTF-8 text typed this frame (menu edit fields)
    // B117: the game's keys (1-8, letters, [ ] , .) by their place on an English keyboard, where this keyboard
    // types something else there: "&" for the French 1, another alphabet's letter. The original reads the place.
    std::string place_keys;
    bool backspace = false; // Backspace pressed this frame
    bool enter = false;     // Return pressed this frame (WITHOUT Alt held)
    // The HELD key state (0x5A8D40 reads the key table, not an edge: Return held = the Yes face
    // down, Return released = Yes; Esc held = No). enter_held is DIK 0x1C only (not keypad Enter) and never
    // true while Alt is held (the user-approved Alt+Enter window toggle must not latch the dialog).
    bool enter_held = false;
    // The held state of DIK 0xD0 / 0xC8 / 0xD1 / 0xC9 (the extended Down / Up / PgDn /
    // PgUp, not the keypad's): 0x5420B0 reads byte_8FCCE0 / D8 / E1 / D9 of the level array
    // byte_8FCC10[dik] on every update (0x765000 writes the buffered key bytes into it, no edge clear).
    bool key_down_held = false, key_up_held = false, key_pgdn_held = false, key_pgup_held = false;
    bool escape_held = false;
    // Alt+Enter pressed this frame (window-mode toggle; the modern standard
    // binding — free in both keymaps: retail used no Alt chords, the recode
    // uses none either). Routed EXCLUSIVELY: an Alt+Enter never also sets
    // `enter`, so edit-field confirms / reel skips can't fire off the mode
    // toggle. Key-repeat is ignored (a held chord must not strobe the mode).
    // The shell edges retail's window procedure 0x69F1E0 acts on:
    // WM_SIZE minimize / restore (0x72DD90 / 0x72D4E0), Alt+F4 (
    // the fade-and-quit), the Alt+Tab / Alt+Esc key-up guard (0x72DE40).
    bool minimized_edge = false;
    bool restored_edge = false;
    bool alt_f4 = false;
    bool alt_tab_up = false;
    bool fullscreen_toggle = false;
    // Gamepad button PRESSES this frame (repeat-free, press order),
    // routed through the action table. The positional pad inputs fold into
    // the mouse fields above instead (the virtual cursor: left stick moves
    // the OS cursor, South = left click/hold, West = right click; the right
    // stick pans like the arrows; triggers zoom like the wheel).
    std::vector<PadButton> pad;
    // The d-pad's held directions (-1/0/1): the street pans with them; the
    // presses (in `pad`) walk the focus ring (game/ui/focus_ring.h).
    int pad_dpad_x = 0;
    int pad_dpad_y = 0;
    // WASD camera keys (a recode extension, user request 2026-12-11; retail's street reads no
    // W / A / S / D, and W is the book's Armoury bookmark 741). The held keys' pan this frame,
    // scaled like pan_x (the arrows' step); the app adds it on the street only (book closed),
    // so the book's bookmarks and edit fields never move the camera. Ctrl / Alt held = none.
    float key_pan_x = 0.0f;
    float key_pan_y = 0.0f;
    // The part of pan_x / pan_y that held keys and sticks made, without the right-button drag: the
    // Rooftop View and the City Plan have a drag of their own (a recode extension; retail scrolls
    // only the street with keys, 0x708190).
    float held_pan_x = 0.0f;
    float held_pan_y = 0.0f;
};

// Opaque GPU texture handle.
struct Texture;
// Main-loop stall watchdog (stall_watchdog.h) — pump() stamps it when set.
class StallWatchdog;

// Present-path profiler (QA TOOLING, env-gated GOC_RENDER_PROF=1 —
// the [rprof] pattern extended into the present tail). The app frame
// tail reports its CPU terms here (ui = HUD/panel/book overlay draws after
// the world render; pack = fb px -> RGBA byte pack + fade transfer) and
// present_frame() adds its own texture-upload / GPU-blit / present-flip
// timings, printing one [pprof] line per ~5 s with per-frame averages and
// the streamed volume. Off (default) the cost is one bool check per call
// site — no clocks, no prints, and rendered output is byte-identical either
// way (the profiler only ever reads timestamps).
bool present_prof_enabled();

// A visible, modal error box for a fatal boot failure
// (SDL_ShowSimpleMessageBox, no parent window — it works before / without
// a window). Blocks until dismissed; the caller still exits non-zero. A
// no-op in the headless build (the stderr line is the whole report there).
void show_fatal_error(const std::string& title, const std::string& message);
void present_prof_add_ui(double seconds);       // HUD/book CPU compose
void present_prof_add_compose(double seconds);  // px->RGBA pack + fade

class Window {
public:
    explicit Window(const WindowConfig& cfg);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool valid() const { return valid_; }
    bool headless() const { return headless_; }
    int width() const;
    int height() const;

    // Pump events into `in`; returns false when the user requests close.
    bool pump(InputFrame& in);

    // 0x663EF0 polls the buffered keyboard on the sim side, per
    // tick, while the speed byte is >= 5, and 0x74E2C0 steps the clock on `]` `.`
    // (up) and `[` `,` (down). Counts the single-character text events of those
    // keys that arrived since the previous poll (an event is counted once, by its
    // timestamp). `strip` removes them from the queue so the frame's own input
    // does not step the clock a second time; left in (book open) the character still
    // reaches an edit field, as retail's raw DirectInput read leaves it.
    struct SpeedKeys { int up = 0; int down = 0; };
    SpeedKeys poll_speed_keys(bool strip);

    // Upload an RGBA8888 image (row-major w*h*4). Caller owns lifetime via destroy.
    Texture* upload_rgba(int w, int h, const std::uint8_t* rgba);
    // Move the OS cursor to window point (x,y) (the focus ring's
    // virtual-cursor jump). No-op headless.
    void warp_cursor(float x, float y);
    void destroy(Texture* t);

    // Present one frame: clear, draw the texture centred on world focus (fx,fy) at
    // `zoom`, then flip. (fx,fy) are in texture-pixel space.
    void present_city(Texture* t, float fx, float fy, float zoom,
                      std::uint8_t br, std::uint8_t bg, std::uint8_t bb);

    // Present a CPU-rendered RGBA frame (w*h*4, row-major), stretched to fill the
    // window (GPU scaling provides the zoom). Reuses an internal streaming texture.
    void present_frame(int w, int h, const std::uint8_t* rgba);

    // How a frame that is not window-sized reaches the window.
    // Linear = plain bilinear; Sharp = nearest to an integer multiple, then
    // bilinear down to the window; Nearest = the raw blocks.
    enum class PresentFilter { Nearest = 0, Sharp = 1, Linear = 2 };
    void set_present_filter(PresentFilter f) { present_filter_ = f; }
    // The frame size the app renders this page at (0,0 = window-sized).
    // pump() and warp_cursor() map pointer coordinates through the same
    // aspect fit present_frame() draws with, so the app works in frame px.
    void set_logical_size(int w, int h) {
        logical_w_ = w;
        logical_h_ = h;
    }

    // Set a custom mouse cursor from RGBA pixels (row-major w*h*4); the hotspot
    // is in cursor pixels. nullptr restores the system arrow.
    void set_cursor(int w, int h, const std::uint8_t* rgba, int hot_x, int hot_y);

    // Cursor slots: register a reusable cursor image under a small id, then
    // select per frame. Registered cursors stay alive until the Window dies
    // (re-registering an id replaces it), and select_cursor() only touches the
    // OS cursor on an actual change - per-context switching at 60 fps never
    // recreates cursors, so it cannot flicker. id -1 = the system arrow (the
    // original front-end used IDC_ARROW, 0x62E520).
    void register_cursor(int id, int w, int h, const std::uint8_t* rgba,
                         int hot_x, int hot_y);
    void select_cursor(int id);
    // Re-apply the selected slot unconditionally. The stall watchdog swaps
    // the OS cursor behind the slot machine's back (busy watch);
    // the app calls this once on resume so the change-only select repaints.
    void reassert_cursor();
    // A plain modal box (MessageBoxA, MB_OK, no icon - the ICS
    // sprite-check error 0x635857..0x635921). The stall watch is suspended
    // while the box owns the loop. No-op on the headless stub.
    void show_message_box(const std::string& title, const std::string& text);
    // Show / hide the pointer (change-only). Retail's window manager
    // draws no pointer at 8X / 10X unpaused (0x62D850 @0x62E0F3).
    void set_cursor_visible(bool visible);

    // Optional frame heartbeat: every pump() stamps the watchdog, covering
    // each interactive loop that presents frames (main loop, video playback)
    // without per-loop wiring. The pointer must outlive the Window's use.
    void set_heartbeat(StallWatchdog* wd) { heartbeat_ = wd; }

    // Minimum client size the window manager will allow on user resizes
    // (SDL_SetWindowMinimumSize). Tiny clients drove HUD panel origins
    // negative; the app also clamps, this keeps the window usable.
    void set_minimum_size(int w, int h);

    // Present vsync on/off — the retail SP_VSYNC toggle's
    // live consumer (SDL_SetRenderVSync; boot default ON). No-op headless.
    void set_vsync(bool on);


    // Display modes of the window's current display (fullscreen mode list),
    // deduped by size, sorted ascending by area. The options page filters its
    // resolution list to these. Headless: empty.
    std::vector<DisplayMode> display_modes() const;
    // Desktop (native) size of the window's current display. Headless: 0x0.
    DisplayMode desktop_mode() const;
    // Resize the client area and re-centre the window on its display (the
    // options-page resolution apply). Waits for the window system to settle
    // so width()/height() reflect the new size on return. No-op headless.
    // Callers apply sizes in WINDOWED mode only — while fullscreen the
    // client is the desktop and a resize would only touch the hidden
    // windowed geometry (the app's options row greys its cycler there).
    void set_window_size(int w, int h);

    // Current window mode. Headless: Windowed.
    WindowMode window_mode() const;
    // Switch windowed <-> borderless-fullscreen-desktop. Waits for the
    // window system to settle (so width()/height() read the new client on
    // return) and re-stamps the heartbeat — a slow window-manager
    // transition must not read as a main-loop stall (StallWatchdog).
    // Restoring to windowed returns to the pre-fullscreen client size and
    // honors the 640x480 minimum (set_minimum_size applies to the windowed
    // geometry; fullscreen legitimately ignores it). Returns false when the
    // request failed (state re-read from the window either way). Headless:
    // no-op, false.
    bool set_window_mode(WindowMode m);

private:
    bool valid_ = false;
    bool headless_ = true;
    void* window_ = nullptr;
    std::uint64_t speed_poll_mark_ = 0;   // Last counted event timestamp (ns)
    void* renderer_ = nullptr;
    void* frame_tex_ = nullptr;  // cached streaming texture for present_frame
    int frame_w_ = 0;
    int frame_h_ = 0;
    void* sharp_tex_ = nullptr;  // the integer-multiple target (Sharp filter)
    int sharp_w_ = 0;
    int sharp_h_ = 0;
    PresentFilter present_filter_ = PresentFilter::Linear;
    int logical_w_ = 0;
    int logical_h_ = 0;
    // The logical frame's rect in the window (false = no mapping).
    bool logical_fit(float& scale, float& dx, float& dy) const;
    void drop_textures();   // B125: the device was reset, the next present makes them again
    void* cursor_ = nullptr;     // active custom SDL_Cursor (set_cursor path)
    std::vector<std::pair<int, void*>> cursor_slots_;  // registered SDL_Cursors
    int cursor_slot_ = -1;       // selected slot id (-1 = system arrow)
    bool cursor_visible_ = true;  // SP1: set_cursor_visible's last state
    StallWatchdog* heartbeat_ = nullptr;   // stamped once per pump()
    // The open SDL_Gamepads (opened on GAMEPAD_ADDED, closed on
    // REMOVED; empty = no pad, every pad path inert).
    std::vector<std::pair<std::uint32_t, void*>> pads_;
    bool pad_subsystem_ = false;
    bool pad_south_held_ = false;   // the virtual cursor's left button
};

}  // namespace goc::platform
