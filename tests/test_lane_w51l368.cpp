// L368 (ui_menu_modes): the Load page model.
//  0x648C40 slot scan, 0x6399B0 page build, 0x63C090 page-10 input, 0x6495F0 description.
#include <array>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "game/app_context.h"
#include "game/display_modes.h"
#include "game/menu_catalog.h"
#include "game/page_transitions.h"
#include "game/ui/menu_screen.h"
#include "platform/audio/audio.h"
#include "platform/short_date.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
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
    std::vector<std::string> picks;

    Rig() {
        const fs::path ini = fs::path(goctest::temp_fixture_dir("goc_w51l368_menu").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        menu = std::make_unique<ui::MenuScreen>(*ctx, catalog, transitions, display, audio, cues,
                                                hof, hof_highlight);
        menu->set_double_click(500, 4, 4);
        menu->hooks.start = [this](const std::string& p) { picks.push_back(p); };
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
    void idle(int frames) {
        for (int i = 0; i < frames; ++i) step({});
    }
    void settle() {
        for (int i = 0; i < 300 && transitions.active(); ++i) step({});
        step({});
    }
    const ui::MenuWidget* widget(int id) {
        for (const ui::MenuWidget& w : menu->items())
            if (w.id == id) return &w;
        return nullptr;
    }
    // A press at the centre of widget `id` (false = not laid out).
    bool press(int id) {
        step({});
        const ui::MenuWidget* w = widget(id);
        if (!w) return false;
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = static_cast<float>(w->rect.x + w->rect.w / 2);
        in.click_y = in.mouse_y = static_cast<float>(w->rect.y + w->rect.h / 2);
        step(in);
        return true;
    }
};

// A scratch working directory (the saves\ vault is cwd-relative).
struct ScratchCwd {
    fs::path old;
    explicit ScratchCwd(const std::string& tag) : old(fs::current_path()) {
        const fs::path d = goctest::temp_fixture_dir("goc_w51l368_" + tag);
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
void touch(const std::string& rel, const std::string& body = "x") {
    std::ofstream(rel, std::ios::binary) << body;
}

std::string date_of(const std::string& rel) {
    std::error_code ec;
    const auto ft = fs::last_write_time(rel, ec);
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return goc::platform::short_date(std::chrono::system_clock::to_time_t(sys));
}

const goc::game::MenuCatalog::LoadSlot* slot_of(const goc::game::MenuCatalog& c, int slot) {
    for (const auto& s : c.load_slots)
        if (s.slot == slot) return &s;
    return nullptr;
}

std::array<std::uint8_t, 40> blob_of(int type, std::int32_t blocks, std::int32_t wealth,
                                     std::int32_t weeks, int eco, int opp) {
    std::array<std::uint8_t, 40> b{};
    b[0] = static_cast<std::uint8_t>(type);
    std::memcpy(b.data() + 4, &blocks, 4);
    std::memcpy(b.data() + 8, &wealth, 4);
    std::memcpy(b.data() + 12, &weeks, 4);
    b[0x14] = static_cast<std::uint8_t>(eco);
    b[0x15] = static_cast<std::uint8_t>(opp);
    return b;
}

}  // namespace

// 0x648C40: one row per slot 1..12, in slot order, packed; name = the file name up to its
// last '.', date = the file's short date. Rows are tied to the slot's extension, not to the file
// system's order: b.03 loses to a.03 (the first in name order), x.gocsave is no slot file at all.
GOC_TEST(w51_368_load_slots_one_per_slot_in_slot_order) {
    ScratchCwd cwd("slots");
    touch("saves/b.03");
    touch("saves/a.03");
    touch("saves/z.01");
    touch("saves/Week 4.011");
    touch("saves/x.gocsave");
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::MenuCatalog c{vfs, "Scene1"};
    EXPECT(c.load_slots.size() <= 12);
    EXPECT_EQ(c.load_slots.size(), c.load_entries.size());
    int prev = 0;
    for (const auto& s : c.load_slots) {
        EXPECT(s.slot > prev);   // packed, slot order
        prev = s.slot;
    }
    const auto* s1 = slot_of(c, 1);
    const auto* s3 = slot_of(c, 3);
    const auto* s11 = slot_of(c, 11);
    EXPECT(s1 && s3 && s11);
    if (!s1 || !s3 || !s11) return;
    EXPECT(s1->native && s1->name == "z" && s1->token() == "gocsave:z.01");
    EXPECT(s3->native && s3->name == "a" && s3->token() == "gocsave:a.03");
    EXPECT(s11->native && s11->name == "Week 4" && s11->token() == "gocsave:Week 4.011");
    EXPECT_EQ(s1->date, date_of("saves/z.01"));
    // 0x6399B0 L72: "[%s] - %s".
    EXPECT_EQ(c.display_name("gocsave:z.01"), "[" + date_of("saves/z.01") + "] - z");
    EXPECT_EQ(c.display_name("gocsave:Week 4.011"), "[" + date_of("saves/Week 4.011") + "] - Week 4");
    for (const std::string& t : c.load_entries) EXPECT(t != "gocsave:x.gocsave" && t != "gocsave:b.03");
}

// A slot saves\ has no file for takes the install's Saved Games\ file (the recode's two-folder
// consequence of the %APPDATA% move): "save:" rows, the first file of the slot's extension.
GOC_TEST(w51_368_load_slot_falls_back_to_install_saved_games) {
    ScratchCwd cwd("fallback");
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    const auto dir = vfs.resolve("Saved Games");
    if (!dir) { std::printf("  (skipped: no install Saved Games)\n"); return; }
    goc::game::MenuCatalog c{vfs, "Scene1"};
    for (const auto& s : c.load_slots) {
        EXPECT(!s.native);
        EXPECT_EQ(fs::path(s.file).extension().string(), ".0" + std::to_string(s.slot));
        EXPECT(c.display_name(s.token()).rfind("[", 0) == 0);
    }
    touch("saves/own.05");
    c.rescan_load_slots();
    const auto* s5 = slot_of(c, 5);
    EXPECT(s5 && s5->native && s5->token() == "gocsave:own.05");
    for (const auto& s : c.load_slots)
        if (s.slot != 5) EXPECT(!s.native);
}

// 0x6495F0: the exact strings.
GOC_TEST(w51_368_load_description_texts) {
    using goc::game::load_slot_description;
    const auto d0 = blob_of(0, 0, 0, 0, 0, 0);
    EXPECT_EQ(load_slot_description(&d0), "Normal length game.\nEconomy=Weak\nOpponents=Passive");
    const auto d1 = blob_of(1, 40, 0, 0, 1, 1);
    EXPECT_EQ(load_slot_description(&d1),
              "Short game. The winner will be the first Gang Leader to control 40 blocks.\n"
              "Economy=Normal\nOpponents=Normal");
    const auto d2 = blob_of(2, 0, 100000, 0, 2, 2);
    EXPECT_EQ(load_slot_description(&d2),
              "Short game. The winner will be the first Gang Leader to possess $100,000 of assets.\n"
              "Economy=Strong\nOpponents=Aggressive");
    const auto d3 = blob_of(3, 0, 0, 52, 7, 3);
    EXPECT_EQ(load_slot_description(&d3),
              "Short game. The winner will be the most powerful Gang Leader after 52 game weeks.\n"
              "Economy=Strong\nOpponents=Random");
    const auto d9 = blob_of(9, 0, 0, 0, 0, 9);   // > 3: nothing for the type (retail: uninitialised)
    EXPECT_EQ(load_slot_description(&d9), "\nEconomy=Weak\nOpponents=Random");
    EXPECT_EQ(load_slot_description(nullptr), "");
}

// 0x5F1020 / 0x5F11C0: the FIRST section tagged 25, 40 bytes only when the section holds them.
GOC_TEST(w51_368_retail_section25_blob) {
    goc::data::Section other;
    other.id = 3;
    other.data.assign(100, 0xEE);
    goc::data::Section a;
    a.id = 25;
    for (int i = 0; i < 44; ++i) a.data.push_back(static_cast<std::uint8_t>(i));
    goc::data::Section b;
    b.id = 25;
    b.data.assign(40, 0x77);
    const auto info = goc::data::peek_retail_save({other, a, b});
    EXPECT(info.settings_blob.has_value());
    if (info.settings_blob) {
        EXPECT((*info.settings_blob)[0] == 0 && (*info.settings_blob)[39] == 39);
    }
    a.data.resize(39);   // a short first section: retail's read fails (it does not fall to the next)
    EXPECT(!goc::data::peek_retail_save({other, a, b}).settings_blob.has_value());
    EXPECT(!goc::data::peek_retail_save({other}).settings_blob.has_value());
}

// GOCS v189: the header's victory block rebuilds blob +0 / +4 / +8 / +0xC / +0x14 / +0x15; a pre-v189
// image has none (the description is empty, retail's failed read).
GOC_TEST(w51_368_gocs_header_settings_blob_round_trip) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) { std::printf("  (skipped: no install)\n"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(goc::data::decompress(raw), secs);
    goc::core::World w;
    EXPECT(w.load(secs));
    goc::core::VictoryInfo v = w.victory();
    v.type = 2;
    v.target_blocks = 33;
    v.target_assets = 250000;
    v.target_weeks = 77;
    v.economy_strength = 2;
    w.set_victory(v);
    w.set_opponents_ai(2);
    const std::string tmp = goctest::temp_fixture("goc_w51l368_blob");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    std::array<std::uint8_t, 40> b{};
    EXPECT(goc::core::peek_settings_blob(tmp, &b));
    EXPECT_EQ(goc::game::load_slot_description(&b),
              std::string("Short game. The winner will be the first Gang Leader to possess $250,000 "
                          "of assets.\nEconomy=Strong\nOpponents=Aggressive"));
    EXPECT(goc::core::current_save_version() >= 189u);
    // The old file: same body, the v189 block excised.
    std::ifstream g(tmp, std::ios::binary);
    std::vector<char> img{std::istreambuf_iterator<char>(g), std::istreambuf_iterator<char>()};
    g.close();
    EXPECT(goctest::downgrade_gocs_image(img, 161));
    std::ofstream(tmp, std::ios::binary | std::ios::trunc)
        .write(img.data(), static_cast<std::streamsize>(img.size()));
    EXPECT(!goc::core::peek_settings_blob(tmp, &b));
    std::error_code ec;
    fs::remove(tmp, ec);
    EXPECT(!goc::core::peek_settings_blob(tmp, &b));   // a missing file
}

// Every listed slot is a live row and Load Game turns on with any selection, whatever the file holds;
// an unreadable file's description is empty (0x6495F0, 0x63C090 L1777).
GOC_TEST(w51_368_load_description_empty_when_unreadable) {
    ScratchCwd cwd("unreadable");
    touch("saves/junk.01", "not a save at all");
    Rig r;
    r.menu->state.page = MenuPage::LoadGame;
    r.step({});
    const auto* row = r.widget(ui::menu_id::kIdListBase);
    EXPECT(row && row->enabled);
    const auto* load = r.widget(ui::menu_id::kIdPagePrimary);
    EXPECT(load && !load->enabled);   // nothing selected yet (0x6399B0 L45)
    EXPECT(r.press(ui::menu_id::kIdListBase));
    r.step({});
    EXPECT_EQ(r.menu->state.sel, 0);
    load = r.widget(ui::menu_id::kIdPagePrimary);
    EXPECT(load && load->enabled);
    EXPECT_EQ(r.catalog.load_description("gocsave:junk.01"), "");
    EXPECT_EQ(r.catalog.load_description("gocsave:no_such_file.02"), "");
    EXPECT_EQ(r.catalog.load_description("save:no_such_slot.03"), "");
}

// LBN_DBLCLK: a second press on the row inside the OS double-click time and rectangle loads; past
// the time (or off the row) it only selects.
GOC_TEST(w51_368_load_row_double_click_window) {
    ScratchCwd cwd("dbl");
    touch("saves/one.01");
    touch("saves/two.02");
    Rig r;
    r.menu->state.page = MenuPage::LoadGame;
    r.step({});
    const int row0 = ui::menu_id::kIdListBase, row1 = ui::menu_id::kIdListBase + 1;
    EXPECT(r.press(row0));
    EXPECT_EQ(r.menu->state.sel, 0);
    r.idle(40);   // 0.67 s > 500 ms
    EXPECT(r.press(row0));
    r.settle();
    EXPECT(r.picks.empty());   // only a selection
    EXPECT_EQ(r.menu->state.sel, 0);
    // A different row inside the time: a selection of that row.
    r.idle(40);
    EXPECT(r.press(row0));
    EXPECT(r.press(row1));
    r.settle();
    EXPECT(r.picks.empty());
    EXPECT_EQ(r.menu->state.sel, 1);
    // The same row inside the time starts its file - whatever it holds.
    EXPECT(r.press(row1));
    r.settle();
    EXPECT_EQ(r.picks.size(), static_cast<std::size_t>(1));
    EXPECT(!r.picks.empty() && r.picks.back() == "gocsave:two.02");
}

// 0x635480 @0x6355E1: the main menu's Load Game is enabled iff the slot count (+0x1028) is non-zero.
GOC_TEST(w51_368_menu_load_gate_counts_slots) {
    ScratchCwd cwd("gate");
    Rig r;
    r.catalog.load_slots.clear();
    r.catalog.load_entries.clear();
    r.step({});
    const auto* lg = r.widget(ui::menu_id::kIdLoadGame);
    EXPECT(lg && !lg->enabled);
    touch("saves/some.07");
    r.catalog.rescan_load_slots();
    r.step({});
    lg = r.widget(ui::menu_id::kIdLoadGame);
    EXPECT(lg && lg->enabled);
}

// 0x634B20 @0x634D7C: the scan runs at the menu's entry; opening the Load page (0x6399B0) only reads
// the arrays, so a file written meanwhile is not listed until the next entry.
GOC_TEST(w51_368_load_scan_runs_on_menu_entry_not_page_entry) {
    ScratchCwd cwd("entry");
    touch("saves/first.04");
    Rig r;
    EXPECT(slot_of(r.catalog, 4) != nullptr);
    touch("saves/late.06");
    EXPECT(r.press(ui::menu_id::kIdLoadGame));
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::LoadGame);
    EXPECT(slot_of(r.catalog, 6) == nullptr);
    r.catalog.rescan_load_slots();   // app.cpp's menu entry
    EXPECT(slot_of(r.catalog, 6) != nullptr);
}
