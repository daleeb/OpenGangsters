// The front-end menu: the original page flow (§4.2/§4.3, the dispatcher
// 0x63C090 + the 18 page builders 0x635480..
// 0x639F70) moved out of app.cpp's run() onto the Screen contract —
// the page state, the per-page widget layout (the old layout_page), the
// paint pass (render_page), the input (ESC, the name edits, the slider drag,
// the click routing), the face editor's identity helpers and the briefing
// deck. Pages render in the original 640x480 space through the book's
// PageSpace ladder; widget rects are the machine-extracted originals.
// One layout per frame: layout() builds the page's item list (the owner-
// draw records the paint pass reads) and its ui::WidgetList (one entry per
// ENABLED item, same order — the interaction geometry hover / click route
// through); update() then runs the frame's input against it, and draw()
// paints that same list over the post-input state (immediate mode: a click
// shows in the labels of its own frame, in the widget faces from the next
// layout on — the earlier ordering, byte-for-byte).
// The app-level actions (resume / Continue / start / quit / the credits
// reel / the HoF rewrite / the leader's voice set) are MenuHooks the frame
// driver installs; the menu itself writes only the settings store, its own
// state and the presentation services (audio gains, vsync, the display
// modes). It never touches the World.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/spr/spr.h"
#include "data/xtx/scenario_manifest.h"
#include "game/app_context.h"
#include "game/easter_eggs.h"
#include "game/hof.h"
#include "game/menu_flow.h"
#include "game/mp/match_save.h"
#include "game/mp/match_setup.h"
#include "game/mp/online_list.h"
#include "game/ui/custom_setup.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"

namespace goc::platform {
class AudioSystem;
class Vfs;
class Window;
struct InputFrame;
}  // namespace goc::platform
namespace goc::assets {
class HeadsCatalog;
}
namespace goc::present {
struct Framebuffer;
}

namespace goc::game::mp {
class MpFront;
struct CityChoice;
struct PlayerInfo;
}  // namespace goc::game::mp

namespace goc::game {
class DisplayModes;
class MenuCatalog;
class PageTransitions;
struct MenuDumpPage;
}  // namespace goc::game

