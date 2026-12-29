// The business info popup (factory case 10),
// moved out of app.cpp's run() as a Screen for the window stack:
// its layout, draw, hover captions, cursor slots, click routing (the strip,
// the triplet, the wage page and the confirm page) and the commands
// it issues — every world write goes through SimCommands.
//
// One floating window skinned with the original chrome, laid out to the
// original geometry (§8.3/§8.7): title = entity name; icon strip style 7
// (WindowIcons fr 6, four 24px action slots 'd'/'e'/'f'/'g' = widgets
// 100-103) across the client top; photo 64x64 at the content origin below
// it; the 26x25 BuildingWindow button triplet (408 sack / 409 Return to Base / 410
// rate) at client (70,49)/(96,49)/(122,49); text rows under the photo; one
// dedicated status-line slot at the panel foot. The client height follows
// the content like the original's measure-and-resize commit (0x6B57C0) —
// no two strings ever share a row. The popup's target is the frame's
// street selection (FrameContext::sel).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/world_queries.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"

namespace goc::core {
struct Cell;
}
namespace goc::assets {
struct Sprite;
}
namespace goc::platform {
struct InputFrame;
}
namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

inline constexpr int kBizW = 224, kBizH = 148;   // client w / min client h
inline constexpr int kBizStripH = 24;     // icon-strip band (§4 style 7)
inline constexpr int kBizBtnY = 49;       // triplet y below the strip
inline constexpr int kBizClusterH = 44;   // mode-4 rate cluster height
inline constexpr int kBizConfirmH = 60;   // modes 2/3/5 confirm cluster
inline constexpr int kBizConfirmClientH = 148;   // GAPBOOK: 0x6B1840's 0x405FCE(w, 148)

struct BizPopup {
    float x = -1.0f, y = -1.0f;   // outer top-left; -1 = unplaced
    bool dragging = false;
    float drag_dx = 0.0f, drag_dy = 0.0f;
    // Modes 2/3/5 = the retail CONFIRM pages (0x6B0CF0: 102 'f' ->
    // mode 2 "Do you really want to shut down this business?", 103 'g' ->
    // mode 3 "...sell for $N?", 408 -> mode 5 sack; 411/412 = Yes/No).
    // While a confirm is up the other widgets wait. Mode 4 = the
    // SET-MANAGER-WAGE page (1: retail widget 410 opens a
    // $1..999 spinner whose commit writes the OCCUPIER person's wage,
    // person+0x7E, via Order_SetManagerWage 0x686220 -> Person_SetWagePaid
    // 0x4633B0 - NOT a protection tier; the old rate_level page mis-modelled
    // it. Block protection tiers stay on the management-book side).
    int mode = 1;          // 1 normal / 2 shut / 3 sell / 5 sack / 4 wage
    int wage = 24;         // staged wage $ (BizPanel+0x1C8, clamp 1..999)
    bool wage_changed = false;   // BIZ-02: +0x1C4, set by the arrows, cleared by the save
    double spin_hold = 0.0;   // held-arrow repeat clock (300 ms gate)
    int spin_dir = 0;         // -1/+1 while an arrow is held
    std::string confirm_text;   // modes 2/3/5 question (built at click)
};

// Panel layout (client-box page px; y 0 = under the title bar). Shared by
// the draw and every hit test so boxes always match the pixels.
struct BizLayout {
    bool strip = false;      // business action strip (style 7)
    bool photo = false;      // photo frame at the content origin
    int content_y = 0;       // below the strip when present
    int header_x = 4;        // owner/header column
    int body_y = 22;         // first body row
    int body_rows = 0;
    int cluster_y = 0;       // mode-4 rate cluster top (0 = none)
    int ch = kBizH;          // client height (auto-sized)
};

// A hover caption arm (3): the widget under the cursor and how
// long it has been there (the 400 ms tooltip_request 0x42B4C0 gate).
struct BizHover {
    int id = 0;
    double t = 0.0;
};

class BizPopupWindow final : public Screen {
public:
    // The composed portrait of a person (the book's face cache: the popup's occupier plate shows the
    // same head).
    using PortraitFn = std::function<const assets::Sprite*(const core::Entity&)>;

    // B02 / B05: who runs the shown place, as the populate 0x6B10A0 takes them.
    struct Occupier {
        const core::Entity* person = nullptr;   // vt+0xA8: a gang's own ...
        std::optional<core::Entity> keeper;     // ... or the shopkeeper (class 15)
        std::string keeper_name;                // his name (also when who he is is not on record)
        bool shown = false;                     // +0x170: his face and name; else one of the two fixed lines
        bool ours = false;                      // +0x150: vt+0x5C, the place is run by the player
        bool line = false;                      // 0x6B1840 calls 0x6B4BC0 for this kind of place at all
    };
    Occupier occupier_of(const Selection& s, const core::Cell* cell) const;
    // B116: +0x1C0 && +0x150: the buttons stand in the window of every kind of place that we run.
    bool strip_for(const Selection& s, const core::Cell* cell) const;
    const core::Cell* place_cell(const Selection& s) const;   // the master cell of a place with a picture
    std::string gangster_name(const core::Entity& e) const;   // 0x6B4BC0's (and the sack question's) name

