// BTN (OpenGangsters, user-requested 2026-12-06; no retail
// counterpart): the title page's "Check for Updates" button and the
// version-tag click (game/ui/update_notice.h). No network anywhere: every
// checker runs on a fake clock with a canned reply, run inline.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "game/app.h"
#include "game/app_assets.h"
#include "game/frame_context.h"
#include "game/settings.h"
#include "game/ui/page_space.h"
#include "game/ui/update_notice.h"
#include "game/update_check.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace uc = goc::game::update_check;
using goc::game::AppConfig;
using goc::game::Settings;
using goc::game::UpdateChecker;
using goc::game::UpdateConsent;
using goc::game::ui::UpdateNotice;

namespace {

std::filesystem::path temp_ini(const char* name) {
    std::error_code ec;
    auto p = goctest::temp_fixture_dir(name);
    std::filesystem::remove(p, ec);
    return p;
}
void drop(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

const char* kCanned =
    R"({"html_url":"https://github.com/daleeb/OpenGangsters/releases/tag/v1.9","tag_name":"v1.9"})";

struct Fake {
    std::int64_t now = 1'800'000'000;
    int requests = 0;
    UpdateChecker::Reply reply{true, 200, kCanned};
    UpdateChecker::Deps deps() {
        UpdateChecker::Deps d;
        d.now = [this] { return now; };
        d.fetch = [this] {
            ++requests;
            return reply;
        };
        d.run_async = [](std::function<void()> fn) { fn(); };
        return d;
    }
};

struct Fc {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Fc(int w, int h, int s) : fc{fb, cam, s, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{0, 0, 0, 255});
    }
};

// The real assets (the font the tag is drawn in), when the game is installed.
struct Real {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool ok = false;
    Real() { ok = assets.load(vfs) && assets.ui_font && assets.menu_buttons; }
};

goc::platform::InputFrame click_at(float x, float y) {
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = x;
    in.click_y = in.mouse_y = y;
    in.lmb_down = true;
    return in;
}

// A point inside the version tag (its text rect as the menu draws it).
void tag_point(const goc::game::AppAssets& a, int w, int h, float& x, float& y) {
    const auto ps = goc::game::ui::canvas_space(w, h);
    const int lh = a.ui_font ? a.ui_font->line_height(ps.s) : ps.W(15);
    x = static_cast<float>(ps.X(10) + 6);
    y = static_cast<float>(ps.Y(10) + lh / 2);
}

// Consent Yes, a stamp of "now": the day's automatic check is NOT due.
void settle_yes_not_due(Settings& s, const Fake& f) {
    s.set_int(uc::kKeyConsent, 1);
    s.set_str(uc::kKeyLast, std::to_string(f.now));
}

}  // namespace

// THE BUG (user report 2026-12-06): clicking the version tag opened nothing.
// Per UC1 the click raises the question again - at every window size and
// scale, with the real font and without.
GOC_TEST(uc2btn_version_tag_click_opens_the_question) {
    Real real;
    const goc::game::AppAssets empty;
    struct Size { int w, h, s; };
    const Size sizes[] = {{640, 480, 1}, {800, 600, 1}, {1024, 768, 1},
                          {1280, 720, 2}, {1920, 1080, 2}, {2560, 1440, 3}};
    for (const goc::game::AppAssets* a : {&empty, real.ok ? &real.assets : &empty}) {
        for (const Size& sz : sizes) {
            const auto path = temp_ini("goc_uc2btn_tag.ini");
            Settings s(path);
            Fake f;
            settle_yes_not_due(s, f);
            UpdateNotice un(*a, UpdateChecker(s, "1.1", f.deps()), false);
            Fc fc(sz.w, sz.h, sz.s);
            float x = 0, y = 0;
            tag_point(*a, sz.w, sz.h, x, y);
            goc::platform::InputFrame in = click_at(x, y);
            un.update(fc.fc, in, true);
            EXPECT(un.prompt_open());
            EXPECT(!in.clicked);
            // No request: the tag only asks.
            EXPECT_EQ(f.requests, 0);
            drop(path);
        }
    }
}