namespace goc::game::ui {

// Widget ids per page (page-local; list rows are kIdListBase + row index).
namespace menu_id {
enum : int {
    kIdNewGame = 1, kIdContinue, kIdLoadGame, kIdMultiplayer, kIdTutorial,
    kIdHallOfFame, kIdCredits, kIdQuit,
    kIdPagePrimary = 20,   // "Load Scenario"/"Load Game"/"Start Game"/"OK"
    kIdPageCancel,         // "Cancel"/"Exit"
    kIdScrollUp, kIdScrollDown,
    kIdChangeDetails, kIdGameOptions,
    kIdEditFirst, kIdEditNick, kIdEditLast,
    kIdSwatch0, kIdSwatch1, kIdSwatch2, kIdSwatch3,
    kIdEcoWeak, kIdEcoNormal, kIdEcoStrong,
    kIdOpp0, kIdOpp1, kIdOpp2, kIdOpp3,
    kIdRestoreDefaults,
    // The page-5 face editor (builder 0x636EF0): the variant
    // arrows (272/336,164 — +0x1A7C/+0x1A80) and the inert decor art.
    kIdVarPrev, kIdVarNext, kIdDecor,
    // Game Options sliders Short Game page Advanced
    // Options toggles.
    kIdSlMoney, kIdSlHoods, kIdSlBiz,
    kIdSgPower, kIdSgWealth, kIdSgTerritory,
    kIdSlSgPower, kIdSlSgWealth, kIdSlSgTerr,
    kIdTogSound, kIdTogCd, kIdTogVsync, kIdTogMmx, kIdTogMouse,
    // The retired volume slider ids (the mixer lives on
    // the in-game Volume panel; the ids stay reserved) + the R6 gender
    // toggle (Change Details, E4) + the head arrows (272/336,132 —
    // +0x1A74/78).
    kIdSlSfxVol, kIdSlCdVol, kIdTogGender, kIdHeadPrev, kIdHeadNext,
    // Hall of Fame pages: Next Best / Top Gangsters + Clear
    // with its inline are-you-sure pair.
    kIdHofNext, kIdHofClear, kIdHofYes, kIdHofNo,
    // Tutorials page 11 (K5) + briefing page 18 (K6) nav.
    kIdOverview, kIdBriefPrev, kIdBriefNext,
    // Screen Resolution cycler (Game Options p6 — the retail F7 row) +
    // the window-mode toggle sharing its row (fullscreen system).
    kIdResPrev, kIdResNext, kIdWinMode,
    // The list pages' scrollbar track (the arrows reuse
    // kIdScrollUp / kIdScrollDown).
    kIdScrollTrack, kIdFixOriginalBugs,
    // The Multiplayer page and the lobby (each Prev is followed by its Next).
    kIdEditMpAddress, kIdEditMpSession, kIdMpJoinAddress, kIdMpHost,
    kIdMpSeat0, kIdMpColour0 = kIdMpSeat0 + 4,
    kIdMpCityPrev = kIdMpColour0 + 4, kIdMpCityNext, kIdMpEcoPrev, kIdMpEcoNext,
    kIdMpAiPrev, kIdMpAiNext, kIdMpGoalPrev, kIdMpGoalNext,
    kIdMpTimePrev, kIdMpTimeNext, kIdMpFirstPrev, kIdMpFirstNext, kIdMpClockPrev, kIdMpClockNext,
    kIdEditMpMinutes, kIdEditMpChat,
    kIdMpReach, kIdMpNewCode,
    kIdEditMpPassword, kIdEditMpAsk, kIdMpSaves,
    kIdMpInternet, kIdEditSearch, kIdEditCode, kIdMpRefresh, kIdMpFindCode,
    kIdMpOnlyOpen, kIdMpOnlyMine, kIdMpNoPassword,
    kIdMpCustomChange, kIdMpCustomView, kIdMpCustomClose, kIdMpCustomMore,
    // New Custom Game. Each row's arrows and slider are kIdSetup... + the row on the page.
    kIdNewCustomGame, kIdBugFixes, kIdEditCityNumber, kIdSetupPresetPrev, kIdSetupPresetNext,
    kIdEditPresetName, kIdPresetSave, kIdPresetDelete, kIdModNew, kIdModFolder,
    kIdOwnLeader, kIdExtra,
    kIdDiscord,
    kIdSetupTab0, kIdSetupPrev0 = kIdSetupTab0 + 13, kIdSetupNext0 = kIdSetupPrev0 + 13,
    kIdSetupSlide0 = kIdSetupNext0 + 13, kIdSetupEnd = kIdSetupSlide0 + 13,
    kIdListBase = 200,     // + row index
    kIdRivalRow = 1200, kIdRivalField = 1210, kIdRivalReset = kIdRivalField + 20, kIdEliteHoods = 1240,
    kIdEggPage0 = 1000, kIdEggUse = kIdEggPage0 + 5, kIdEggReset, kIdEggTile0,   // + the tile
};
static_assert(kIdSetupEnd <= kIdListBase);
}  // namespace menu_id

// The page state. Public like the street overlays' state: the frame
// driver's session paths still read / write it (the ESC-to-menu re-entry,
// the start-failure status, the HoF scorer's identity, the soundtrack's
// SP_CD gate, the mouse-reversal pan).
struct MenuState {
    MenuPage page = MenuPage::Main;
    MenuPage after_extra = MenuPage::Main;   // where the paper of page Extra leads
    int sel = -1;        // selected list row (Scenarios/LoadGame)
    int scroll = 0;      // first visible list row
    // New Game / Change Details state (applied on Start Game). Defaults =
    // the §A.8 registry seeds (0x5949C0: Louie "Hothouse" Drake).
    std::string first = "Louie", nick = "Hothouse", last = "Drake";
    int colour = 0;      // swatch 0..3 (red/green/blue/gold)
    int economy = 1;     // 0 weak / 1 normal / 2 strong -> 80/100/120%
    int opponents = 1;   // 0 passive / 1 normal / 2 aggressive / 3 random
    int focus_id = 0;    // focused edit-field widget id (0 = none)
    // Caret (original: Win32 EDIT controls): insertion index into
    // the focused field + the blink clock (reset on click/keystroke so
    // the caret is solid while interacting, like the OS caret).
    int caret_pos = 0;
    double caret_t = 0.0;
    // The leader identity (the PlayerIdentity blob +0x9FC, refreshed
    // from the store by 0x63A550 at every portrait placement): the gender
    // (identity+0 bit0, DEFAULT_GENDER — R6/E4), the ethnic group
    // (identity+1, DEFAULT_ETHNICGROUP — E18), the GLOBAL Heads.dat head
    // id (face bits 0-5, DEFAULT_HEAD) and the four face parts
    // (DEFAULT_HAIR/EYES/NOSE/MOUTH, face bits 6-7 / 8-10 / 11 / 12-14).
    int gender = 0;                    // 0 male / 1 female
    int ethnic = 0;
    std::uint32_t head_id = 0;
    int hair = 0, eyes = 0, nose = 0, mouth = 0;
    // Per-gender head mirrors (the identity tail +0x4C male / +0x50
    // female): 0 / the distinct male-head count at the menu's
    // construction (0x647350), then the current head at every placement
    // (0x63A7F0); the gender toggle recalls the other gender's.
    std::uint32_t head_m = 0, head_f = 0;
    // Per-gender variant counters (+0xE90 male / +0xE94 female; 0..999,
    // clamped, zero at the menu's construction): fe_SaveFaceParts
    // 0x6475D0 decodes the active one into the four parts.
    int var_m = 0, var_f = 0;
    // Game Options sliders: DEFAULT_MONEY/HOODS/TERRITORY. Money is
    // stored in $ (slider pos x100); "businesses" is the UI name of the
    // DEFAULT_TERRITORY registry value (note).
    int money = 6000;      // $3000..$10000
    int hoods = 6;         // 6..10
    int businesses = 1;    // 1..10
    // Short Game page: DEFAULT_GAMETYPE (0 normal / 1 territory /
    // 2 wealth / 3 power) + the three target sliders.
    int gametype = 0;
    int sg_power = 20;         // weeks 20..100
    int sg_wealth = 100000;    // $100k..$500k (slider pos x100)
    int sg_territory = 100;    // blocks 100..500
    // Advanced Options page (I2/I3/I6): SP_SOUND / SP_CD / SP_MOUSE.
    bool opt_sound = true;
    bool opt_cd = true;
    bool opt_mouse_rev = false;
    // SP_VSYNC is LIVE — Window::set_vsync consumer
    // (retail wrote the same registry key; the recode row was inert).
    bool opt_fix_bugs = false, bk_fix_bugs = false;
    bool opt_vsync = true;
    // Hall of Fame: 0 = HoF1 podium (records 0-2), 1 = HoF2 "Top
    // Gangsters" (records 3-10); the Clear are-you-sure row.
    int hof_page = 0;
    bool hof_clear = false;
    // Briefing slideshow (page 18, K5/K6): current slide index + the
    // narration-complete latch — the retail frameTick builds the
    // Previous/Cancel/Next buttons ONLY once the slide's narration
    // voice has drained (0x63BD00 page-18 watch).
    int brief_idx = 0;
    bool brief_armed = false;
    // Live slider drag (widget id, 0 = none); a scrollbar thumb drag keeps
    // the grab point's offset from the thumb top (window px).
    int drag_id = 0;
    float drag_grab = 0.0f;
    // LMB-held state for the pressed button face (mirrors
    // the retail owner-draw ODS_SELECTED branch, 0x642E40).
    bool lmb_down = false;
    // Transient page status line drawn on the framed plate while status_t > 0.
    // Retail has no load-failure message; the plate carries only the
    // kept features: DL1's data-table banner, MAN1's F9 manual failure, and
    // the Overview "deck missing" line (a CHOICE: retail's dead screen would
    // be a soft lock).
    std::string status;
    double status_t = 0.0;
    // Page-entry snapshots for the H8/I7 Cancel-restore semantics.
    int bk_gametype = 0, bk_sg_power = 20, bk_sg_wealth = 100000,
        bk_sg_territory = 100;
    bool bk_sound = true, bk_cd = true, bk_mouse = false;
    bool bk_vsync = true;                    // (I7 Cancel)
    // SP_MMX (dword_902738 high byte; 0x648950) is a live
    // toggle on page 9 (frame 13 / 14, snapshot + Cancel + Restore Defaults
    // = 1). The Main-page badge (Menu Buttons frame 10 at 9,434) is latched
    // ONCE per process from SP_MMX and CPUID (dword_7A45C8, 0x729EF0) and does
    // not follow the toggle until the next launch.
    bool opt_mmx = true;
    bool bk_mmx = true;
    bool mmx_badge = false;
    int bk_gender = 0;                       // R6 (rides the R1 snapshot)
    // R1/R2 (E16/F14): Change Details + Game Options run the same
    // snapshot-on-enter / restore-and-re-persist-on-Cancel model (the
    // original's +0xEF4 backup blob). Game Options' snapshot includes
    // the gametype + Short Game targets — its Cancel unwinds a nested
    // Short Game OK too, like the original's whole-blob restore.
    // The Change Details snapshot is the whole identity blob (+0x9FC ->
    // +0xE98, 0x54 bytes: gender, ethnic, head, parts, colour, names and
    // the per-gender head mirrors; NOT the variant counters, which sit
    // outside it at +0xE90/+0xE94).
    std::string bk_first, bk_nick, bk_last;
    int bk_colour = 0;
    int bk_ethnic = 0;
    std::uint32_t bk_head = 0;
    int bk_hair = 0, bk_eyes = 0, bk_nose = 0, bk_mouth = 0;
    std::uint32_t bk_head_m = 0, bk_head_f = 0;
    int bk_economy = 1, bk_opponents = 1, bk_money = 6000, bk_hoods = 6,
        bk_businesses = 1;
    int bk_go_gametype = 0, bk_go_sg_power = 20, bk_go_sg_wealth = 100000,
        bk_go_sg_territory = 100;
    // Screen Resolution cycler (applies LIVE on click): the window size
    // at page entry rides the R2 blob so Cancel restores it like every
    // other options value. 0 = no snapshot (dump modes).
    int bk_res_w = 0, bk_res_h = 0;
    // Window mode at page entry (the fullscreen toggle applies LIVE
    // too); Cancel restores mode first, THEN the windowed size.
    bool bk_win_fs = false;
    std::string mp_address, mp_session;      // The Multiplayer page's fields
    std::string mp_minutes, mp_chat;         // the lobby's: the host's own planning time, a line to say
    std::string mp_password;                 // the host's, while he hosts; never in the settings
    std::string mp_ask;                      // what a joining player types into the password box
    mp::OnlineFilter mp_filter;              // The Internet Games page's
    std::string mp_code;
    // The custom game this PC hosts a match with, and its mod's name; none = a normal match.
    // Set through MenuScreen::mp_set_custom, which also puts it into an open lobby.
    std::optional<core::CustomGame> mp_custom;
    bool mp_custom_for_map = false;   // made while the lobby had a ready-made city, which has its own money and so on
    std::string mp_custom_mod;
};

// The settings summary text 0x63AC90 builds (the 1000-byte buffer): the sentence by
// gametype (0x7B5B58 / 0x7B5B84 / 0x7B5BE8 / 0x7B5C50), then "\n\nScreen Resolution=%s\n"
// (0x7B5CD8), "Economy=%s\n" (0x7B5D08) and "Opponents=%s" (0x7B5D38; no trailing newline).
// Economy: 0 Weak / 1 Normal / else Strong; opponents: 0..2 / else Random (retail's else-arms).
// An unknown gametype writes no sentence (retail leaves the buffer unwritten; unreachable).
std::string settings_summary_text(const MenuState& ms, int res_w, int res_h);
// The stock STATIC SS_LEFT painter 0x6427B0 -> CallWindowProc (word wrap at the control
// width, '\n' = a line break, an empty paragraph = a blank line). `measure` = text width in px.
std::vector<std::string> wrap_static_lines(
    const std::function<int(const std::string&)>& measure, const std::string& text,
    int width_px);

// One menu widget (the owner-draw record of the paint pass): its rect in
// WINDOW px + what the original control looked like. The interaction
// geometry for the same item is its ui::Widget in the screen's WidgetList.
struct MenuWidget {
    int id = 0;              // page-local widget id (menu_id)
    WidgetRect rect;         // window px
    std::string label;
    bool enabled = true;
    int face_n = 9;          // Menu Buttons.spr normal face (0/9/1 by size)
    int face_d = 12;         // disabled face (15/12/11 by size)
    bool text_row = false;   // list row: text on the page art, no face
    bool edit = false;       // text-entry field (sunken box + caret)
    bool swatch = false;     // colour swatch (b/g colour in `tint`)
    // A text row's columns, each from its canvas x; "" = a padlock. Without any: the label.
    std::vector<std::pair<int, std::string>> cells;
    bool selected = false;   // pressed-state latch (toggles/swatches)
    assets::Rgba tint{0, 0, 0, 0};   // swatch colour
    const std::string* edit_text = nullptr;  // edit: backing string
    int art_frame = -1;      // art hotspot: Menu Buttons.spr frame
    // A windowless ART widget (0x645FF0, type 10): drawn, never routed —
    // the page-5 decor frames 8/7 and the gang-flag pair.
    bool decor = false;
    // The art frame's bank: 0 = Menu Buttons.spr, 1 = Flags.spr (the
    // gang-flag pair, 0x63A950).
    int art_bank = 0;
    // Slider (Q8, the SB_CTL scrollbar port): logical range + position;
    // a read-only value box is drawn separately by the page.
    bool slider = false;
    int s_min = 0, s_max = 1, s_pos = 0;
    // A list page's vertical scrollbar part — -1 the up arrow,
    // +1 the down arrow, 2 the track (s_max = the last top row, s_pos =
    // the top row, s_page = the visible rows: the proportional thumb).
    int scroll_part = 0;
    int s_page = 1;
    const assets::Sprite* picture = nullptr;   // The control is this picture, framed when `selected`
    bool discord = false;    // the link to the Discord server (discord_link.h)
    int widget = -1;         // index of its ui::Widget (-1 = disabled)
};

// The app-level actions the menu triggers (installed by the frame driver
// once the session machinery exists; an empty hook is skipped). The
// at-black hooks run INSIDE the deferred page swap, where the inline code
// ran inside its fade_transition.
struct MenuHooks {
    // The Continue chain (the slot-12 file only; the failure status on the
    // page): at black.
    std::function<void()> continue_cold;
    // start_scene(pick): at black.
    std::function<void(const std::string& pick)> start;
    // The same with the New Custom Game page's settings.
    std::function<void(const std::string& pick, std::shared_ptr<const core::CustomGame> custom)> start_custom;
    // Show a folder in the system's file manager; false = it did not open. Not set: the button is off.
    std::function<bool(const std::filesystem::path& folder)> open_folder;
    // Shows a web page in the player's browser; false = none opened. Not set (scripted runs): the link does nothing.
    std::function<bool(const std::string& url)> open_page;
    // Quit-confirm Yes: at black (the loop exits there).
    std::function<void()> quit;
    // The paper of page Extra.
    std::function<void(present::Framebuffer& fb, Secret what)> draw_extra;
    // The credits reel: at black; false = the reel is missing.
    std::function<bool(const std::string& rel)> play_video;
    // HoF Clear Yes: rewrite the DefaultHST seeds + reload the records
    // (0x646FA0); false = refused (the invalid cue plays).
    std::function<bool()> hof_clear;

