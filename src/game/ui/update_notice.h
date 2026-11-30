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
// Clicking the version tag ("OPENGANGSTERS V1.1", top left of the title
// page) asks the question again: the in-game way to change the answer
// (settings.ini `UpdateCheck=0` works as well).
//
// Off entirely - no question, no request, no input taken - unless
// update_check_allowed(cfg) (interactive play only). For screenshots of the
// two surfaces, GOC_UPDATE_CHECK_STAGE=<tag> (e.g. v9.9) turns it on even
// under --qa-script with a canned reply in place of the request: nothing
// is contacted, and a click on the note only logs the page it would open.
#pragma once

#include <optional>
#include <string>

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
    void update(FrameContext& fc, platform::InputFrame& in, bool on_main);
    // After the menu's draw: the note (title page only) and the question.
    void draw(FrameContext& fc, bool on_main);

    // The hit code at screen (x,y) while the question is up: 0 outside,
    // 400 its close box, 408 Yes, 409 No, else the window's wnd_hit code.
    int code_at(int S, float x, float y) const;

private:
    void open_prompt(int sw, int sh);
    void answer(bool yes);
    void place(int sw, int sh);

    const AppAssets& assets_;
    std::optional<UpdateChecker> checker_;
    bool staged_ = false;
    bool prompt_ = false;
    bool asked_ = false;     // the first-launch question was raised already
    int held_ = 0;           // the button the press latched
    bool pressed_ = false;   // a press inside waits for its release
    Geometry geo_;
};

}  // namespace goc::game::ui