// The button's rect: inside the top-left corner, clear of the version tag
// above it and of the title page's own button column (x >= 224), at 640x480
// and at a wide size.
GOC_TEST(uc2btn_button_hit_test_640_and_wide) {
    struct Size { int w, h; };
    for (const Size sz : {Size{640, 480}, Size{1920, 1080}, Size{2560, 1080}}) {
        const auto ps = goc::game::ui::canvas_space(sz.w, sz.h);
        const UpdateNotice::Rect r = UpdateNotice::button_rect(sz.w, sz.h);
        EXPECT_EQ(r.x, ps.X(UpdateNotice::kUcX));
        EXPECT_EQ(r.w, ps.W(UpdateNotice::kUcW));
        EXPECT_EQ(r.h, ps.W(UpdateNotice::kUcH));
        const float cx = static_cast<float>(r.x + r.w / 2);
        const float cy = static_cast<float>(r.y + r.h / 2);
        EXPECT(UpdateNotice::over_button(sz.w, sz.h, cx, cy));
        EXPECT(UpdateNotice::over_button(sz.w, sz.h, static_cast<float>(r.x), static_cast<float>(r.y)));
        EXPECT(UpdateNotice::over_button(sz.w, sz.h, static_cast<float>(r.x + r.w - 1),
                                         static_cast<float>(r.y + r.h - 1)));
        EXPECT(!UpdateNotice::over_button(sz.w, sz.h, static_cast<float>(r.x - 1), cy));
        EXPECT(!UpdateNotice::over_button(sz.w, sz.h, static_cast<float>(r.x + r.w), cy));
        EXPECT(!UpdateNotice::over_button(sz.w, sz.h, cx, static_cast<float>(r.y - 1)));
        EXPECT(!UpdateNotice::over_button(sz.w, sz.h, cx, static_cast<float>(r.y + r.h)));
        // Below the tag (design y 10 + a line) and left of the New Game strip.
        EXPECT(r.y >= ps.Y(24));
        EXPECT(r.x + r.w <= ps.X(224));
        // Draws inside the frame.
        EXPECT(r.x >= 0 && r.y >= 0 && r.x + r.w <= sz.w && r.y + r.h <= sz.h);
    }
}

// A click on the button with consent Yes starts a check NOW, though the
// day's automatic check is not due; the automatic check keeps its gate.
GOC_TEST(uc2btn_click_with_yes_checks_past_the_daily_gate) {
    const auto path = temp_ini("goc_uc2btn_yes.ini");
    Settings s(path);
    Fake f;
    settle_yes_not_due(s, f);
    goc::game::AppAssets assets;
    UpdateChecker chk(s, "1.1", f.deps());
    EXPECT(!chk.maybe_start());   // the automatic check stays gated
    EXPECT_EQ(f.requests, 0);
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
    EXPECT_EQ(f.requests, 0);     // construction = the gated check: nothing
    Fc fc(640, 480, 1);
    const UpdateNotice::Rect r = UpdateNotice::button_rect(640, 480);
    goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 10),
                                            static_cast<float>(r.y + 10));
    un.update(fc.fc, in, true);
    EXPECT(!un.prompt_open());    // already said yes: no question
    EXPECT(!in.clicked);          // eaten: the menu below never sees it
    EXPECT_EQ(f.requests, 1);
    EXPECT(un.checking());
    EXPECT_EQ(un.feedback_lines(), (std::vector<std::string>{"Checking for updates..."}));
    // The same day, the automatic check is still gated afterwards.
    UpdateChecker again(s, "1.1", f.deps());
    EXPECT(!again.maybe_start());
    drop(path);
}

// Without the daily check the button checks just the same: no question, the
// setting stays as it was, and nothing goes out until the next click.
GOC_TEST(uc2btn_click_without_the_daily_check_still_checks_at_once) {
    for (const bool said_no : {false, true}) {
        const auto path = temp_ini("goc_uc2btn_ask.ini");
        Settings s(path);
        Fake f;
        if (said_no) s.set_int(uc::kKeyConsent, 0);
        goc::game::AppAssets assets;
        UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
        Fc fc(1024, 768, 1);
        goc::platform::InputFrame idle;
        for (int i = 0; i < 3; ++i) un.update(fc.fc, idle, true);
        EXPECT(!un.prompt_open());
        EXPECT_EQ(f.requests, 0);
        const UpdateNotice::Rect r = UpdateNotice::button_rect(1024, 768);
        goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 8),
                                                static_cast<float>(r.y + 8));
        un.update(fc.fc, in, true);
        EXPECT(!un.prompt_open());
        EXPECT(un.checking());
        EXPECT_EQ(f.requests, 1);
        un.update(fc.fc, idle, true);
        EXPECT_EQ(un.feedback_lines(),
                  (std::vector<std::string>{"Version 1.9 available on GitHub"}));
        EXPECT_EQ(s.get_int(uc::kKeyConsent, -1), said_no ? 0 : -1);
        // The next start, days later: still no request of its own.
        f.now += 10 * uc::kInterval;
        UpdateNotice next(assets, UpdateChecker(s, "1.1", f.deps()), false);
        next.update(fc.fc, idle, true);
        EXPECT(!next.prompt_open());
        EXPECT_EQ(f.requests, 1);
        drop(path);
    }
}

