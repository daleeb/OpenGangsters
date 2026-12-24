// L56 (ui_menu_modes-7/8): (F12 screenshot removed),
// (MMX badge / live toggle / ICS sprite check), (reader hover
// captions, the eye bounds).
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/menu_catalog.h"
#include "game/page_transitions.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/menu_screen.h"
#include "game/ui/msg_reader.h"
#include "game/ui/page_space.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FrameContext;
using goc::game::MenuPage;
using goc::game::Selection;
using goc::game::ui::MenuWidget;
using goc::game::ui::MsgReader;
using namespace goc::game::ui::menu_id;

namespace {

// ---- ------------------------------------------------------------
template <class T>
concept HasScreenshot = requires(T t) { t.screenshot; };
static_assert(!HasScreenshot<goc::platform::InputFrame>,
              "W51-372: retail SP binds nothing to F12");

struct CueLog final : goc::game::ui::UiCues {
    void play(goc::game::ui::UiCue) override {}
};

goc::platform::AudioSystem& shared_audio() {
    static goc::platform::AudioSystem a;
    return a;
}

struct Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    CueLog cues;
    goc::game::MenuCatalog catalog{vfs, "Scene1"};
    goc::game::PageTransitions transitions;
    goc::game::DisplayModes display;
    std::vector<goc::game::HofRecord> hof;
    int hof_highlight = -1;
    std::unique_ptr<goc::game::ui::MenuScreen> menu;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    int boxes = 0;

    explicit Rig(const std::string& tag) {
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_w51l56_" + tag).string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        menu = std::make_unique<goc::game::ui::MenuScreen>(
            *ctx, catalog, transitions, display, shared_audio(), cues, hof,
            hof_highlight);   // merge 55: dropped the session_live ctor flag
        menu->hooks.message_box = [this](const std::string&,
                                         const std::string&) { ++boxes; };
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    FrameContext frame() { return FrameContext{fb, cam, 2, sel}; }
    void step(const goc::platform::InputFrame& in) {
        FrameContext fc = frame();
        menu->tick(1.0 / 60.0);
        menu->layout(fc);
        menu->update(fc, in);
        menu->layout(fc);
    }
    const MenuWidget* item(int id) const {
        for (const MenuWidget& w : menu->items())
            if (w.id == id) return &w;
        return nullptr;
    }
    void click_item(int id) {
        const MenuWidget* w = item(id);
        goc::platform::InputFrame in;
        if (w == nullptr) return;
        in.clicked = true;
        in.click_x = static_cast<float>(w->rect.x + w->rect.w / 2);
        in.click_y = static_cast<float>(w->rect.y + w->rect.h / 2);
        in.mouse_x = in.click_x;
        in.mouse_y = in.click_y;
        step(in);
    }
};

// ---- rig ---------------------------------------------------------
struct RRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    CueLog cues;
    std::unique_ptr<MsgReader> reader;
    RRig() {
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_w51l56_rd").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        reader = std::make_unique<MsgReader>(*ctx, cues);
        reader->inbox.open = true;
        reader->inbox.x = 100.0f;
        reader->inbox.y = 50.0f;
    }
    // Slot n centre at S = 1: x 104 + 24n + 12, y 50 + 21 + 12.
    static float sx(int n) { return 104.0f + 24.0f * static_cast<float>(n) + 12.0f; }
    static constexpr float kSy = 83.0f;
    MsgReader::TipReq req(float x, float y, bool glide = false) {
        MsgReader::TipReq r;
        reader->hover_code(1, x, y, {glide, false, false}, r);
        return r;
    }
    void frame(float x, float y, bool top = true, std::uint32_t now = 5000) {
        reader->hover_frame(1, x, y, top, {}, now);
    }
};

}  // namespace

// The key is gone from the platform; only QA asks for a frame dump.
GOC_TEST(w51_372_frame_shot_only_for_qa) {
    using goc::game::frame_shot_wanted;
    EXPECT(!frame_shot_wanted(0, true, 99.0, false));    // no --shot-after
    EXPECT(!frame_shot_wanted(5, false, 99.0, false));   // not in game
    EXPECT(!frame_shot_wanted(5, true, 4.9, false));     // not yet
    EXPECT(frame_shot_wanted(5, true, 5.0, false));
    EXPECT(!frame_shot_wanted(5, true, 9.0, true));      // once
}

