// UI (player report 6, 2026-12-06): missing tooltips and the hood sheet over the team list.
//
//  1. The book's one Tooltip object (0x58EFD0 -> 0x42B4C0 / 0x42B600, 1000 ms) answers
//     every record that carries a Tooltips.dat id; three surfaces had none wired:
//      - the two top tab strips (records +0 of the page tables, offsTab 4; 0x62A940: id = record tip
//        + tab index, anchor (x + t4 offset, y + item height + 5));
//      - the map spread's zoom / filter strips (offsTab 1; anchor (x - 55, y + item y offset));
//      - the vault's button row and slot rows (0x62A6C0: (x + 5, y - 10); 0x62A800: (x, y + h + 5)).
//     The front-end menu (menu_screen.cpp, pages 0x635480..0x63C090) has no tooltip in retail: none of
//     its builders / handlers reaches the tooltip object dword_7C003C or the setters 0x40850D /
//     0x4081D9 (the only callers are the book, the street windows' strips and the business windows).
//  2. The hood sheet re-emits the squad plate (0x46FD00) so the team rows
//     are covered; pinned for a lieutenant's squad member, a lieutenant's own man and a free hood.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "game/frame_context.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace bk = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::assets::Rgba;

namespace {

struct Pr6Book {
    rev3::BookRig r{"pr6ui_book"};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    bool ok = false;
    explicit Pr6Book(int w = 640, int h = 480) {
        ok = r.load() && r.assets.pal && !r.st.roster.empty() && !r.assets.tooltips.empty();
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
    }
    void draw(float mx, float my, std::uint32_t now) {
        r.st.clock_ms = now;
        r.screen->set_pointer(mx, my);
        r.screen->draw(fc);
    }
    // Hover (mx, my) for the 1000 ms wait: the tip shows on the second pass.
    void hover(float mx, float my, std::uint32_t t0) {
        draw(mx, my, t0);
        draw(mx, my, t0 + 1000);
    }
    const std::string& tip(std::size_t row) const { return r.assets.tooltips[row]; }
};

}  // namespace

// ---- the tab strips -----------------------------------------------------------------

GOC_TEST(pr6ui_top_tabs_show_their_tooltip_after_the_wait) {
    Pr6Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const ui::PageSpace ps = ui::page_space(640, 480);
    const auto& ll = bk::book_bank(t.r.assets, false, t.r.assets.mg_ll);
    const auto& lr = bk::book_bank(t.r.assets, false, t.r.assets.mg_lr);
    EXPECT(ll && lr && 1 < ll->size() && 1 < lr->size());
    std::uint32_t now = 10000;
    for (int k = 0; k < 8; ++k) {
        const bool right = k >= 4;
        const int i = k & 3;
        const ui::PageRect pr = right ? ui::tab_rect_r(i) : ui::tab_rect_l(i);
        const float mx = static_cast<float>(ps.X(pr.x + pr.w / 2));
        const float my = static_cast<float>(ps.Y(pr.y + 20));
        t.draw(5.0f, 470.0f, now);   // park off the strips; a closed tip's fast window passes
        now += 1200;
        t.draw(5.0f, 470.0f, now);
        now += 1200;
        t.hover(mx, my, now);
        now += 1000;
        EXPECT_EQ(t.r.st.verb_tip.shown, (right ? bk::kTabRId0 : bk::kTabLId0) + i);
        EXPECT(t.r.st.tip_shown.text == t.tip(static_cast<std::size_t>(99 + k)));
        const ui::B& base = right ? ui::kBTabR : ui::kBTabL;
        const int fh = (right ? *lr : *ll)[1].h;
        EXPECT_EQ(t.r.st.verb_tip.ax, ps.X(base.x6 + ui::kTabOffX6[i]));
        EXPECT_EQ(t.r.st.verb_tip.ay, ps.Y(base.y6 + fh + 5));
    }
    EXPECT(t.tip(99) == "Lieutenants");
    EXPECT(t.tip(100) == "Accountant");
    EXPECT(t.tip(101) == "Lawyer");
    EXPECT(t.tip(106) == "Game Options");
}

