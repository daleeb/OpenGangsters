// Lane MAN1 (OpenGangsters, user request 2026-12-01; no retail counterpart):
// F9 opens the player's own Manual.pdf from the game folder (game/manual.h).
// Nothing here opens a viewer: every opener is guarded or given a fake open.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "game/app.h"
#include "game/input_router.h"
#include "game/manual.h"
#include "game/ui/book/book_state.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::Action;
using goc::game::ActionFrame;
using goc::game::ManualOpener;
using goc::platform::InputFrame;
using goc::platform::Key;

namespace {

fs::path fresh_dir(const char* tag) {
    const fs::path d = goctest::temp_fixture_dir(std::string("goc_man1_") + tag);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}
void put(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
}
void drop(const fs::path& d) {
    std::error_code ec;
    fs::remove_all(d, ec);
}
bool contains(const std::string& s, const std::string& part) {
    return s.find(part) != std::string::npos;
}
ActionFrame route_keys(std::vector<Key> keys) {
    InputFrame in;
    in.keys = std::move(keys);
    return ActionFrame::route(in);
}

}  // namespace

// ---- the URL builder --------------------------------------------------------

GOC_TEST(man1_file_url_windows_paths) {
    using goc::game::manual_file_url;
    // The GOG default: spaces and parentheses escaped, the drive kept.
    EXPECT_EQ(manual_file_url("C:\\Program Files (x86)\\GOG.com\\Gangsters\\Manual.pdf", true),
              std::string("file:///C:/Program%20Files%20%28x86%29/GOG.com/Gangsters/Manual.pdf"));
    // Forward slashes and a lower-case drive read the same way.
    EXPECT_EQ(manual_file_url("d:/Games/Gangsters/Manual.pdf", true),
              std::string("file:///d:/Games/Gangsters/Manual.pdf"));
    // Non-ASCII stays raw on Windows (ShellExecuteW gets the characters).
    EXPECT_EQ(manual_file_url("C:\\Jeux\\Caf\xC3\xA9 Gangsters\\Manual.pdf", true),
              std::string("file:///C:/Jeux/Caf\xC3\xA9%20Gangsters/Manual.pdf"));
    // Every other ASCII byte a URL could misread is escaped.
    EXPECT_EQ(manual_file_url("C:\\a#b%c&d+e,f;g=h'i!j@k$l[m]n{o}p^q`r\\Manual.pdf", true),
              std::string("file:///C:/a%23b%25c%26d%2Be%2Cf%3Bg%3Dh%27i%21j%40k%24l%5Bm%5Dn%7Bo%7Dp%5Eq%60r/Manual.pdf"));
    // Unreserved characters stay.
    EXPECT_EQ(manual_file_url("C:\\a-b.c_d~e\\Manual.pdf", true),
              std::string("file:///C:/a-b.c_d~e/Manual.pdf"));
    // A share: the host follows file:// directly; the extended prefixes drop.
    EXPECT_EQ(manual_file_url("\\\\nas\\games\\Gangsters\\Manual.pdf", true),
              std::string("file://nas/games/Gangsters/Manual.pdf"));
    EXPECT_EQ(manual_file_url("\\\\?\\C:\\G\\Manual.pdf", true),
              std::string("file:///C:/G/Manual.pdf"));
    EXPECT_EQ(manual_file_url("\\\\?\\UNC\\nas\\g\\Manual.pdf", true),
              std::string("file://nas/g/Manual.pdf"));
    // A colon past the drive is escaped (an NTFS stream name).
    EXPECT_EQ(manual_file_url("C:\\G\\Manual.pdf:x", true),
              std::string("file:///C:/G/Manual.pdf%3Ax"));
}