// (0x635480 @0x6354C2): Menu Buttons frame 10 at (9, 434), 57x20.
GOC_TEST(w51_379_mmx_badge_frame10_at_9_434) {
    Rig r("badge");
    r.step({});
    const MenuWidget* b = nullptr;
    for (const MenuWidget& w : r.menu->items())
        if (w.decor && w.art_frame == 10) b = &w;
    EXPECT(b != nullptr);
    if (b) {
        const goc::game::ui::PageSpace ps =
            goc::game::ui::canvas_space(r.fb.w, r.fb.h);
        EXPECT_EQ(b->rect.x, ps.X(9));
        EXPECT_EQ(b->rect.y, ps.Y(434));
    }
    r.menu->state.mmx_badge = false;
    r.step({});
    for (const MenuWidget& w : r.menu->items())
        EXPECT(!(w.decor && w.art_frame == 10));
}

// (0x63C090 +1749 / Restore / Cancel): live, SP_MMX written at once,
// the badge stays latched.
GOC_TEST(fixes_menu_toggle_persist_cancel_defaults) {
    Rig r("fixes");
    r.menu->state.page = MenuPage::AdvancedOptions;
    r.step({});
    EXPECT(!r.menu->state.opt_fix_bugs);
    const auto* t = r.item(kIdFixOriginalBugs);
    EXPECT(t && t->enabled && t->art_frame == 14);
    r.click_item(kIdFixOriginalBugs);
    EXPECT(r.menu->state.opt_fix_bugs);
    EXPECT_EQ(goc::game::Settings(r.settings->path()).get_int("SP_FIX_ORIGINAL_BUGS", 0), 1);
    r.click_item(kIdPageCancel);
    EXPECT(!r.menu->state.opt_fix_bugs);
    EXPECT_EQ(r.settings->get_int("SP_FIX_ORIGINAL_BUGS", 1), 0);
    r.menu->state.page = MenuPage::AdvancedOptions;
    r.step({});
    r.click_item(kIdFixOriginalBugs);
    r.click_item(kIdRestoreDefaults);
    EXPECT(!r.menu->state.opt_fix_bugs);
    EXPECT_EQ(r.settings->get_int("SP_FIX_ORIGINAL_BUGS", 1), 0);
}

GOC_TEST(w51_379_mmx_toggle_live_cancel_restore) {
    Rig r("toggle");
    r.menu->state.page = MenuPage::AdvancedOptions;
    r.menu->state.bk_mmx = true;
    r.step({});
    const MenuWidget* t = r.item(kIdTogMmx);
    EXPECT(t != nullptr && t->enabled && t->art_frame == 13);
    r.click_item(kIdTogMmx);
    EXPECT_EQ(r.settings->get_int("SP_MMX", 1), 0);
    EXPECT(!r.menu->state.opt_mmx);
    t = r.item(kIdTogMmx);
    EXPECT(t != nullptr && t->art_frame == 14);
    r.click_item(kIdRestoreDefaults);
    EXPECT_EQ(r.settings->get_int("SP_MMX", 1), 1);
    EXPECT(r.menu->state.opt_mmx);
    r.click_item(kIdTogMmx);
    EXPECT_EQ(r.settings->get_int("SP_MMX", 1), 0);
    r.click_item(kIdPageCancel);   // restores the page-entry snapshot (1)
    EXPECT_EQ(r.settings->get_int("SP_MMX", 1), 1);
}

GOC_TEST(w51_379_badge_latched_not_live) {
    Rig r("latch");
    r.menu->state.page = MenuPage::AdvancedOptions;
    r.step({});
    r.click_item(kIdTogMmx);
    EXPECT_EQ(r.settings->get_int("SP_MMX", 1), 0);
    // A second screen in the same process still shows the badge (latched at
    // the first build, dword_7A45C8).
    Rig r2("latch2");
    r2.step({});
    bool badge = false;
    for (const MenuWidget& w : r2.menu->items())
        if (w.decor && w.art_frame == 10) badge = true;
    EXPECT(badge);
}