GOC_TEST(pr6ui_tab_tooltip_waits_the_full_second) {
    Pr6Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const ui::PageSpace ps = ui::page_space(640, 480);
    const float mx = static_cast<float>(ps.X(ui::tab_rect_l(2).x + 30));
    const float my = static_cast<float>(ps.Y(20));
    t.draw(mx, my, 20000);
    t.draw(mx, my, 20999);
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
    t.draw(mx, my, 21000);
    EXPECT_EQ(t.r.st.verb_tip.shown, bk::kTabLId0 + 2);
    EXPECT(t.r.st.tip_shown.text == "Lawyer");
}

// ---- the map spread's strips --------------------------------------------------------

GOC_TEST(pr6ui_map_zoom_and_filter_strips_show_their_tooltips) {
    Pr6Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    t.r.st.left_mode = ui::BookLeft::Gang;
    t.r.st.right_mode = ui::BookRight::Map;
    t.r.st.book_open = false;
    const ui::PageSpace ps = ui::page_space(640, 480);
    std::uint32_t now = 30000;
    for (int k = 0; k < 13; ++k) {
        const bool zoom = k < 3;
        const int i = zoom ? k : k - 3;
        const ui::B& base = zoom ? ui::kBMapZoomStrip : ui::kBMapFilterStrip;
        const float mx = static_cast<float>(ps.X(base.x6 + 8));
        const float my = static_cast<float>(ps.Y(base.y6 + ui::kMapStripY[i] + 8));
        t.draw(5.0f, 470.0f, now);
        now += 1200;
        t.draw(5.0f, 470.0f, now);
        now += 1200;
        t.hover(mx, my, now);
        now += 1000;
        EXPECT_EQ(t.r.st.verb_tip.shown, (zoom ? bk::kMapZoomId0 : bk::kMapFilterId0) + i);
        EXPECT(t.r.st.tip_shown.text ==
               t.tip(static_cast<std::size_t>((zoom ? ui::kMapZoomTipRow0 : ui::kMapFilterTipRow0) + i)));
        EXPECT_EQ(t.r.st.verb_tip.ax, ps.X(base.x6 - 55));
        EXPECT_EQ(t.r.st.verb_tip.ay, ps.Y(base.y6 + ui::kMapStripY[i]));
    }
    EXPECT(t.tip(216) == "City Plan");
    EXPECT(t.tip(218) == "Center on Headquarters");
    EXPECT(t.tip(219) == "Territory");
    EXPECT(t.tip(228) == "Clear");
}

// ---- the vault (Game Options) -------------------------------------------------------

namespace {
// The window centre of vault widget `id` on the 640 rung (laid out for the current state).
bool vault_point(Pr6Book& t, const ui::PageSpace& ps, int id, float& mx, float& my) {
    ui::WidgetList wl;
    bk::BookScreen::page_layout(t.r.screen->saveload, ps, wl, -1.0f, -1.0f);
    const ui::Widget* w = rev3::find_widget(wl, id);
    if (!w) return false;
    mx = static_cast<float>(w->rect.x + w->rect.w / 2);
    my = static_cast<float>(w->rect.y + w->rect.h / 2);
    return true;
}
}  // namespace