GOC_TEST(man1_file_url_linux_paths) {
    using goc::game::manual_file_url;
    EXPECT_EQ(manual_file_url("/home/al/.local/share/Steam/Gangsters/Manual.pdf", false),
              std::string("file:///home/al/.local/share/Steam/Gangsters/Manual.pdf"));
    // The Windows install seen from WSL / a mount: spaces and parentheses.
    EXPECT_EQ(manual_file_url("/mnt/c/Program Files (x86)/GOG.com/Gangsters/Manual.pdf", false),
              std::string("file:///mnt/c/Program%20Files%20%28x86%29/GOG.com/Gangsters/Manual.pdf"));
    // Non-ASCII: the UTF-8 bytes escaped (the freedesktop file-URI rule).
    EXPECT_EQ(manual_file_url("/home/zo\xC3\xAB/Gangsters/manual.pdf", false),
              std::string("file:///home/zo%C3%AB/Gangsters/manual.pdf"));
    // A backslash is a file-name byte on Linux, not a separator.
    EXPECT_EQ(manual_file_url("/g/a\\b/Manual.pdf", false), std::string("file:///g/a%5Cb/Manual.pdf"));
    // A colon is escaped here too.
    EXPECT_EQ(manual_file_url("/g/C:/Manual.pdf", false), std::string("file:///g/C%3A/Manual.pdf"));
}

GOC_TEST(man1_file_url_from_real_path) {
    const fs::path d = fresh_dir("url");
    const fs::path pdf = fs::absolute(d / "Manual.pdf");
    const std::string url = goc::game::manual_file_url(pdf);
    EXPECT(url.rfind("file:///", 0) == 0 || url.rfind("file://", 0) == 0);
    EXPECT(url.size() > 20 && url.substr(url.size() - 11) == "/Manual.pdf");
    EXPECT(url.find('\\') == std::string::npos);
    EXPECT(url.find(' ') == std::string::npos);
    drop(d);
}

// ---- the lookup -------------------------------------------------------------

GOC_TEST(man1_lookup_finds_the_case_variants) {
    for (const char* name : {"Manual.pdf", "manual.pdf", "Manual.PDF", "MANUAL.PDF"}) {
        const fs::path d = fresh_dir("look");
        put(d / name, "%PDF-1.4\n");
        goc::platform::Vfs vfs(d);
        const goc::game::ManualLookup r = goc::game::find_manual(vfs);
        EXPECT(r.path.has_value());
        if (r.path) {
            EXPECT(r.path->is_absolute());
            std::error_code ec;
            EXPECT(fs::equivalent(*r.path, d / name, ec));
        }
        drop(d);
    }
}

GOC_TEST(man1_lookup_missing_names_the_paths_tried) {
    const fs::path d = fresh_dir("miss");
    put(d / "Readme.txt", "x");
    put(d / "Manual.pdf.bak", "x");
    fs::create_directories(d / "Docs");
    put(d / "Docs" / "Manual.pdf", "%PDF");   // not in the game root
    goc::platform::Vfs vfs(d);
    goc::game::ManualLookup r = goc::game::find_manual(vfs);
    EXPECT(!r.path.has_value());
    EXPECT_EQ(r.tried.size(), static_cast<std::size_t>(3));
    if (r.tried.size() == 3) {
        EXPECT(contains(r.tried[0], "Manual.pdf"));
        EXPECT(contains(r.tried[1], "manual.pdf"));
        EXPECT(contains(r.tried[2], "Manual.PDF"));
        EXPECT(contains(r.tried[0], goc::game::path_utf8(d)));
    }
    // A FOLDER named Manual.pdf is not the manual.
    fs::create_directories(d / "Manual.pdf");
    r = goc::game::find_manual(vfs);
    EXPECT(!r.path.has_value());
    drop(d);
}

// ---- the opener: guard, QA hook, debounce, failure banner -------------------

GOC_TEST(man1_guarded_opener_records_would_open) {
    const fs::path d = fresh_dir("guard");
    put(d / "Manual.pdf", "%PDF");
    goc::platform::Vfs vfs(d);
    int real_opens = 0;
    ManualOpener op(false, [&](const std::string&, std::string&) {
        ++real_opens;
        return true;
    });
    const ManualOpener::Result r = op.press(vfs, 10.0, false);
    EXPECT(r.outcome == ManualOpener::Outcome::WouldOpen);
    EXPECT_EQ(real_opens, 0);
    EXPECT_EQ(op.open_calls(), 0);
    EXPECT_EQ(op.would_open().size(), static_cast<std::size_t>(1));
    EXPECT(r.url.rfind("file://", 0) == 0 && contains(r.url, "Manual.pdf"));
    if (!op.would_open().empty()) EXPECT(op.would_open()[0] == r.url);
    EXPECT(contains(r.log, "would open " + r.url));
    EXPECT(r.banner.empty());
    drop(d);
}

