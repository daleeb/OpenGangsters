// (OpenGangsters, user-requested 2026-11-30; no retail counterpart):
// the opt-in update check against the GitHub releases (game/update_check.h,
// game/ui/update_notice.h). No network here: every checker runs on a fake
// clock with a canned reply, run inline.
#include <cstddef>
#include <cstdint>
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

// A GitHub-shaped releases/latest answer: the author's own html_url and an
// asset's fields come BEFORE the release's, so only a top-level read finds
// the right ones.
const char* kCanned = R"({
  "url": "https://api.github.com/repos/daleeb/OpenGangsters/releases/1",
  "author": {"login": "daleeb", "html_url": "https://github.com/daleeb",
             "tag_name": "v0.1"},
  "assets": [{"name": "OpenGangsters-1.2-setup.exe", "tag_name": "v0.2"}],
  "id": 123456,
  "draft": false,
  "body": "Fixed: \"quotes\" \\ and é 😀\nnext line",
  "html_url": "https://github.com/daleeb/OpenGangsters/releases/tag/v1.2",
  "tag_name": "v1.2",
  "prerelease": false
})";

// The fake world a checker sees: the clock, the requests sent, the reply.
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

// A click on the version tag, top left: the way to the daily check's question.
goc::platform::InputFrame tag_click(int w, int h) {
    const auto ps = goc::game::ui::canvas_space(w, h);
    goc::platform::InputFrame in;
    in.clicked = in.lmb_down = true;
    in.click_x = in.mouse_x = static_cast<float>(ps.X(10) + 6);
    in.click_y = in.mouse_y = static_cast<float>(ps.Y(10) + ps.W(15) / 2);
    return in;
}

}  // namespace

// v1.1 vs 1.1, 1.10 > 1.9, missing parts read 0, junk never compares.
GOC_TEST(uc1_version_tags_parse_and_compare) {
    EXPECT(uc::parse_version("v1.1") == (std::vector<int>{1, 1}));
    EXPECT(uc::parse_version("V1.1") == (std::vector<int>{1, 1}));
    EXPECT(uc::parse_version("1.1") == (std::vector<int>{1, 1}));
    EXPECT(uc::parse_version("1.2.3.4") == (std::vector<int>{1, 2, 3, 4}));
    EXPECT(!uc::is_newer("v1.1", "1.1"));
    EXPECT(!uc::is_newer("1.1", "1.1"));
    EXPECT(!uc::is_newer("v1.1.0", "1.1"));
    EXPECT(uc::is_newer("v1.10", "1.9"));
    EXPECT(!uc::is_newer("v1.9", "1.10"));
    EXPECT(uc::is_newer("v1.2", "1.1"));
    EXPECT(uc::is_newer("v1.1.1", "1.1"));
    EXPECT(uc::is_newer("v2.0", "1.99"));
    EXPECT(!uc::is_newer("v1.0", "1.1"));
    const char* junk[] = {"",      "v",        "1.",     ".1",       "1..2",
                          "v1.2-rc1", "latest", " 1.2",  "1.2 ",     "1.2.3.4.5",
                          "1234567", "v-1",    "1,2",    "vv1.2",    "1.2b"};
    for (const char* j : junk) {
        EXPECT(!uc::parse_version(j));
        EXPECT(!uc::is_newer(j, "1.1"));
        EXPECT(!uc::is_newer("v9.9", j));
    }
    EXPECT_EQ(uc::display_version("v1.2"), std::string("1.2"));
    EXPECT_EQ(uc::display_version("1.2"), std::string("1.2"));
    EXPECT_EQ(uc::compare_versions({1, 1}, {1, 1, 0}), 0);
    EXPECT_EQ(uc::compare_versions({1, 10}, {1, 9}), 1);
    EXPECT_EQ(uc::compare_versions({1, 9}, {1, 10}), -1);
}