GOC_TEST(pr6ui_vault_buttons_show_their_tooltips_at_the_record_anchor) {
    Pr6Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const ui::PageSpace ps = ui::page_space(640, 480);
    t.r.st.saveload = true;
    struct Row {
        bk::OptPanel panel;
        int id, tip_id;
        const ui::B* rec;
    };
    const Row rows[] = {
        {bk::OptPanel::None, bk::kVaultSaveId, 453, &ui::kBSaveTag},
        {bk::OptPanel::None, bk::kVaultLoadId, 454, &ui::kBLoadTag},
        {bk::OptPanel::None, bk::kOptQuitId, 485, &ui::kBOptQuitBtn},
        {bk::OptPanel::None, bk::kOptVolumeId, 486, &ui::kBOptVolBtn},
        {bk::OptPanel::None, bk::kOptCdId, 487, &ui::kBOptCdBtn},
        {bk::OptPanel::None, bk::kOptObjectivesId, 68, &ui::kBOptObjBtn},
        {bk::OptPanel::Quit, bk::kOptRestartId, 495, &ui::kBOptRestart},
        {bk::OptPanel::Quit, bk::kOptNewCityId, 496, &ui::kBOptNewCity},
        {bk::OptPanel::Quit, bk::kOptQuitGameId, 497, &ui::kBOptQuitGame},
        {bk::OptPanel::Volume, bk::kOptMuteSfxId, 493, &ui::kBOptMuteSfx},
        {bk::OptPanel::Volume, bk::kOptMuteCdId, 494, &ui::kBOptMuteCd},
        {bk::OptPanel::Volume, bk::kOptTestId, 499, &ui::kBOptTest},
        {bk::OptPanel::Cd, bk::kOptRandomId, 488, &ui::kBOptRandom},
        {bk::OptPanel::Cd, bk::kOptRandomId + 2, 490, &ui::kBOptRepeat},
        {bk::OptPanel::Cd, bk::kOptGameAmbId, 491, &ui::kBOptGameAmb},
        {bk::OptPanel::Cd, bk::kOptIfaceAmbId, 492, &ui::kBOptIfaceAmb},
    };
    std::uint32_t now = 40000;
    for (const Row& row : rows) {
        t.r.st.opt.panel = row.panel;
        float mx = 0, my = 0;
        if (!vault_point(t, ps, row.id, mx, my)) {
            std::printf("    widget %d not laid out\n", row.id);
            EXPECT(false);
            continue;
        }
        t.draw(5.0f, 470.0f, now);
        now += 1200;
        t.draw(5.0f, 470.0f, now);
        now += 1200;
        t.hover(mx, my, now);
        now += 1000;
        EXPECT_EQ(t.r.st.verb_tip.shown, row.id);
        EXPECT(t.r.st.tip_shown.text == t.tip(static_cast<std::size_t>(row.tip_id - 1)));
        EXPECT_EQ(t.r.st.verb_tip.ax, ps.X(row.rec->x6 + 5));
        EXPECT_EQ(t.r.st.verb_tip.ay, ps.Y(row.rec->y6 - 10));
    }
    EXPECT(t.tip(452) == "Save Game");
    EXPECT(t.tip(453) == "Load Game");
    EXPECT(t.tip(496) == "Quit Game");
    EXPECT(t.tip(485) == "Volume settings");
    EXPECT(t.tip(486) == "CD Player");
}

// ---- the hood sheet over the team list ------------------------------------------------

namespace {

// Every window pixel of the frame that differs between two shots.
std::size_t diff_count(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g || a.px[i].b != b.px[i].b) ++n;
    return n;
}

// The gang page on roster row `row`, the card's team list showing, `sel` picked.
void stage_sheet(Pr6Book& t, std::size_t row, std::size_t sel) {
    t.r.st.roster_sel = static_cast<int>(row);
    t.r.st.left_mode = ui::BookLeft::Gang;
    t.r.st.right_mode = ui::BookRight::Map;
    t.r.st.book_open = false;
    t.r.st.show_skills = false;
    t.r.st.report_tab = -1;
    t.r.st.team_sel = sel;
}

// The lieutenants (roster rows) with their team: crew link = the lieutenant.
std::vector<std::size_t> team_of(const goc::core::World& w, std::size_t lead) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && i != lead &&
            all[i].crew_leader_index1 == static_cast<std::uint32_t>(lead) + 1)
            out.push_back(i);
    return out;
}