    // The retail ICS sprite-check MessageBoxA (MB_OK, no icon).
    std::function<void(const std::string& title, const std::string& text)>
        message_box;
};

// (0x635480 @0x635857-@0x635927): the main-page build checks the
// byte sizes of the 640 and 800 Interface\LieutenantsRightScreen.spr
// (0x5D394 / 0x8FF1A) and raises "ICS Update Error" on a mismatch. Returns the
// box text when either file has the wrong size, else empty. A missing file
// is retail's crash (fopen NULL -> __fileno faults): not ported, the file is
// skipped (the asset loader already logs it) - the one divergence.
inline constexpr std::uintmax_t kIcsSize640 = 0x5D394;   // 381,844
inline constexpr std::uintmax_t kIcsSize800 = 0x8FF1A;   // 589,594
std::string ics_sprite_problem(const platform::Vfs& vfs);
// CPUID.1:EDX bit 23 (0x7688E0): true on every x86 / x86-64 host.
bool host_has_mmx();
// The page-18 nav gate (0x63BD00): the buttons are built only when the
// narration handle exists and has stopped.
constexpr bool brief_gate(bool voice_live, bool playing) { return voice_live && !playing; }

// The four gang colours of the menu's swatches.
assets::Rgba gang_swatch(int colour);

class MenuScreen final : public Screen {
public:
    enum class EggPage : std::uint8_t { Leaders, Historical, Hoods, Files, Secrets };
    // The help under the open Easter Eggs page; `may_lead`: the picked one can be the player's leader.
    static const char* eggs_help(EggPage page, bool may_lead, bool reset_asked);
    ~MenuScreen() override;
    // `hof` / `hof_highlight` = the Hall of Fame records + the newest
    // personal row (read live; the session's scorer owns them);
    MenuScreen(const AppContext& app, MenuCatalog& catalog,
               PageTransitions& transitions, DisplayModes& display,
               platform::AudioSystem& audio, UiCues& cues,
               const std::vector<HofRecord>& hof, const int& hof_highlight);