// The version tag's question, answered Yes, keeps the daily gate (only the
// button bypasses it).
GOC_TEST(uc2btn_tag_yes_keeps_the_daily_gate) {
    const auto path = temp_ini("goc_uc2btn_tagyes.ini");
    Settings s(path);
    Fake f;
    s.set_int(uc::kKeyConsent, 0);
    s.set_str(uc::kKeyLast, std::to_string(f.now));
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
    Fc fc(640, 480, 1);
    float x = 0, y = 0;
    tag_point(assets, 640, 480, x, y);
    goc::platform::InputFrame in = click_at(x, y);
    un.update(fc.fc, in, true);
    EXPECT(un.prompt_open());
    const UpdateNotice::Geometry& g = un.geometry();
    const float bx = static_cast<float>(g.x + 4 + g.yes_x + 20);
    const float by = static_cast<float>(g.y + 21 + g.btn_y + 10);
    goc::platform::InputFrame press = click_at(bx, by);
    un.update(fc.fc, press, true);
    goc::platform::InputFrame release;
    release.mouse_x = bx;
    release.mouse_y = by;
    un.update(fc.fc, release, true);
    EXPECT_EQ(s.get_int(uc::kKeyConsent, -1), 1);
    EXPECT_EQ(f.requests, 0);
    EXPECT(!un.checking());
    drop(path);
}

// The result states map to the right text; the result stays until the page
// changes. A newer release changes the button's action.
GOC_TEST(uc2btn_result_states_map_to_text) {
    struct Case {
        UpdateChecker::Reply reply;
        std::vector<std::string> want;
    };
    const Case cases[] = {
        {{true, 200, kCanned},
         {"Version 1.9 available on GitHub"}},
        {{true, 200, R"({"html_url":"x","tag_name":"v1.0"})"}, {"You have the latest version"}},
        {{true, 200, R"({"html_url":"x","tag_name":"v1.1"})"}, {"You have the latest version"}},
        {{false, 0, ""}, {"Could not reach GitHub"}},
        {{true, 500, "oops"}, {"Could not reach GitHub"}},
        {{true, 200, "{}"}, {"Could not reach GitHub"}},
    };
    for (const Case& c : cases) {
        const auto path = temp_ini("goc_uc2btn_res.ini");
        Settings s(path);
        Fake f;
        f.reply = c.reply;
        settle_yes_not_due(s, f);
        goc::game::AppAssets assets;
        UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
        EXPECT(un.feedback_lines().empty());
        Fc fc(640, 480, 1);
        const UpdateNotice::Rect r = UpdateNotice::button_rect(640, 480);
        goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 5),
                                                static_cast<float>(r.y + 5));
        un.update(fc.fc, in, true);
        EXPECT_EQ(f.requests, 1);
        EXPECT_EQ(un.feedback_lines(), (std::vector<std::string>{"Checking for updates..."}));
        goc::platform::InputFrame idle;
        un.update(fc.fc, idle, true);   // the reply is taken on the next frame
        EXPECT(!un.checking());
        EXPECT_EQ(un.feedback_lines(), c.want);
        for (int i = 0; i < 3; ++i) un.update(fc.fc, idle, true);
        EXPECT_EQ(un.feedback_lines(), c.want);   // it stays
        // A page change wipes the transient lines (the note, if any, stays).
        un.update(fc.fc, idle, false);
        un.update(fc.fc, idle, true);
        const bool newer = c.want.front() == "Version 1.9 available on GitHub";
        EXPECT_EQ(un.button_label(), std::string(newer ? "Get Update" : "Check for Updates"));
        if (newer) EXPECT_EQ(un.feedback_lines(), c.want);
        else EXPECT(un.feedback_lines().empty());
        drop(path);
    }
}

