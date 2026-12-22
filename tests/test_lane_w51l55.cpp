// L55 (ui_menu_modes): menu / session pins.
//  Warm session / Continue    (0x72C570, 0x648C40, 0x63C090 @0x63C147)
//  Verdict banner R/G         (0x72C570, 0x72C910, 0x5E4500 L242)
//  Briefing ESC hint          (0x63BD00, 0x7301E0 L161)
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/app_context.h"
#include "game/display_modes.h"
#include "game/input_router.h"
#include "game/menu_catalog.h"
#include "game/outcome_flow.h"
#include "game/page_transitions.h"
#include "game/ui/menu_screen.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace ui = goc::game::ui;
using goc::game::MenuPage;

namespace {

struct Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    rev3::CueLog cues;
    goc::game::MenuCatalog catalog{vfs, "Scene1"};
    goc::game::PageTransitions transitions;
    goc::game::DisplayModes display;
    goc::platform::AudioSystem audio;
    std::vector<goc::game::HofRecord> hof;
    int hof_highlight = -1;
    std::unique_ptr<ui::MenuScreen> menu;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;

    Rig() {
        const fs::path ini = fs::path(goctest::temp_fixture_dir("goc_w51l55_menu").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        menu = std::make_unique<ui::MenuScreen>(*ctx, catalog, transitions, display, audio, cues,
                                                hof, hof_highlight);
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    }
    void step(const goc::platform::InputFrame& in) {
        goc::game::FrameContext fc{fb, cam, 2, sel};
        transitions.tick(1.0 / 60.0);
        if (transitions.at_black()) {
            if (std::function<void()> swap = transitions.take_pending()) swap();
            transitions.begin_in(5, 0);
        }
        goc::platform::InputFrame f = in;
        transitions.filter_input(f);
        menu->tick(1.0 / 60.0);
        menu->layout(fc);
        menu->update(fc, f);
    }
    void settle() {
        for (int i = 0; i < 300 && transitions.active(); ++i) step({});
        step({});
    }
};

// Run `fn` inside a scratch working directory (the saves\ vault is cwd-relative).
struct ScratchCwd {
    fs::path old;
    explicit ScratchCwd(const std::string& tag) : old(fs::current_path()) {
        const fs::path d = goctest::temp_fixture_dir("goc_w51l55_" + tag);
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d / "saves", ec);
        fs::current_path(d, ec);
    }
    ~ScratchCwd() {
        std::error_code ec;
        fs::current_path(old, ec);
    }
};
void touch(const std::string& rel) { std::ofstream(rel, std::ios::binary) << "x"; }

}  // namespace

// ---- ---------------------------------------------------------------------------

// 0x648C40: only the slot-12 file ("*.012") is Continue's target; a newer
// "Week 4.011" never wins, and a vault with only .011 files leaves Continue disabled.
GOC_TEST(w51_364_continue_targets_slot12_only) {
    ScratchCwd cwd("cont12");
    touch("saves/Week 3.012");
    touch("saves/Week 4.011");
    {
        goc::platform::Vfs vfs{GOC_GAME_ROOT};
        goc::game::MenuCatalog cat{vfs, "Scene1"};
        EXPECT(cat.continue_target == "saves/Week 3.012");
        EXPECT(cat.continue_enabled());
    }
    std::error_code ec;
    fs::remove("saves/Week 3.012", ec);
    {
        goc::platform::Vfs vfs{GOC_GAME_ROOT};
        goc::game::MenuCatalog cat{vfs, "Scene1"};
        EXPECT(cat.continue_target.empty());
        EXPECT(!cat.continue_enabled());
    }
}

// 0x634B20 @0x634D7C: every shell entry rescans; a .012 written after the catalog was built
// enables Continue once rescan_continue() runs (and not before).
GOC_TEST(w51_364_rescan_on_menu_entry) {
    ScratchCwd cwd("rescan");
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::MenuCatalog cat{vfs, "Scene1"};
    EXPECT(!cat.continue_enabled());
    touch("saves/Week 7.012");
    EXPECT(!cat.continue_enabled());
    cat.rescan_continue();
    EXPECT(cat.continue_enabled());
}