// Only top-level members answer; escapes decode; non-strings and non-objects
// give nothing.
GOC_TEST(uc1_json_fields_from_canned_release) {
    EXPECT(uc::json_top_level_string(kCanned, "tag_name") == std::string("v1.2"));
    EXPECT(uc::json_top_level_string(kCanned, "html_url") ==
           std::string("https://github.com/daleeb/OpenGangsters/releases/tag/v1.2"));
    EXPECT(uc::json_top_level_string(kCanned, "body") ==
           std::string("Fixed: \"quotes\" \\ and \xC3\xA9 \xF0\x9F\x98\x80\nnext line"));
    EXPECT(!uc::json_top_level_string(kCanned, "id"));          // a number
    EXPECT(!uc::json_top_level_string(kCanned, "draft"));       // a bool
    EXPECT(!uc::json_top_level_string(kCanned, "login"));       // nested only
    EXPECT(!uc::json_top_level_string(kCanned, "name"));        // nested only
    EXPECT(!uc::json_top_level_string(kCanned, "missing"));
    EXPECT(!uc::json_top_level_string("", "tag_name"));
    EXPECT(!uc::json_top_level_string("[{\"tag_name\":\"v1.2\"}]", "tag_name"));
    EXPECT(!uc::json_top_level_string("{\"tag_name\":\"v1.2", "tag_name"));
    EXPECT(!uc::json_top_level_string("<html>rate limited</html>", "tag_name"));
    // A rate-limit / not-found answer has no tag_name.
    EXPECT(!uc::json_top_level_string(
        "{\"message\":\"Not Found\",\"documentation_url\":\"https://docs.github.com\"}",
        "tag_name"));
}

// The release from a reply: 200 + a version tag; the link only when it is
// this repository's release page.
GOC_TEST(uc1_release_from_reply) {
    const auto rel = uc::parse_release(200, kCanned);
    EXPECT(rel.has_value());
    if (rel) {
        EXPECT_EQ(rel->tag, std::string("v1.2"));
        EXPECT_EQ(rel->url,
                  std::string("https://github.com/daleeb/OpenGangsters/releases/tag/v1.2"));
    }
    EXPECT(!uc::parse_release(404, kCanned));
    EXPECT(!uc::parse_release(403, "{\"message\":\"API rate limit exceeded\"}"));
    EXPECT(!uc::parse_release(200, "{\"tag_name\":\"nightly\"}"));
    EXPECT(!uc::parse_release(200, "not json"));
    const auto foreign = uc::parse_release(
        200, "{\"tag_name\":\"v1.3\",\"html_url\":\"https://example.com/x\"}");
    EXPECT(foreign && foreign->url == std::string(uc::kLatestPage));
    const auto quoted = uc::parse_release(
        200, "{\"tag_name\":\"v1.3\",\"html_url\":"
             "\"https://github.com/daleeb/OpenGangsters/releases/tag/v1.3\\\" onclick\"}");
    EXPECT(quoted && quoted->url == std::string(uc::kLatestPage));
    const auto none = uc::parse_release(200, "{\"tag_name\":\"v1.3\"}");
    EXPECT(none && none->url == std::string(uc::kLatestPage));
}

// The documented request: one host, one path, two headers.
GOC_TEST(uc1_request_constants) {
    EXPECT_EQ(std::string(uc::kHost), std::string("api.github.com"));
    EXPECT_EQ(std::string(uc::kPath),
              std::string("/repos/daleeb/OpenGangsters/releases/latest"));
    EXPECT_EQ(std::string(uc::kAccept), std::string("application/vnd.github+json"));
    EXPECT_EQ(uc::user_agent("1.1"), std::string("OpenGangsters/1.1"));
    EXPECT(uc::parse_version(uc::built_in_version()).has_value());
}