GOC_TEST(uc2btn_get_update_opens_the_release_without_rechecking) {
    const auto path = temp_ini("goc_uc2btn_release.ini");
    Settings s(path);
    Fake f;
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), true);
    Fc fc(640, 480, 1);
    const auto r = UpdateNotice::button_rect(640, 480);
    const auto click = [&] { return click_at(static_cast<float>(r.x + 5), static_cast<float>(r.y + 5)); };
    EXPECT_EQ(un.button_label(), std::string("Check for Updates"));
    auto check = click();
    un.update(fc.fc, check, true);
    EXPECT(un.checking());
    EXPECT_EQ(un.button_label(), std::string("Check for Updates"));
    auto coincident = click();
    un.update(fc.fc, coincident, true);
    EXPECT(!coincident.clicked && !un.checking());
    EXPECT_EQ(un.button_label(), std::string("Get Update"));
    auto text = click_at(static_cast<float>(r.x + 5), static_cast<float>(r.y + r.h + 6));
    un.update(fc.fc, text, true);
    EXPECT(text.clicked);
    auto get = click();
    un.update(fc.fc, get, true);
    EXPECT(!get.clicked && !un.checking());
    EXPECT_EQ(f.requests, 1);
    EXPECT_EQ(un.button_label(), std::string("Get Update"));
    drop(path);
}

// A click while a request is already running waits for it; it does not send a
// second one.
GOC_TEST(uc2btn_second_click_while_checking_sends_nothing_more) {
    const auto path = temp_ini("goc_uc2btn_twice.ini");
    Settings s(path);
    Fake f;
    s.set_int(uc::kKeyConsent, 1);   // never checked: the automatic one is due
    std::function<void()> held;
    UpdateChecker::Deps d = f.deps();
    d.run_async = [&held](std::function<void()> fn) { held = std::move(fn); };
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", d), false);
    EXPECT(un.checker()->in_flight());   // the automatic check, still running
    Fc fc(640, 480, 1);
    const UpdateNotice::Rect r = UpdateNotice::button_rect(640, 480);
    goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 5),
                                            static_cast<float>(r.y + 5));
    un.update(fc.fc, in, true);
    EXPECT(un.checking());
    EXPECT_EQ(un.checker()->requests_started(), 1);
    goc::platform::InputFrame in2 = click_at(static_cast<float>(r.x + 5),
                                             static_cast<float>(r.y + 5));
    un.update(fc.fc, in2, true);
    EXPECT_EQ(un.checker()->requests_started(), 1);
    if (held) held();
    goc::platform::InputFrame idle;
    un.update(fc.fc, idle, true);
    EXPECT(!un.checking());
    EXPECT_EQ(un.feedback_lines().size(), static_cast<std::size_t>(1));   // the note
    drop(path);
}

// Off means off: no button, no input taken, nothing drawn.
GOC_TEST(uc2btn_disabled_notice_has_no_button) {
    goc::game::AppAssets assets;
    UpdateNotice un(assets, std::nullopt, false);
    Fc fc(640, 480, 1);
    const UpdateNotice::Rect r = UpdateNotice::button_rect(640, 480);
    goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 5),
                                            static_cast<float>(r.y + 5));
    un.update(fc.fc, in, true);
    EXPECT(in.clicked);
    EXPECT(!un.prompt_open());
    EXPECT(un.feedback_lines().empty());
    const auto before = fc.fb.px;
    un.draw(fc.fc, true);
    EXPECT(fc.fb.px.size() == before.size());
    bool same = true;
    for (std::size_t i = 0; same && i < before.size(); ++i)
        same = fc.fb.px[i].r == before[i].r && fc.fb.px[i].g == before[i].g &&
               fc.fb.px[i].b == before[i].b;
    EXPECT(same);
}

// Staged mode (GOC_UPDATE_CHECK_STAGE): the canned reply stands in for the
// request, run inline - the button works under --qa-script with no network
// (the fetch is the canned one; system_deps' https_get is never installed).
GOC_TEST(uc2btn_staged_mode_is_canned_and_never_networks) {
    struct Stage {
        const char* env;
        std::vector<std::string> want;
    };
    const Stage stages[] = {
        {"v9.9", {"Version 9.9 available on GitHub"}},
        {"v0.1", {"You have the latest version"}},
        {"offline", {"Could not reach GitHub"}},
    };
    for (const Stage& st : stages) {
#ifdef _WIN32
        _putenv_s(UpdateNotice::kStageEnv, st.env);
#else
        setenv(UpdateNotice::kStageEnv, st.env, 1);
#endif
        const auto path = temp_ini("goc_uc2btn_stage.ini");
        {
            Settings s(path);
            s.set_int(uc::kKeyConsent, 1);
            s.set_str(uc::kKeyLast, "1");   // not 'now': irrelevant, staged is inline
            goc::game::AppAssets assets;
            AppConfig cfg;
            cfg.qa_script = "x.qa";   // a QA run: the real check is off
            EXPECT(!goc::game::update_check_allowed(cfg));
            UpdateNotice un(s, assets, cfg);   // staged: enabled anyway
            EXPECT(un.enabled());
            Fc fc(1280, 720, 2);
            goc::platform::InputFrame idle;
            un.update(fc.fc, idle, true);   // construction's own staged check lands
            const UpdateNotice::Rect r = UpdateNotice::button_rect(1280, 720);
            goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 5),
                                                    static_cast<float>(r.y + 5));
            un.update(fc.fc, in, true);
            un.update(fc.fc, idle, true);
            EXPECT_EQ(un.feedback_lines(), st.want);
        }
        drop(path);
    }