GOC_TEST(man1_guard_mirrors_the_update_check) {
    using goc::game::AppConfig;
    EXPECT(goc::game::manual_open_allowed(AppConfig{}));
    auto off = [](void (*set)(AppConfig&)) {
        AppConfig c;
        set(c);
        return !goc::game::manual_open_allowed(c);
    };
    EXPECT(off([](AppConfig& c) { c.dump_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_menu_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_portraits_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_clipboard_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_help_topic = 3; }));
    EXPECT(off([](AppConfig& c) { c.dump_citygen = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.qa_script = "x.qa"; }));
    EXPECT(off([](AppConfig& c) { c.autoplay = true; }));
    EXPECT(off([](AppConfig& c) { c.new_game = true; }));
    EXPECT(off([](AppConfig& c) { c.fixed_dt = 1.0 / 60.0; }));
    EXPECT(off([](AppConfig& c) { c.max_frames = 10; }));
    EXPECT(off([](AppConfig& c) { c.shot_after = 10; }));
    // The suite is not staged (the golden harness clears GOC_* too).
    EXPECT(!goc::game::manual_open_staged());
}

GOC_TEST(man1_live_opener_opens_once_per_press) {
    const fs::path d = fresh_dir("live");
    put(d / "manual.pdf", "%PDF");
    goc::platform::Vfs vfs(d);
    std::vector<std::string> urls;
    ManualOpener op(true, [&](const std::string& url, std::string&) {
        urls.push_back(url);
        return true;
    });
    ManualOpener::Result r = op.press(vfs, 100.0, false);
    EXPECT(r.outcome == ManualOpener::Outcome::Opened);
    EXPECT(r.banner.empty());
    EXPECT(contains(r.log, "opened " + r.url));
    // A second press inside the debounce window does nothing at all.
    r = op.press(vfs, 100.5, false);
    EXPECT(r.outcome == ManualOpener::Outcome::Debounced);
    EXPECT(r.log.empty() && r.banner.empty());
    r = op.press(vfs, 100.0 + ManualOpener::kDebounceS + 0.01, false);
    EXPECT(r.outcome == ManualOpener::Outcome::Opened);
    EXPECT_EQ(urls.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(op.open_calls(), 2);
    EXPECT(op.would_open().empty());
    drop(d);
}

GOC_TEST(man1_missing_and_failed_banners) {
    const fs::path d = fresh_dir("fail");
    goc::platform::Vfs vfs(d);
    int calls = 0;
    ManualOpener op(true, [&](const std::string&, std::string& err) {
        ++calls;
        err = "Couldn't open given URL.";
        return false;
    });
    ManualOpener::Result r = op.press(vfs, 1.0, true);
    EXPECT(r.outcome == ManualOpener::Outcome::Missing);
    EXPECT_EQ(calls, 0);
    EXPECT(r.banner == "NO MANUAL.PDF IN THE GAME FOLDER");
    EXPECT(contains(r.log, "no Manual.pdf in the game folder - tried "));
    EXPECT(contains(r.log, goc::game::path_utf8(d / "Manual.pdf")));
    EXPECT(contains(r.log, "Manual.PDF"));

    put(d / "Manual.pdf", "%PDF");
    r = op.press(vfs, 5.0, true);
    EXPECT(r.outcome == ManualOpener::Outcome::OpenFailed);
    EXPECT_EQ(calls, 1);
    EXPECT(r.banner == "MANUAL.PDF COULD NOT BE OPENED\nSEE LOG.TXT IN THE SAVES FOLDER");
    EXPECT(contains(r.log, "could not open "));
    EXPECT(contains(r.log, r.url + ": Couldn't open given URL."));
    EXPECT(goc::game::manual_failed_banner(false) == "MANUAL.PDF COULD NOT BE OPENED");
    // Every line fits the status plate (52 characters).
    for (const std::string& s : {std::string(goc::game::kManualMissingBanner),
                                 goc::game::manual_failed_banner(true)}) {
        std::size_t start = 0;
        while (start <= s.size()) {
            const std::size_t nl = s.find('\n', start);
            const std::size_t end = nl == std::string::npos ? s.size() : nl;
            EXPECT(end - start <= 52);
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
    }
    drop(d);
}

// ---- the key routing --------------------------------------------------------

GOC_TEST(man1_f9_routes_in_every_context) {
    const ActionFrame a = route_keys({Key::F9});
    EXPECT(a.fired(Action::OpenManual, goc::game::kCtxStreet));
    EXPECT(a.fired(Action::OpenManual, goc::game::kCtxBook));
    EXPECT(a.fired(Action::OpenManual, goc::game::kCtxBookPage));
    // F9 is the manual only: no game action rides it.
    EXPECT_EQ(a.events().size(), static_cast<std::size_t>(1));
    // One F9 row, live everywhere.
    int rows = 0;
    for (const goc::game::Binding& b : goc::game::bindings())
        if (b.kind == goc::game::SourceKind::Key && b.code == static_cast<std::uint8_t>(Key::F9)) {
            ++rows;
            EXPECT(b.action == Action::OpenManual && b.ctx == goc::game::kCtxAny);
        }
    EXPECT_EQ(rows, 1);
    // The menu / briefing frames (no router context): the app's gate.
    EXPECT(goc::game::manual_key_pressed(a, false));
    // Text, other keys and the pad never open it.
    InputFrame t;
    t.text = "F9 f9";
    t.keys = {Key::F8, Key::End, Key::Delete};
    t.pad = {goc::platform::PadButton::Start, goc::platform::PadButton::Back};
    EXPECT(!goc::game::manual_key_pressed(ActionFrame::route(t), false));
}

GOC_TEST(man1_f9_not_while_an_edit_field_has_the_keyboard) {
    const ActionFrame a = route_keys({Key::F9});
    EXPECT(!goc::game::manual_key_pressed(a, true));
    using goc::game::manual_edit_has_keyboard;
    goc::game::ui::book::BookState st;
    // Menu: a focused name field holds the keyboard.
    EXPECT(!manual_edit_has_keyboard(true, 0, st));
    EXPECT(manual_edit_has_keyboard(true, 7, st));
    // Street (book closed): no edit field.
    EXPECT(!manual_edit_has_keyboard(false, 7, st));
    // Book open, the Clipboard search box focused.
    st.open = true;
    EXPECT(!manual_edit_has_keyboard(false, 0, st));
    st.cb.open = true;
    st.cb.focus = true;
    EXPECT(manual_edit_has_keyboard(false, 0, st));
    st.cb.focus = false;
    // The team-name line.
    st.team_focus = true;
    st.team_ent = 3;
    EXPECT(manual_edit_has_keyboard(false, 0, st));
    st.team_focus = false;
    EXPECT(!manual_edit_has_keyboard(false, 0, st));
    // A closed book never holds the keyboard.
    st.open = false;
    st.cb.focus = true;
    EXPECT(!manual_edit_has_keyboard(false, 0, st));
}

GOC_TEST(man1_f1_to_f8_unchanged) {
    struct Row {
        Key k;
        Action street;
        Action book;
    };
    const Row rows[] = {
        {Key::F1, Action::ArmMode0, Action::BookLieutenants},
        {Key::F2, Action::ArmMode1, Action::BookAccountant},
        {Key::F3, Action::ArmMode2, Action::BookLawyer},
        {Key::F4, Action::ArmMode3, Action::BookDiplomacy},
        {Key::F5, Action::ReaderCat0, Action::BookNewspaper},
        {Key::F6, Action::ReaderCat1, Action::BookGraphs},
        {Key::F7, Action::ReaderCat2, Action::BookCityMaps},
        {Key::F8, Action::ReaderCat3, Action::BookOptions},
    };
    for (const Row& r : rows) {
        const ActionFrame a = route_keys({r.k});
        EXPECT_EQ(a.events().size(), static_cast<std::size_t>(2));
        EXPECT(a.fired(r.street, goc::game::kCtxStreet));
        EXPECT(!a.fired(r.street, goc::game::kCtxBookPage));
        EXPECT(a.fired(r.book, goc::game::kCtxBookPage));
        EXPECT(!a.fired(r.book, goc::game::kCtxStreet));
        EXPECT(!a.fired(Action::OpenManual));
    }
    // F9 among them changes nothing for the others (source order kept).
    const ActionFrame m = route_keys({Key::F1, Key::F9, Key::F8});
    EXPECT_EQ(m.events().size(), static_cast<std::size_t>(5));
    if (m.events().size() == 5) {
        EXPECT(m.events()[2].action == Action::OpenManual);
        EXPECT(m.events()[0].action == Action::ArmMode0);
        EXPECT(m.events()[4].action == Action::BookOptions);
    }
}