// At most once per 24 h, stamped when a request starts (an offline attempt
// counts: no retries that day).
GOC_TEST(uc1_once_a_day_gate) {
    EXPECT(uc::check_due(1000, 0));
    EXPECT(uc::check_due(1000, -5));
    EXPECT(!uc::check_due(1000 + uc::kInterval - 1, 1000));
    EXPECT(uc::check_due(1000 + uc::kInterval, 1000));
    EXPECT(uc::check_due(500, 1000));   // the clock went back

    const auto path = temp_ini("goc_uc1_gate.ini");
    Settings s(path);
    s.set_int(uc::kKeyConsent, 1);
    Fake f;
    f.reply = {false, 0, ""};   // offline
    UpdateChecker c(s, "1.1", f.deps());
    EXPECT(c.maybe_start());
    c.poll();
    EXPECT_EQ(f.requests, 1);
    EXPECT_EQ(s.get_str(uc::kKeyLast, ""), std::to_string(f.now));
    EXPECT(!c.notice());
    f.now += 3600;
    EXPECT(!c.maybe_start());
    f.now += uc::kInterval - 3600 - 1;
    EXPECT(!c.maybe_start());
    EXPECT_EQ(f.requests, 1);
    f.now += 1;
    f.reply = {true, 200, kCanned};
    EXPECT(c.maybe_start());
    c.poll();
    EXPECT_EQ(f.requests, 2);
    EXPECT(c.notice().has_value());
    // A new process the same day: the stamp holds.
    Settings again(path);
    UpdateChecker c2(again, "1.1", f.deps());
    EXPECT(!c2.maybe_start());
    EXPECT_EQ(f.requests, 2);
    EXPECT(c2.notice().has_value());   // the stored tag still shows the note
    drop(path);
}

// Daily check never turned on (or off) = no request at all, and the game never asks by itself.
GOC_TEST(uc1_never_asked_sends_nothing) {
    const auto path = temp_ini("goc_uc1_unasked.ini");
    Settings s(path);
    Fake f;
    {
        UpdateChecker c(s, "1.1", f.deps());
        EXPECT(c.consent() == UpdateConsent::Unasked);
        EXPECT(!c.maybe_start());
        EXPECT(!c.notice());
    }
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
    Fc fc(1024, 768, 1);
    goc::platform::InputFrame in;
    for (int i = 0; i < 3; ++i) un.update(fc.fc, in, true);
    EXPECT(!un.prompt_open());     // the title page comes up without a question
    EXPECT(!s.has(uc::kKeyConsent));
    EXPECT_EQ(f.requests, 0);
    in = tag_click(1024, 768);
    un.update(fc.fc, in, true);
    EXPECT(un.prompt_open());
    EXPECT_EQ(f.requests, 0);
    in = {};
    // Esc = No: stored 0, still nothing sent, the question does not return.
    in.escape = true;
    un.update(fc.fc, in, true);
    EXPECT(!in.escape);   // the menu below never saw it
    EXPECT(!un.prompt_open());
    EXPECT_EQ(s.get_int(uc::kKeyConsent, -1), 0);
    goc::platform::InputFrame idle;
    for (int i = 0; i < 3; ++i) un.update(fc.fc, idle, true);
    EXPECT(!un.prompt_open());
    EXPECT_EQ(f.requests, 0);
    s.set_str(uc::kKeyTag, "v9.9");   // even a known newer tag shows nothing
    EXPECT(!un.checker()->notice());
    drop(path);
}