// (0x635480 @0x635857-@0x635927): sizes 0x5D394 / 0x8FF1A.
GOC_TEST(w51_379_ics_check_sizes) {
    const fs::path root = goctest::temp_fixture_dir("goc_w51l56_ics");
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto put = [&](const char* dir, std::uintmax_t n) {
        const fs::path d = root / "Graphics" / "Interface" / dir;
        fs::create_directories(d, ec);
        std::ofstream f(d / "LieutenantsRightScreen.spr", std::ios::binary);
        std::string blob(static_cast<std::size_t>(n), 'x');
        f.write(blob.data(), static_cast<std::streamsize>(blob.size()));
    };
    put("640", goc::game::ui::kIcsSize640);
    put("800", goc::game::ui::kIcsSize800);
    goc::platform::Vfs vfs{root.string()};
    EXPECT(goc::game::ui::ics_sprite_problem(vfs).empty());
    put("800", goc::game::ui::kIcsSize800 + 1);
    EXPECT_EQ(goc::game::ui::ics_sprite_problem(vfs),
              std::string("Sprite files have not been updated correctly, "
                          "Please contact MPlayer."));
    put("800", goc::game::ui::kIcsSize800);
    put("640", goc::game::ui::kIcsSize640 - 1);
    EXPECT(!goc::game::ui::ics_sprite_problem(vfs).empty());
    fs::remove(root / "Graphics" / "Interface" / "640" /
               "LieutenantsRightScreen.spr", ec);
    EXPECT(goc::game::ui::ics_sprite_problem(vfs).empty());   // missing: skipped
    // The stock install passes silently (no box on the stock rig).
    Rig r("ics");
    r.menu->ics_check();
    EXPECT_EQ(r.boxes, 0);
}

// (0x69BC30): strip rows test the PREVIOUS frame's code.
GOC_TEST(w51_380_reader_strip_caption_rows) {
    RRig r;
    // slot 100 twice: row 89
    EXPECT_EQ(r.req(RRig::sx(0), RRig::kSy).row, 89);
    r.frame(RRig::sx(0), RRig::kSy);
    EXPECT_EQ(r.req(RRig::sx(0), RRig::kSy).row, 89);
    // 104 twice (prev 104): 540
    r.frame(RRig::sx(4), RRig::kSy);
    EXPECT_EQ(r.req(RRig::sx(4), RRig::kSy).row, 540);
    // 103 then 104: 93 on the first frame, 540 on the second
    RRig q;
    q.frame(RRig::sx(3), RRig::kSy);
    EXPECT_EQ(q.req(RRig::sx(4), RRig::kSy).row, 93);
    q.frame(RRig::sx(4), RRig::kSy);
    EXPECT_EQ(q.req(RRig::sx(4), RRig::kSy).row, 540);
    // 104 then 103: 539 on the first frame
    q.frame(RRig::sx(4), RRig::kSy);
    EXPECT_EQ(q.req(RRig::sx(3), RRig::kSy).row, 539);
    // anchor: slot x, strip bottom + 15
    const auto a = q.req(RRig::sx(2), RRig::kSy);
    EXPECT_EQ(a.ax, 100 + 4 + 48);
    EXPECT_EQ(a.ay, 50 + 21 + 24 + 15);
    // glide latch set: no strip request
    EXPECT_EQ(q.req(RRig::sx(2), RRig::kSy, true).row, 0);
}

GOC_TEST(w51_380_reader_bar_caption_rows_and_anchors) {
    RRig r;
    r.frame(RRig::sx(0), 100.0f);   // reader is the hovered window
    const float by = 50 + 45 + 91 + 5.0f;
    const float cx0 = 104.0f;
    const auto at = [&](int dx) { return r.req(cx0 + static_cast<float>(dx), by); };
    EXPECT_EQ(at(5).row, 71);
    EXPECT_EQ(at(30).row, 73);
    EXPECT_EQ(at(50).row, 74);
    EXPECT_EQ(at(50).ax, 104 + 24);   // 410 anchors at 409's x
    EXPECT_EQ(at(75).row, 72);
    EXPECT_EQ(at(75).ax, 104 + 72);
    EXPECT_EQ(at(200).row, 75);
    EXPECT_EQ(at(225).row, 76);
    EXPECT_EQ(at(225).ax, 104 + 216);
    EXPECT_EQ(at(5).ay, 50 + 21 + 24 + 91 + 24 + 15);
    EXPECT_EQ(at(120).row, 0);        // the counter gap
    // not hovered window: the bar asks nothing
    r.frame(RRig::sx(0), 100.0f, false);
    EXPECT_EQ(at(5).row, 0);
}