#ifdef _WIN32
    _putenv_s(UpdateNotice::kStageEnv, "");
#else
    unsetenv(UpdateNotice::kStageEnv);
#endif
}

// The version tag is drawn on every menu page but the briefing slide; its
// click used to answer on the title page only (UpdateNotice::update's
// on_main gate), so on Load / Options / Hall of Fame ... it looked dead.
// Now it answers wherever it is drawn; the button and the note stay
// title-page only.
GOC_TEST(uc2btn_version_tag_clicks_off_the_title_page) {
    const auto path = temp_ini("goc_uc2btn_offmain.ini");
    Settings s(path);
    Fake f;
    settle_yes_not_due(s, f);
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
    Fc fc(1024, 768, 1);
    float x = 0, y = 0;
    tag_point(assets, 1024, 768, x, y);
    // A fade owns the screen / the briefing slide: no tag, no answer.
    goc::platform::InputFrame in = click_at(x, y);
    un.update(fc.fc, in, false, false);
    EXPECT(!un.prompt_open());
    EXPECT(in.clicked);
    // Another menu page (on_main false, tag live): the question opens.
    goc::platform::InputFrame in2 = click_at(x, y);
    un.update(fc.fc, in2, false, true);
    EXPECT(un.prompt_open());
    EXPECT(!in2.clicked);
    EXPECT_EQ(f.requests, 0);
    drop(path);
    // The button does not answer off the title page.
    const auto path2 = temp_ini("goc_uc2btn_offmain2.ini");
    Settings s2(path2);
    settle_yes_not_due(s2, f);
    UpdateNotice un2(assets, UpdateChecker(s2, "1.1", f.deps()), false);
    const UpdateNotice::Rect r = UpdateNotice::button_rect(1024, 768);
    goc::platform::InputFrame in3 = click_at(static_cast<float>(r.x + 5),
                                             static_cast<float>(r.y + 5));
    un2.update(fc.fc, in3, false, true);
    EXPECT(in3.clicked);
    EXPECT_EQ(f.requests, 0);
    drop(path2);
}

// GOC_UPDATE_CHECK_STAGE_HOLD=N (screenshots only): the staged reply lands N
// menu frames after the click, so "Checking for updates..." can be captured.
GOC_TEST(uc2btn_staged_hold_keeps_checking_for_n_frames) {
#ifdef _WIN32
    _putenv_s(UpdateNotice::kStageEnv, "v9.9");
    _putenv_s(UpdateNotice::kStageHoldEnv, "3");
#else
    setenv(UpdateNotice::kStageEnv, "v9.9", 1);
    setenv(UpdateNotice::kStageHoldEnv, "3", 1);
#endif
    const auto path = temp_ini("goc_uc2btn_hold.ini");
    {
        Settings s(path);
        s.set_int(uc::kKeyConsent, 1);
        s.set_str(uc::kKeyLast, std::to_string(static_cast<std::int64_t>(std::time(nullptr))));   // not due
        goc::game::AppAssets assets;
        AppConfig cfg;
        UpdateNotice un(s, assets, cfg);
        Fc fc(640, 480, 1);
        const UpdateNotice::Rect r = UpdateNotice::button_rect(640, 480);
        goc::platform::InputFrame in = click_at(static_cast<float>(r.x + 5),
                                                static_cast<float>(r.y + 5));
        un.update(fc.fc, in, true);
        goc::platform::InputFrame idle;
        for (int i = 0; i < 3; ++i) {
            EXPECT(un.checking());
            EXPECT_EQ(un.feedback_lines(), (std::vector<std::string>{"Checking for updates..."}));
            un.update(fc.fc, idle, true);
        }
        un.update(fc.fc, idle, true);
        EXPECT(!un.checking());
        EXPECT_EQ(un.feedback_lines().size(), static_cast<std::size_t>(1));
    }
    drop(path);
#ifdef _WIN32
    _putenv_s(UpdateNotice::kStageEnv, "");
    _putenv_s(UpdateNotice::kStageHoldEnv, "");
#else
    unsetenv(UpdateNotice::kStageEnv);
    unsetenv(UpdateNotice::kStageHoldEnv);
#endif
}