// Yes through the dialog: press + release on Yes stores 1 and sends the
// day's one request; the click never reaches the menu.
GOC_TEST(uc1_prompt_yes_starts_the_check) {
    const auto path = temp_ini("goc_uc1_yes.ini");
    Settings s(path);
    Fake f;
    goc::game::AppAssets assets;
    UpdateNotice un(assets, UpdateChecker(s, "1.1", f.deps()), false);
    Fc fc(1024, 768, 1);
    goc::platform::InputFrame idle, tag = tag_click(1024, 768);
    un.update(fc.fc, tag, true);
    EXPECT(un.prompt_open());
    const UpdateNotice::Geometry& g = un.geometry();
    // Inside the frame: the question is centred and on screen.
    EXPECT(g.x >= 0 && g.y >= 0 && g.x + g.cw <= 1024 && g.y + g.ch <= 768);
    const float bx = static_cast<float>(g.x + 4 + g.yes_x + 20);
    const float by = static_cast<float>(g.y + 21 + g.btn_y + 10);
    EXPECT_EQ(un.code_at(1, bx, by), UpdateNotice::kYesId);
    const float nx = static_cast<float>(g.x + 4 + g.no_x + 20);
    EXPECT_EQ(un.code_at(1, nx, by), UpdateNotice::kNoId);
    goc::platform::InputFrame press;
    press.clicked = true;
    press.click_x = press.mouse_x = bx;
    press.click_y = press.mouse_y = by;
    press.lmb_down = true;
    un.update(fc.fc, press, true);
    EXPECT(!press.clicked);   // eaten
    EXPECT(un.prompt_open());
    EXPECT_EQ(f.requests, 0);
    goc::platform::InputFrame release;
    release.mouse_x = bx;
    release.mouse_y = by;
    un.update(fc.fc, release, true);
    EXPECT(!un.prompt_open());
    EXPECT_EQ(s.get_int(uc::kKeyConsent, -1), 1);
    EXPECT_EQ(f.requests, 1);
    un.update(fc.fc, idle, true);   // the reply is taken on the next frame
    EXPECT_EQ(s.get_str(uc::kKeyTag, ""), std::string("v1.2"));
    const auto n = un.checker()->notice();
    EXPECT(n.has_value());
    if (n) {
        EXPECT_EQ(n->version, std::string("1.2"));
        EXPECT_EQ(n->url,
                  std::string("https://github.com/daleeb/OpenGangsters/releases/tag/v1.2"));
    }
    // Running 1.2 already: no note.
    UpdateChecker same(s, "1.2", f.deps());
    EXPECT(!same.notice());
    drop(path);
}

// Off = inert: no question, no input taken, nothing drawn.
GOC_TEST(uc1_disabled_notice_is_inert) {
    goc::game::AppAssets assets;
    UpdateNotice un(assets, std::nullopt, false);
    Fc fc(640, 480, 1);
    goc::platform::InputFrame in;
    in.clicked = true;
    in.escape = true;
    in.click_x = 20;
    in.click_y = 14;
    un.update(fc.fc, in, true);
    EXPECT(!un.enabled());
    EXPECT(!un.prompt_open());
    EXPECT(in.clicked && in.escape);
    const auto before = fc.fb.px;
    un.draw(fc.fc, true);
    bool same = fc.fb.px.size() == before.size();
    for (std::size_t i = 0; same && i < before.size(); ++i)
        same = fc.fb.px[i].r == before[i].r && fc.fb.px[i].g == before[i].g &&
               fc.fb.px[i].b == before[i].b && fc.fb.px[i].a == before[i].a;
    EXPECT(same);
}

// Never in the tools: every QA / dump / boot switch the golden harness and
// the tools use turns the check off; plain play leaves it to the player.
GOC_TEST(uc1_tools_and_qa_never_check) {
    EXPECT(goc::game::update_check_allowed(AppConfig{}));
    const auto off = [](auto set) {
        AppConfig c;
        set(c);
        return !goc::game::update_check_allowed(c);
    };
    EXPECT(off([](AppConfig& c) { c.qa_script = "x.qa"; }));
    EXPECT(off([](AppConfig& c) { c.autoplay = true; }));
    EXPECT(off([](AppConfig& c) { c.dump_png = "a.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_menu_png = "a.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_portraits_png = "a.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_clipboard_png = "a.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_help_topic = 3; }));
    EXPECT(off([](AppConfig& c) { c.dump_citygen = "m.txt"; }));
    EXPECT(off([](AppConfig& c) { c.new_game = true; }));
    EXPECT(off([](AppConfig& c) { c.fixed_dt = 1.0 / 60.0; }));
    EXPECT(off([](AppConfig& c) { c.max_frames = 5; }));
    EXPECT(off([](AppConfig& c) { c.shot_after = 3; }));
}