    MenuState state;
    MenuHooks hooks;

    // The window the options page drives (vsync, the resolution cycler,
    // the window-mode toggle): attached once it exists — the headless
    // dumps lay out and draw without one.
    void attach_window(platform::Window& window) { window_ = &window; }
    // Without it the Multiplayer button stays grey.
    void attach_multiplayer(mp::MpFront& front) { mp_ = &front; }
    // What the host plays; a game with nothing changed is a normal match. false = too large or
    // damaged for a match, and the lobby keeps what it had.
    bool mp_set_custom(std::optional<core::CustomGame> game, const std::string& mod_name = {});

    // The ICS sprite check of the page-1 build (0x635480); runs on
    // every Main entry and once at boot (the app calls it after the hooks).
    void ics_check();

    // Per-frame timers (the status plate, the caret blink) + the page-18
    // narration watch (Menu_frameTick 0x63BD00: the nav buttons build the
    // frame the slide's voice finishes draining).
    void tick(double dt);
    // The OS double-click time / rectangle the list rows test a second press against (tests).
    void set_double_click(unsigned ms, int cx, int cy) { dbl_ms_ = ms; dbl_cx_ = cx; dbl_cy_ = cy; }
    // The frame's widget list (one per frame, after tick()).
    void layout(const FrameContext& fc) override;
    // The frame's input against this frame's layout: ESC (the parent-page
    // table), the focused name edit, the live slider drag, the click.
    void update(FrameContext& fc, const platform::InputFrame& in);
    // The hover pass: refresh the widgets' hover flags for the pointer.
    // The front end shows the OS arrow everywhere (0x62E520 IDC_ARROW —
    // the frame driver's menu cursor), so no cursor slot: -1.
    int hit(const FrameContext& fc, float x, float y) const override;
    // Route a press: the first enabled widget under it runs (the click
    // cue); a press on nothing drops the edit focus. true = a widget took
    // it.
    bool click(FrameContext& fc, float x, float y) override;
    // Paint the page (this frame's layout over the live state).
    void draw(FrameContext& fc) override;