// Paint the sheet for `sel`; then again with one OTHER team man made "underpaid" (his row's ink
// flips 136 -> 176 under the team list). Where the sheet covers the list the two shots agree.
bool sheet_covers_team_list(Pr6Book& t, std::size_t row, std::size_t sel, std::size_t other,
                            const ui::PageSpace&) {
    stage_sheet(t, row, sel);
    t.draw(5.0f, 470.0f, 49900);   // warm-up frame (first-draw caches)
    t.draw(5.0f, 470.0f, 50000);
    const goc::present::Framebuffer a = t.fb;
    auto& e = t.r.ent(other);
    const auto saved = e.wage_demand;
    e.wage_demand = static_cast<decltype(e.wage_demand)>(e.paid_wage() + 500);
    t.draw(5.0f, 470.0f, 50100);
    const goc::present::Framebuffer b = t.fb;
    e.wage_demand = saved;
    const std::size_t nd = diff_count(a, b);
    return nd == 0;
}

}  // namespace

GOC_TEST(pr6ui_hood_sheet_covers_the_team_list_for_a_lieutenants_men) {
    for (const int w : {640, 1024}) {
        Pr6Book t(w, w == 640 ? 480 : 768);
        if (!t.ok) {
            std::printf("  SKIP: no assets / scene\n");
            return;
        }
        const ui::PageSpace ps = ui::page_space(w, w == 640 ? 480 : 768);
        bool any = false;
        for (std::size_t row = 0; row < t.r.st.roster.size(); ++row) {
            const std::size_t lead = t.r.st.roster[row];
            std::vector<std::size_t> team = team_of(t.r.world, lead);
            if (team.size() < 3) {
                // Scene1's lieutenants start with no men: take the pool's hoods (the retail
                // "lieutenant's team" is the class-29 men of his list plus each class-28 head and
                // that head's squad, 0x48FF60): two plain men, one head with a squad man.
                const std::vector<std::size_t> pool = bk::pool_hoods(t.r.world);
                if (pool.size() < 4) continue;
                const auto link = [&](std::size_t m, std::uint8_t tag) {
                    auto& e = t.r.ent(m);
                    e.crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
                    e.head_index1 = 0;
                    e.raw_tag = tag;
                };
                // ... then as many more plain men as the pool has, up to the nine team rows.
                link(pool[0], 29);
                link(pool[1], 29);
                link(pool[2], 28);
                link(pool[3], 29);
                t.r.ent(pool[2]).squad.push_back(static_cast<std::uint32_t>(pool[3]) + 1);
                t.r.ent(pool[3]).head_index1 = static_cast<std::uint32_t>(pool[2]) + 1;   // his crew head (+0xBC)
                for (std::size_t q = 4; q < pool.size() && q < 7; ++q) link(pool[q], 29);   // 7 rows in all
                team = team_of(t.r.world, lead);
            }
            if (team.size() < 2) continue;
            any = true;
            // Every man of the team, picked in turn, with another man's row flipped under him.
            for (std::size_t k = 0; k < team.size(); ++k) {
                // Every other row's ink flips under the picked man (the last rows included).
                for (std::size_t o = 0; o < team.size(); ++o) {
                    if (o == k) continue;
                    const bool ok = sheet_covers_team_list(t, row, team[k], team[o], ps);
                    if (!ok)
                        std::printf("    rung %d row %zu man %zu: row %zu shows\n", w, row, k, o);
                    EXPECT(ok);
                }
                const std::size_t other = team[(k + 1) % team.size()];
                // Control: with nobody picked the list shows, so the flip is visible.
                if (k == 0) EXPECT(!sheet_covers_team_list(t, row, SIZE_MAX, other, ps));
                const bool ok = sheet_covers_team_list(t, row, team[k], other, ps);
                if (!ok) std::printf("    rung %d lieutenant row %zu man %zu: team list shows\n", w, row, k);
                EXPECT(ok);
            }
        }
        if (!any) std::printf("  (no lieutenant with two men at rung %d)\n", w);
    }
}