GOC_TEST(w51_380_reader_tip_clock) {
    RRig r;
    r.frame(RRig::sx(0), RRig::kSy, true, 5000);
    EXPECT_EQ(r.reader->tip_clock().shown, 0);
    r.frame(RRig::sx(0), RRig::kSy, true, 5999);
    EXPECT_EQ(r.reader->tip_clock().shown, 0);
    r.frame(RRig::sx(0), RRig::kSy, true, 6001);
    EXPECT_EQ(r.reader->tip_clock().shown, 89);
}

// (0x69C5A0 @0x69C6E0): the eye needs both coordinates >= 0.
GOC_TEST(w51_380_reader_eye_bounds) {
    RRig r;
    r.reader->inbox.mute_all = true;
    r.reader->enqueue(0, "a", "b", 5, -1);
    r.reader->open_on_category(0);
    EXPECT_EQ(r.reader->bar_state(goc::game::ui::kRdNavId0 + 4), 2);
    r.reader->enqueue(0, "c", "d", 5, 6);
    r.reader->open_on_category(0);
    EXPECT_EQ(r.reader->bar_state(goc::game::ui::kRdNavId0 + 4), 0);
}

// ---- (0x636EF0 / 0x644780): the name EDIT controls -----------------
namespace {
void goto_details(Rig& r) {
    r.menu->state.page = MenuPage::ChangeDetails;
    r.step({});
}
void press_page(Rig& r, int px, int py) {
    const goc::game::ui::PageSpace ps =
        goc::game::ui::canvas_space(r.fb.w, r.fb.h);
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = static_cast<float>(ps.X(px));
    in.click_y = static_cast<float>(ps.Y(py));
    in.mouse_x = in.click_x;
    in.mouse_y = in.click_y;
    r.step(in);
}
}  // namespace

GOC_TEST(w51_377_name_edit_rects_0x636EF0) {
    Rig r("rects");
    goto_details(r);
    const goc::game::ui::PageSpace ps =
        goc::game::ui::canvas_space(r.fb.w, r.fb.h);
    const int ids[3] = {kIdEditFirst, kIdEditNick, kIdEditLast};
    const int ys[3] = {228, 270, 312};
    for (int i = 0; i < 3; ++i) {
        const MenuWidget* w = r.item(ids[i]);
        EXPECT(w != nullptr && w->edit);
        if (!w) continue;
        EXPECT_EQ(w->rect.x, ps.X(272));
        EXPECT_EQ(w->rect.y, ps.Y(ys[i]));
        EXPECT_EQ(w->rect.w, ps.X(272 + 96) - ps.X(272));
    }
}

GOC_TEST(w51_377_edit_click_outside_old_rect) {
    Rig r("oldrect");
    goto_details(r);
    press_page(r, 250, 237);   // inside the old 240-x rect only
    EXPECT_EQ(r.menu->state.focus_id, 0);
    press_page(r, 280, 236);
    EXPECT_EQ(r.menu->state.focus_id, static_cast<int>(kIdEditFirst));
}

GOC_TEST(w51_377_enter_and_background_keep_focus) {
    Rig r("enter");
    goto_details(r);
    press_page(r, 280, 236);
    goc::platform::InputFrame e;
    e.enter = true;
    r.step(e);
    EXPECT_EQ(r.menu->state.focus_id, static_cast<int>(kIdEditFirst));
    press_page(r, 600, 200);   // hits no widget
    EXPECT_EQ(r.menu->state.focus_id, static_cast<int>(kIdEditFirst));
}

GOC_TEST(w51_377_button_click_moves_focus) {
    Rig r("btnfocus");
    goto_details(r);
    press_page(r, 280, 236);
    EXPECT_EQ(r.menu->state.focus_id, static_cast<int>(kIdEditFirst));
    r.click_item(kIdSwatch0 + 1);
    EXPECT_EQ(r.menu->state.focus_id, 0);
    EXPECT_EQ(r.menu->state.colour, 1);
}
