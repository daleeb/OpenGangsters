// L52 (ui_book): job-page names (0x5AA9B0 / 0x5AAB40), the newspaper's
// type-2 redirect (0x5955D0 / 0x5954E0), the PERSONNEL tab reset / pick and the one-button
// message box release, the help cursor order, the lawyer's list gate (0x760880).

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book_tables.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace ui = goc::game::ui;
using goc::core::OrderKind;

namespace {

bool l52_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> l52_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    auto decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// 0x5AA9B0's text table, byte for byte, "NOTHING" outside 1..30.
GOC_TEST(w51_c09_page_name_table) {
    static const char* const kExp[31] = {
        "NOTHING", "Buy premises", "Set up business", "Run business", "Collect protection",
        "Adjust protection", "Export", "Donate", "Guard business", "Patrol", "Explore", "Recruit",
        "Go to", "Bribe", "Intimidate", "Extort", "Raid", "Kidnap", "Smash up", "Assault", "Torch",
        "Bomb", "Kill", "Ambush", "Audit", "Bribe", "Employ police", "Go straight",
        "Launch campaign", "Withdraw from campaign", "Resume crime"};
    for (int p = 0; p <= 30; ++p) EXPECT_EQ(std::string(ui::job_page_name(p)), std::string(kExp[p]));
    EXPECT_EQ(std::string(ui::job_page_name(31)), std::string("NOTHING"));
    EXPECT_EQ(std::string(ui::job_page_name(-1)), std::string("NOTHING"));
}

// 0x5AAB40's kind -> page pairs; kinds with no page read "NOTHING".
GOC_TEST(w51_c09_kind_to_page) {
    const int pairs[][2] = {{0, 12}, {30, 12}, {1, 8}, {2, 3}, {5, 5}, {6, 1}, {7, 4}, {8, 7},
                            {9, 2}, {12, 10}, {14, 9}, {15, 11}, {17, 13}, {18, 15}, {19, 14},
                            {20, 17}, {21, 16}, {23, 23}, {24, 19}, {25, 21}, {26, 22}, {27, 18},
                            {28, 20}, {31, 6}, {36, 24}, {38, 26}, {39, 27}, {40, 28}, {41, 25},
                            {42, 30}, {43, 29}};
    for (const auto& pr : pairs)
        EXPECT_EQ(ui::job_page_of(static_cast<OrderKind>(pr[0])), pr[1]);
    for (int k : {3, 4, 13, 16, 22, 29, 32, 37})
        EXPECT_EQ(std::string(ui::order_ui_name(static_cast<OrderKind>(k))), std::string("NOTHING"));
    EXPECT_EQ(std::string(ui::order_ui_name(OrderKind::KillPerson)), std::string("Kill"));
    EXPECT_EQ(std::string(ui::order_ui_name(OrderKind::BombBusiness)), std::string("Bomb"));
    EXPECT_EQ(std::string(ui::order_ui_name(OrderKind::RunForOffice)), std::string("Launch campaign"));
    // The enum bytes agree with the Crime rows (42 = go back to crime, 43 = drop out).
    EXPECT_EQ(static_cast<int>(OrderKind::ResumeCrime), 0x2A);
    EXPECT_EQ(static_cast<int>(OrderKind::WithdrawCampaign), 0x2B);
    EXPECT_EQ(std::string(ui::order_ui_name(OrderKind::ResumeCrime)), std::string("Resume crime"));
    EXPECT_EQ(std::string(ui::order_ui_name(OrderKind::WithdrawCampaign)),
              std::string("Withdraw from campaign"));
}

// An unknown type-2 cell is located and named by its link tile.
GOC_TEST(w51_c11_unknown_office_names_its_front) {
    if (!l52_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l52_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const goc::core::Cell* office = nullptr;
    for (const auto& c : w->grid()->cells())
        if (c.type == 2 && c.premises && c.premises->tile_col != 0xFFFF && c.fine_col >= 0 &&
            c.fine_row >= 0 && (c.fine_col != static_cast<int>(c.premises->tile_col) ||
                                c.fine_row != static_cast<int>(c.premises->tile_row))) {
            office = &c;
            break;
        }
    EXPECT(office != nullptr);
    if (!office) return;
    int fc = office->fine_col, fr = office->fine_row;
    EXPECT(w->news_redirect_point(fc, fr));
    // No human gang is set in a bare scene load: nothing is known, so the redirect fires.
    EXPECT_EQ(fc, static_cast<int>(office->premises->tile_col));
    EXPECT_EQ(fr, static_cast<int>(office->premises->tile_row));
    EXPECT_EQ(w->news_location_l1(office->fine_col, office->fine_row),
              w->news_location_l1(fc, fr));
}

// A type-3 business is never redirected; an off-map point is left alone (the GUARD).
GOC_TEST(w51_c11_type_3_is_not_redirected) {
    if (!l52_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l52_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 3) continue;
        int fc = c.fine_col, fr = c.fine_row;
        EXPECT(w->news_redirect_point(fc, fr));
        EXPECT_EQ(fc, c.fine_col);
        EXPECT_EQ(fr, c.fine_row);
        break;
    }
    int bc = -1, br = 4;
    EXPECT(!w->news_redirect_point(bc, br));
    EXPECT_EQ(bc, -1);
}

// 0x5FC8F0 L67 resets the PERSONNEL type tab to 0; 0x418230 picks nothing when
// nobody is listed and changes nothing.
GOC_TEST(w51_c14_pers_tab_resets_and_pick_needs_a_listed_type) {
    namespace book = goc::game::ui::book;
    book::BookState st;
    EXPECT_EQ(st.pers_tab, 0);
    st.pers_tab = 2;
    book::reset_session(st);
    EXPECT_EQ(st.pers_tab, 0);
    goc::core::World empty;
    st.pers_tab = 1;
    EXPECT(!book::pick_personnel_tab(st, empty));
    EXPECT_EQ(st.pers_tab, 1);
}

// The one-button box's press latches the +1 face and neither closes nor answers; a
// release off the button leaves the box up; a release over it answers once and closes.
GOC_TEST(w51_c14_msgbox_face_held_and_release) {
    rev3::BookRig r("l52msg");
    if (!r.assets_ok) { std::printf("  (skipped: install absent)\n"); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    int fired = 0;
    r.confirm.active = true;
    r.confirm.buttons = 0;
    r.confirm.on_yes = [&] { ++fired; };
    ui::WidgetList wl;
    r.screen->chrome.confirm().layout(ps, wl);
    EXPECT_EQ(wl.size(), static_cast<std::size_t>(1));
    wl.widgets()[0].on_click();   // the press
    EXPECT(r.confirm.active);
    EXPECT(r.confirm.held);
    EXPECT_EQ(fired, 0);
    const auto& w0 = wl.widgets()[0];
    const float cx = static_cast<float>(w0.rect.x + w0.rect.w / 2);
    const float cy = static_cast<float>(w0.rect.y + w0.rect.h / 2);
    r.screen->chrome.confirm_track(ps, 1.0f, 1.0f, true);   // still down, anywhere: stays latched
    EXPECT(r.confirm.held);
    r.screen->chrome.confirm_track(ps, 1.0f, 1.0f, false);  // released off the button
    EXPECT(r.confirm.active);
    EXPECT(!r.confirm.held);
    EXPECT_EQ(fired, 0);
    wl.widgets()[0].on_click();
    r.screen->chrome.confirm_track(ps, cx, cy, false);      // released over it
    EXPECT(!r.confirm.active);
    EXPECT_EQ(fired, 1);
}

// The help cursor is 20 unless a confirm is up (0x5FF080: the pending test first).
GOC_TEST(w51_c15_confirm_cursor_beats_help) {
    rev3::BookRig r("l52help");
    if (!r.assets_ok) { std::printf("  (skipped: install absent)\n"); return; }
    goc::present::Framebuffer fb(640, 480);
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    r.st.open = true;
    r.help_mode = true;
    EXPECT_EQ(r.screen->hit(fc, 300.0f, 470.0f), 20);
    r.confirm.active = true;
    EXPECT_EQ(r.screen->hit(fc, 300.0f, 470.0f), 9);
}

// The 0x760880 list gate takes the new order last; orders with time 0 never trip the sum.
GOC_TEST(w51_c06_lawyer_list_gate_basics) {
    if (!l52_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l52_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::Order a;
    a.kind = OrderKind::EmployPolice;
    EXPECT_EQ(w->lawyer_list_refusal(0, a), goc::core::kRefusalNone);
    goc::core::Order b;
    b.kind = OrderKind::ResumeCrime;
    EXPECT_EQ(w->lawyer_list_refusal(0, b), goc::core::kRefusalNone);
    auto& gang = const_cast<goc::core::GangDef&>(w->gangs()[0]);
    if (!gang.attorney_index1) gang.attorney_index1 = w->designated_boss_index1(0);
    EXPECT(gang.attorney_index1 != 0);
    if (!gang.attorney_index1) return;
    const auto lawyer = gang.attorney_index1 - 1;
    w->orders().clear(lawyer);
    EXPECT_EQ(w->lawyer_time_used(0), 0);
    w->orders().assign(lawyer, b);
    EXPECT_EQ(w->lawyer_time_used(0), 0);
    w->orders().clear(lawyer);
    w->orders().assign(lawyer, a);
    EXPECT_EQ(w->lawyer_time_used(0), w->week_time());
    EXPECT_EQ(w->lawyer_list_refusal(0, a), goc::core::kRefusalNotEnoughTime);
    w->orders().clear(lawyer);
    EXPECT_EQ(w->lawyer_time_used(0), 0);
}