    // `roster` = the book's roster rows (the sack-confirm name slot reads them live).
    BizPopupWindow(const AppContext& app, const WorldQueries& wq,
                   UiCues& cues, PortraitFn portrait,
                   const std::vector<std::size_t>& roster);

    BizPopup state;
    BizHover hover;   // the strip/triplet caption arm

    // Body-row pitch = the panel font's line height (font 4 semantics).
    int row_h() const { return row_h_; }
    BizLayout layout_for(const Selection& s, const core::Cell* cell) const;
    // GAPBOOK: the window destroyed from outside (0x753110 -> 0x406EBA): a staged wage page
    // commits, a confirm page dies unanswered, the selection drops; no cue.
    void close_window(Selection& sel);
    // GAPBOOK: a confirm page, its body rows (the question there) and its
    // Buttons.spr Yes / No rects (0x6B05A0).
    bool confirm_page(const BizLayout& L) const;
    std::vector<BizLine> body_rows_for(const Selection& s, const core::Cell* cell) const;
    bool confirm_btn_rect(int i, int cx0, int cy0, int S, int& x, int& y, int& w, int& h) const;
    // The populate snapshot (0x6B10A0) of the shown cell, re-taken on
    // 0x6B3DE0's triggers only. The Status / Market rows and the star count read it.
    const BizSnap& populate_snap(const core::Cell* cell) const;
    // Pixel-mask hit for the 26x25 BuildingWindow triplet button i.
    bool btn_mask_hit(int i, float mx, float my, int cx0, int cyc,
                      int S) const;
    // The captioned widget under the cursor: strip slots -> 100..103,
    // triplet -> 408/409/410, 0 = none.
    int widget_at(const Selection& s, float mx, float my, int S) const;
    // The caption arm: same widget -> its clock runs, another -> restart.
    void arm_hover(int widget, double dt);

    // Commit the staged manager wage onto the occupier person — the retail
    // widget-410 commit (SimCommands::set_manager_wage).
    // Only an amount the arrows changed is saved (+0x1C4).
    void commit_wage(const Selection& s);
    // BIZ-02: the window goes to another place or away: 0x6B0700 saves the pay being edited.
    void save_wage_page(const Selection& s);
    // The header line 0x6B4BC0 (the occupier's name, or the two fixed lines) and its
    // palette ink (176 / 21 / 0).
    std::string header_text(const Selection& s, int& ink_index) const;

    // The title drag follows the held mouse (x quantised to 4 px — the
    // wnd_drag 0x735F80 semantics).
    void follow_drag(const platform::InputFrame& in);
    // Wage-spinner hold repeat (§8.5 widgets 199/200: first step on press,
    // then after 300 ms one step every frame while held over the arrow —
    // the +0x130/+0x134 gate pair).
    void spin_repeat(const platform::InputFrame& in, double dt,
                     const FrameContext& fc, bool book_open);

    // The popup is a z-list window while a selection is up; it is created at the front
    // (0x752BD0) and a selection on ANOTHER master cell is another window (dedup by
    // master cell), so that re-stamps it.
    void layout(const FrameContext& fc) override;
    bool is_up() const override { return up_; }
    std::uint64_t open_stamp() const override { return stamp_; }
    void draw(FrameContext& fc) override;
    // The hover caption plate (drawn above the popup: its own stack slot).
    void draw_caption(FrameContext& fc) const;
    int hit(const FrameContext& fc, float x, float y) const override;
    int help_id_at(const FrameContext& fc, float x, float y) const override;   // GAPBOOK
    bool click(FrameContext& fc, float x, float y) override;

private:
    const AppContext& app_;
    const WorldQueries& wq_;
    UiCues& cues_;
    PortraitFn portrait_;
    const std::vector<std::size_t>& roster_;
    int row_h_ = 16;
    mutable BizSnap snap_;
    mutable int stars_ = -2;   // +0x1A8 half-stars at the populate (-2: not taken yet)
    bool up_ = false;
    std::uint64_t stamp_ = 0;
    const void* last_cell_ = nullptr;   // the master cell the popup follows (0x752BD0)
    int last_fc_ = -1, last_fr_ = -1;   // ... or the selected cell when none resolves
};

// 0x6B10A0 @0x6B1607-@0x6B1686: the occupier's half-star count +0x1A8 from his
// Organisation / Business bytes. Index = (u8)((org + bus) >> 1) >> 2 (0..63) into the 16-entry
// stack table; retail does not clamp, so 16.. reads the frame past it. On the open path (the
// recode's only one: a new slot, @0x752F06) index 16..19 are the return address 0x6B095C and
// 24..27 the caller's 0x752F0B; 20..23 / 28..63 are heap pointers and untraced frames (not
// reproducible: CAPTURE-RESIDUE, kept at the old clamp of 10).
int occ_half_stars(int organisation, int business);

// The popup's hover captions as their own stack slot (they paint above the
// popup and route nothing).
class BizCaptionWindow final : public Screen {
public:
    explicit BizCaptionWindow(const BizPopupWindow& popup) : popup_(popup) {}
    void draw(FrameContext& fc) override { popup_.draw_caption(fc); }

private:
    const BizPopupWindow& popup_;
};

}  // namespace goc::game::ui