// The install's "Saved Games\" (retail format) is a Load Game concern, never Continue's.
GOC_TEST(w51_364_continue_ignores_install_saves) {
    ScratchCwd cwd("continst");
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::MenuCatalog cat{vfs, "Scene1"};
    EXPECT(cat.continue_target.empty());
    Rig r;
    r.step({});
    const ui::MenuWidget* cont = nullptr;
    for (const ui::MenuWidget& w : r.menu->items())
        if (w.id == ui::menu_id::kIdContinue) cont = &w;
    EXPECT(cont != nullptr);
    if (cont) EXPECT(!cont->enabled);
}

// 0x63C090 / 0x63BD00 / 0x69F1E0 read no Escape: no shell page backs out on it.
GOC_TEST(w51_364_menu_esc_never_resumes) {
    Rig r;
    r.step({});
    goc::platform::InputFrame esc;
    esc.escape = true;
    const MenuPage pages[] = {MenuPage::NewGame, MenuPage::LoadGame, MenuPage::Tutorials,
                              MenuPage::HallOfFame, MenuPage::Main};
    for (const MenuPage p : pages) {
        r.menu->state.page = p;
        r.step(esc);
        r.settle();
        EXPECT(r.menu->state.page == p);
    }
}

// ---- ---------------------------------------------------------------------------

// No R / G restart keys on the street: retail's only reader of DIK 0x13 / 0x22 is the book's
// A+R+T chord (0x5E4500 L242).
GOC_TEST(w51_365_no_restart_keys) {
    goc::platform::InputFrame in;
    in.text = "rRgG";
    const goc::game::ActionFrame af = goc::game::ActionFrame::route(in);
    int street = 0;
    for (const goc::game::ActionEvent& e : af.events())
        if (e.ctx & goc::game::kCtxStreet) ++street;
    EXPECT_EQ(street, 0);
}

// 0x72C570: cases 2..15 -> the reel names; the follow-up is the stem + "0.smk".
GOC_TEST(w51_365_outcome_reels) {
    using goc::core::Outcome;
    using namespace goc::game;
    EXPECT_EQ(std::string(outcome_reel(Outcome::None)), std::string());
    EXPECT_EQ(std::string(outcome_reel(Outcome::Aborted)), std::string());
    EXPECT_EQ(std::string(outcome_reel(Outcome::WinMayor)), std::string("Video/CUT/become mayor.smk"));
    EXPECT_EQ(outcome_followup_reel(Outcome::LoseChair), std::string("Video/CUT/chair0.smk"));
    EXPECT_EQ(outcome_followup_reel(Outcome::None), std::string());
    int named = 0;
    for (int o = 2; o <= 15; ++o)
        if (outcome_reel(static_cast<Outcome>(o))[0]) ++named;
    EXPECT_EQ(named, 14);
}

// ---- ---------------------------------------------------------------------------

// 0x63BD00: the buttons need a live narration handle that has stopped.
GOC_TEST(w51_366_brief_gate_predicate) {
    EXPECT(!ui::brief_gate(false, false));   // no handle (sound off / missing WAV): never
    EXPECT(!ui::brief_gate(false, true));
    EXPECT(!ui::brief_gate(true, true));     // still talking
    EXPECT(ui::brief_gate(true, false));     // drained
}

// 0x7301E0 returns 0 without writing the handle when no voice can start (headless: no device).
GOC_TEST(w51_366_voice_start_reports_failure) {
    goc::platform::AudioSystem a;
    goc::platform::SoundBuffer b;
    EXPECT(!a.voice_start(b));
}

// With no narration the slide shows no buttons however long it waits.
GOC_TEST(w51_366_no_voice_no_buttons) {
    Rig r;
    r.menu->state.page = MenuPage::Briefing;
    r.menu->state.brief_armed = false;
    for (int i = 0; i < 120; ++i) r.step({});
    EXPECT(!r.menu->state.brief_armed);
    for (const ui::MenuWidget& w : r.menu->items()) EXPECT(w.id != ui::menu_id::kIdBriefNext);
}