    // The current page's owner-draw items (this frame's layout).
    const std::vector<MenuWidget>& items() const { return items_; }

    // A push-button face's label scale on this frame's layout: the page
    // text scale shrunk to fit the face (face_label_scale), except the
    // Opponents row, whose four toggles share their smallest fit.
    float face_label_scale(const MenuWidget& w) const;
    float label_scale(const MenuWidget& w) const;

    // The headless --dump-menu arm: the page / selection / HoF page /
    // quit-confirm / briefing slide a token names (game/app_dumps).
    void apply_dump_page(const MenuDumpPage& dp);

    // The identity's face bits (+0x0C: head 0-5, hair 6-7, eyes 8-10, nose
    // 11, mouth 12-14, |0x8000 — the 0x63A550 packing); the HoF scorer
    // copies them into its record.
    std::uint32_t face_bits() const;
    // The leader portrait (recomposed when the identity changes); nullptr
    // without a heads catalog.
    const assets::Sprite* leader_portrait();
    // Is "Fix original bugs" on for the game this page starts?
    bool fixes_on() const;

    // The retail page-5 head cycler (0x63C090 widgets +0x1A74 ◄ / +0x1A78
    // ►, dir -1 / +1): male heads walk 0..24 skipping {2,5,8,11,13,14,17,
    // 20,22,23} (◄ from 0 wraps to 24, ► from 24 to 0); female heads walk
    // [male_count..50] with the asymmetric wrap (◄ below male_count -> 49,
    // ► past 50 -> male_count).
    static std::uint32_t cycle_head(std::uint32_t head, bool female,
                                    std::uint32_t male_count, int dir);
    // The name EDIT fields' WM_CHAR filter (subclass 0x642230
    // case 0x102: strchr(allow, ch) or backspace) over the allow strings
    // 0x636EF0 passes 0x406AAA: the first name (272,228) unk_7B464C =
    // A-Z a-z + 0xC0-0xFF; the nickname (272,270) unk_7B46C4 and the
    // surname (272,312) unk_7B473C add the space. Every field is limited to
    // 13 chars (0x406AAA arg 5 = 0xD). c is the ANSI (Latin-1) byte.
    static constexpr std::size_t kNameMax = 13;
    static bool name_char_allowed(int field_id, unsigned char c);
    // Characters an edit field takes: 13, more for the Multiplayer page's address and session name.
    static std::size_t field_max(int field_id);
    // fe_SaveFaceParts 0x6475D0: a variant counter -> the four parts
    // through the +0xAA8 byte table (counter & 0xFF — counters 256..999
    // alias, E8) and the head's mixed radices (hair = c % H, c /= H; eyes
    // = c % E, c /= E; nose = c % N, c /= N; mouth = c % M).
    struct FaceParts {
        int hair = 0, eyes = 0, nose = 0, mouth = 0;
    };
    static FaceParts decode_variant(int counter, std::uint32_t H,
                                    std::uint32_t E, std::uint32_t N,
                                    std::uint32_t M);
    // E10 / E18 — the 0x63A550 read-miss branch: a store without
    // DEFAULT_GENDER (never seeded by the installer's 0x5949C0, which
    // writes the whole group zeroed) gets a rolled first-run identity,
    // written back: gender 0, ethnic rand()%14, head rand() % that group's
    // male count (literal: the index IS the stored head id), then hair /
    // eyes / nose / mouth rand() % the head's counts. `seed` = the CRT
    // stream's srand (retail srand(GetTickCount()), 0x7215B0). false =
    // nothing rolled (the key exists, or no heads catalog).
    static bool roll_first_run_identity(Settings& settings,
                                        const assets::HeadsCatalog* heads,
                                        std::uint32_t seed);

