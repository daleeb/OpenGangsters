// UC1 (OpenGangsters, user-requested 2026-11-30; NO retail counterpart - it
// adds two things to the title page only, nothing in game):
//
//  1. The first-launch question, once, in the game's own message-box dress
//     (the quit dialog's chrome, pal 245 fill, pal 76 ink, Buttons.spr
//     Yes fr 6 / No fr 8): "Check GitHub for new versions of OpenGangsters?
//     ..." Yes / No (Esc and the close box = No). Shown while the setting
//     `UpdateCheck` is absent; the answer is stored (1 / 0).
//  2. When a newer release is known, two lines under the version tag:
//     "OpenGangsters 1.2 is available -" / "click for the release page".
//     The click opens the page in the browser; nothing is downloaded.
//
// UC2 (user-requested 2026-12-06): a "Check for Updates" button under the
// version tag, drawn like the title page's own buttons (Menu Buttons.spr
// frame 9, the 128x24 face; hover = the +2,+2 lit shift with gold ink,
// held = the shadow flood). A click asks the question first when the answer
// is not Yes (a Yes then checks at once); with Yes it checks NOW, past the
// once-a-day gate (the automatic check keeps its gate). Under the button:
// "Checking for updates..." while the request runs, then the release note,
// "You have the latest version" or "Could not reach GitHub"; the result
// stays until the page changes.
//
// Clicking the version tag ("OPENGANGSTERS V1.1", top left of the title
// page) asks the question again: the in-game way to change the answer
// (settings.ini `UpdateCheck=0` works as well).
//
// Off entirely - no question, no request, no input taken - unless
// update_check_allowed(cfg) (interactive play only). For screenshots of the
// two surfaces, GOC_UPDATE_CHECK_STAGE=<tag> (e.g. v9.9) turns it on even
// under --qa-script with a canned reply in place of the request: nothing
// is contacted, and a click on the note only logs the page it would open.
// GOC_UPDATE_CHECK_STAGE=offline stages "no answer" (the failure line).
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "game/app_assets.h"
#include "game/frame_context.h"
#include "game/update_check.h"

namespace goc::platform {
struct InputFrame;
}

namespace goc::game {
class Settings;
struct AppConfig;
}  // namespace goc::game

namespace goc::game::ui {

class UpdateNotice {
public:
    static constexpr int kYesId = 408, kNoId = 409;   // the quit dialog's ids
    static constexpr int kFaceYes = 6, kFaceNo = 8;   // Buttons.spr
    static constexpr int kInk = 76, kFill = 245;      // palette indices
    static constexpr int kClientW = 264;              // design px
    static const char* const kQuestion;
    static const char* const kStageEnv;               // GOC_UPDATE_CHECK_STAGE
    static const char* const kStageHoldEnv;           // GOC_UPDATE_CHECK_STAGE_HOLD
    // Staged only: a canned reply held back for `frames` menu frames.
    struct StagedHold {
        int frames = 0;
        int left = 0;
        std::function<void()> fn;
    };

    // The prompt's geometry, design px (the client's top-left at (x+4, y+21)
    // like every chrome window).
    struct Geometry {
        int x = 0, y = 0, cw = 0, ch = 0;
        int yes_x = 0, no_x = 0, btn_y = 0;
    };

    // The app's instance: on when update_check_allowed(cfg), or staged by
    // GOC_UPDATE_CHECK_STAGE. Starts the day's request at once when due.
    UpdateNotice(Settings& settings, const AppAssets& assets, const AppConfig& cfg);
    // Tests: an explicit checker (nullopt = off) and the staged flag.
    UpdateNotice(const AppAssets& assets, std::optional<UpdateChecker> checker,
                 bool staged);

    bool enabled() const { return checker_.has_value(); }
    bool prompt_open() const { return prompt_; }
    const UpdateChecker* checker() const { return checker_ ? &*checker_ : nullptr; }
    const Geometry& geometry() const { return geo_; }

    // A menu frame, before the menu's own input. `on_main` = the title page
    // is up and no fade runs. Takes the reply of a finished request; raises
    // the first-launch question; while the question is up, takes ALL of the
    // frame's input (the menu below sees none); routes a click on the note
    // or the version tag.
    // `tag_live` (default: on_main): the version tag is drawn on every menu page
    // but the briefing slide, so its click works there too (UC2: it used to
    // answer on the title page only).
    void update(FrameContext& fc, platform::InputFrame& in, bool on_main,
                std::optional<bool> tag_live = std::nullopt);
    // After the menu's draw: the note (title page only) and the question.
    void draw(FrameContext& fc, bool on_main);

    // UC2: the button's rect in window px (the menu's canvas space), and
    // whether a click at (x,y) lands on it.
    struct Rect {
        int x = 0, y = 0, w = 0, h = 0;
    };
    static constexpr int kUcX = 10, kUcY = 30, kUcW = 128, kUcH = 24;   // design px
    static constexpr int kUcFace = 9;                // Menu Buttons.spr, 128x24
    static Rect button_rect(int fbw, int fbh);
    static bool over_button(int fbw, int fbh, float x, float y);
    // What the lines under the button say right now (empty = nothing).
    std::vector<std::string> feedback_lines() const;
    bool checking() const { return manual_; }

    // The hit code at screen (x,y) while the question is up: 0 outside,
    // 400 its close box, 408 Yes, 409 No, else the window's wnd_hit code.
    int code_at(int S, float x, float y) const;

private:
    void open_prompt(int sw, int sh, bool from_button = false);
    void begin_manual();
    void draw_button(present::Framebuffer& out, float ts);
    void answer(bool yes);
    void place(int sw, int sh);

    const AppAssets& assets_;
    std::optional<UpdateChecker> checker_;
    bool staged_ = false;
    std::shared_ptr<StagedHold> hold_;
    bool prompt_ = false;
    bool asked_ = false;     // the first-launch question was raised already
    int held_ = 0;           // the button the press latched
    bool pressed_ = false;   // a press inside waits for its release
    Geometry geo_;
    // UC2: the button's check. manual_ = one the player asked for is
    // running; result_ is how the last one ended (cleared when the page
    // changes). Newer shows as the note, so it needs no text of its own.
    bool manual_ = false;
    bool from_button_ = false;   // the open question came from the button
    enum class Result { None, Latest, Failed } result_ = Result::None;
    bool hover_ = false, down_ = false;   // the button's lit / held look
};

}  // namespace goc::game::ui