    // A failed load / continue lands on the rebuilt main page (0x72AC00 -> 0x634B20 case 4 -> 0x635480).
    void return_to_main() { to_page_now(MenuPage::Main); }

    static constexpr int kSetupRows = 13;    // rows of settings on the New Custom Game page
    const CustomSetup& setup() const { return setup_; }
    const std::string& setup_note() const { return setup_note_; }
    std::string preset_folder = "presets";   // the player's own ones, beside the saves
    std::string mod_folder = "mods";         // A folder each

private:
    // Page navigation preserving the leader-name/options state.
    void to_page_now(MenuPage p);
    // Every frontend page swap is a retail transition — the page
    // builders fade the CURRENT palette out at step 10 (the 18-builder
    // family 0x635960..0x639F70 via the 0x63C090 dispatcher), rebuild at
    // black, and the next frame tick fades the new page in at step 5
    // (0x63BD00 +0x11CC arm).
    void to_page(MenuPage p);
    std::optional<MenuPage> parent_page() const;
    void cancel_restore();
    void slider_apply(const MenuWidget& w, float mx);
    void slider_persist(int id);
    // The list scrollbar's proportional thumb (window px) inside
    // its track, and the thumb drag (SB_THUMBTRACK) to window y `my`.
    WidgetRect scroll_thumb(const MenuWidget& track) const;
    void scroll_drag(const MenuWidget& track, float my);
    // A press on a scrollbar's arrow, track or thumb; `visible` rows, `max_top` = the last top row.
    void scroll_press(const MenuWidget& w, int visible, int max_top);
    void activate(const MenuWidget& w, float click_x);
    // The retail identity plumbing: 0x63A550 (re-read the identity
    // from the store), 0x63A7F0 (place the portrait: the re-read + the
    // current gender's head mirror), 0x6475D0 (the active variant counter
    // -> the parts, written to the store) and 0x63A950's DEFAULT_COLOUR
    // read (every page build re-reads the colour from the store).
    void refresh_identity();
    void place_portrait();
    void save_face_parts();
    void refresh_colour();
    int& variant_counter() { return state.gender != 0 ? state.var_f : state.var_m; }
    void load_brief_deck();
    void brief_show_page(int idx);
    void apply_resolution(int w, int h);
    void apply_window_mode(bool fs);

    // (menu_mp_pages.cpp).
    void mp_tick();
    void mp_say(const std::string& text, double seconds);
    MenuWidget& mp_add(int id, int x, int y, int w, int h, const std::string& label, bool enabled);
    void layout_multiplayer();
    void layout_lobby();
    void layout_online();
    bool activate_online(const MenuWidget& w);
    void draw_online(present::Framebuffer& fb);
    const mp::OnlineGame* online_picked() const;
    void mp_join(const std::string& address);
    bool activate_mp(const MenuWidget& w);   // false = not one of these pages' controls
    void draw_mp(present::Framebuffer& fb);
    const std::vector<mp::CityChoice>& mp_cities();
    mp::PlayerInfo mp_me() const;
    mp::MatchRules mp_first_rules();
    core::CustomRules mp_own_choices() const;   // the lobby's, as settings: what the page for a match starts from
    // The lobby's list of the changed settings, in place of the lobby while it is open.
    void layout_custom_view();
    void draw_custom_view(present::Framebuffer& fb);
    int mp_custom_pages() const;
    bool mp_custom_view_ = false;
    int mp_custom_page_ = 0;
    mp::MpFront* mp_ = nullptr;
    std::vector<mp::CityChoice> mp_cities_;
    std::uint64_t mp_picked_ = 0;            // the chosen game's id: the list moves under it
    bool mp_own_time_ = false;               // the host types the planning time
    std::vector<std::string> mp_talk_;       // the lobby's last chat lines
    void mp_lobby_typing(const platform::InputFrame& in);
    bool mp_minutes_good() const;
    void layout_saves();
    bool activate_saves(const MenuWidget& w);
    void draw_saves(present::Framebuffer& fb);
    std::vector<mp::SavedMatch> mp_saved_;   // read when the Multiplayer page opens
    MenuPage mp_was_page_{};
    void layout_password_box();
    void draw_password_box(present::Framebuffer& fb);
    void close_password_box();
    void mp_join_with_password();
    std::string mp_password_try_;
    bool online_code_asked_ = false;         // Join by Code goes on once the lobby knows the game
    bool mp_asking_ = false;
    std::string mp_ask_text_, mp_ask_address_;   // what the host said, and where to try again
    std::string mp_password_set_;            // the host's password as the game has it
    std::string online_picked_;              // the same on the Internet Games page
    std::vector<std::size_t> online_view_;   // the games its search and filters leave

    // (menu_custom_pages.cpp).
    struct BugLine {
        enum class Kind : std::uint8_t { blank, title, was, now };
        std::string text;
        Kind kind = Kind::blank;
    };
    void open_setup();
    void first_setup();                         // what the page lists, and the settings of the last time
    // The page for the host of a match, from the lobby and back to it.
    void open_lobby_setup();
    void close_lobby_setup();
    void read_mods();                        // again: files change while the game runs
    int setup_visible() const;               // rows of the open tab that fit
    void layout_custom();
    void draw_custom(present::Framebuffer& fb);
    void turn_setup_row(int row, int at);
    void save_preset();                      // under the name typed
    void layout_bug_fixes();
    void draw_bug_fixes(present::Framebuffer& fb);
    const std::vector<BugLine>& bug_lines();
    void add_scroll_bar(int x, int y, int w, int h, int last_top, int visible);
    void custom_input(const platform::InputFrame& in);
    bool activate_custom(const MenuWidget& w);   // false = not one of these pages' controls
    int setup_rows_top() const;              // the first row's place, lower where the tab has pages
    // The tab Easter Eggs (menu_egg_pages.cpp).
    void read_eggs();                        // what was found, and no more than that in the settings
    void layout_eggs();
    void draw_eggs(present::Framebuffer& fb);
    void draw_egg_tip(present::Framebuffer& fb);      // over everything else on the page
    bool activate_eggs(const MenuWidget& w);          // false = not one of the tab's controls
    core::CharacterId egg_character(int tile) const;  // on the open page
    bool egg_known(core::CharacterId who) const;
    const assets::Sprite& character_picture(core::CharacterId who, bool leads);
    std::string character_name(core::CharacterId who) const;
    Discoveries eggs_;
    EggPage egg_page_ = EggPage::Leaders;
    int egg_picked_ = 0;                     // the tile, or the line of the last page
    bool egg_reset_asked_ = false;
    assets::Sprite egg_paper_;
    std::map<int, assets::Sprite> character_pictures_;
    CustomSetup setup_;
    std::optional<CustomSetup> setup_own_;   // the page as it was, while it shows a match's settings
    int setup_tab_ = 0;
    int rival_slot_ = 1, rival_partner_ = 0;
    void change_rival(int field, int by);
    int setup_touched_ = 0;                  // the row turned last: the help line's, with no row under the pointer
    float setup_mouse_x_ = -1.0f, setup_mouse_y_ = -1.0f;
    bool preset_naming_ = false;             // Save As was pressed: a name is being typed
    bool preset_asked_ = false;              // Delete was pressed once
    std::string preset_name_, setup_note_;   // the name; what the last press says in the help line's place
    std::vector<SetupRow> setup_rows_;       // the open tab's, as laid out
    std::vector<BugLine> bug_lines_;
    MenuPage bug_back_ = MenuPage::AdvancedOptions;   // where the list was opened
    MenuPage details_back_ = MenuPage::NewGame;       // where Change Details was

    const AppContext& app_;
    MenuCatalog& catalog_;
    PageTransitions& transitions_;
    DisplayModes& display_;
    platform::AudioSystem& audio_;
    UiCues& cues_;
    const std::vector<HofRecord>& hof_;
    const int& hof_highlight_;
    platform::Window* window_ = nullptr;

    std::vector<MenuWidget> items_;
    // The routed press's x (the slider thumb jump / the caret placement
    // read it; the widget actions take no arguments) + the frame size the
    // layout was built for (the caret placement's text scale).
    float click_x_ = 0.0f, click_y_ = 0.0f;
    // (LBN_DBLCLK, 0x63C090): the list's last press, for the OS listbox's
    // double-click test (time + rectangle). The clock runs on tick(); a page build is a new
    // listbox window, so to_page_now resets the press.
    double clock_ = 0.0;
    struct ListPress {
        bool valid = false;
        double t = 0.0;
        float x = 0.0f, y = 0.0f;
        int row = -1;
    } list_press_;
    unsigned dbl_ms_ = 500;            // GetDoubleClickTime() (0x764AF7), read once
    int dbl_cx_ = 4, dbl_cy_ = 4;      // SM_CXDOUBLECLK / SM_CYDOUBLECLK
    // The client size (a big window renders the menu at a logical size).
    int res_w(int fb) const;
    int res_h(int fb) const;
    int fb_w_ = 0, fb_h_ = 0;
    // The distinct male-head count over the 14 ethnic groups (0x647350's
    // +0xAA0 — the female cycler's lower bound; 33 on the stock data).
    std::uint32_t male_count_ = 0;
    std::uint64_t portrait_key_ = ~0ull;
    assets::Sprite portrait_img_;
    // Briefing deck (page 18): Tutorials/Tutorial1.xtx {BMP, WAV} pairs;
    // slides load lazily, one cached at a time.
    std::optional<data::TutorialPageList> brief_deck_;
    std::optional<assets::Bmp8> brief_slide_bmp_;
    int brief_slide_idx_ = -1;
    // The narration handle is live (0x7301E0 wrote it, +0x11E8 != -1).
    bool brief_voice_live_ = false;
};

}  // namespace goc::game::ui
