#include "game/ui/book/clipboard_panel.h"
#include "game/playing_tables.h"
#include "game/ui/book/spread_chrome.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/court_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/strip_hit.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

// A curl's button record on the active rung (LR bank fr123 bottom +350 / fr121 top
// +364, 0x471280), the 640 design rect without art.
static PieceHit curl_piece(const AppAssets& a, const PageSpace& ps, bool bot) {
    const auto& lr = book_bank(a, ps.hi, a.mg_lr);
    return bot ? piece_hit(ps, lr, ui::kBCurlBot, 123, ui::kCurlBotHit)
               : piece_hit(ps, lr, ui::kBCurlTop, 121, ui::kCurlTopHit);
}


using goc::assets::Rgba;

int confirm_button_frame(int buttons) {
    // MsgBoxWindow_Build 0x4A5830 button-id lists: 0 -> {10}, 9000 -> {4}
    // (4 -> {6, 8}, the pair the recode draws as its YES / NO plates).
    if (buttons == 0) return 10;
    if (buttons == 9000) return 4;
    return -1;
}

WidgetRect confirm_single_rect(const PageSpace& ps, const AppAssets& a,
                               int buttons) {
    const int fr = confirm_button_frame(buttons);
    int w = 55, h = 30;   // Buttons.spr fr 4 / fr 10 (55x30)
    if (a.msgbox_buttons && fr >= 0 &&
        static_cast<std::size_t>(fr) < a.msgbox_buttons->size()) {
        w = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].w;
        h = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].h;
    }
    return page_widget(ps, kCfPlX + (kCfPlW - w) / 2, kCfYesY, w, h);
}

// 0x4A6060 while the latched button is down the face stays +1 wherever the
// pointer goes; on the release over the same id the box answers and closes, released elsewhere
// nothing happens and the box stays up.
void SpreadChrome::confirm_track(const PageSpace& ps, float mx, float my, bool lmb) const {
    BookConfirm& c = bx_.confirm;
    if (!c.active || !c.held) return;
    if (lmb) return;
    c.held = false;
    WidgetList wl;
    layout_confirm(ps, wl);
    const Widget* h = wl.at(mx, my);
    if (h && h->id == kCfOkId && h->on_release) h->on_release();
}

void SpreadChrome::layout_confirm(const PageSpace& ps, WidgetList& wl) const {
    // Style 9003 (0x4A5800 "Generating new city. Please wait.....") has no button and
    // nothing to click.
    if (bx_.confirm.buttons == kConfirmNoButtons) return;
    if (confirm_button_frame(bx_.confirm.buttons) >= 0) {
        // The one-button message box — its button closes it. The PRESS
        // latches the face (0x4A6060, the click sound with it); the reply (message 7,
        // the box closes) is the release over the same id, run by confirm_track.
        Widget& ok = wl.add(kCfOkId,
               confirm_single_rect(ps, bx_.app.assets, bx_.confirm.buttons),
               [this] {
                   bx_.cues.play(UiCue::Click);
                   bx_.confirm.held = true;
               });
        ok.on_release = [this] {
            auto fn = std::move(bx_.confirm.on_yes);
            bx_.confirm = BookConfirm{};
            if (fn) fn();
        };
        return;
    }
    // The dialog is modal — YES fires the stored verb
    // commit (the retail book[1327] confirm callback slot), NO tears down.
    wl.add(kCfYesId, page_widget(ps, kCfYesX, kCfYesY, kCfBtnW, kCfBtnH),
           [this] {
               auto fn = std::move(bx_.confirm.on_yes);
               bx_.confirm = BookConfirm{};
               if (fn) fn();
           });
    wl.add(kCfNoId, page_widget(ps, kCfNoX, kCfNoY, kCfBtnW, kCfBtnH),
           [this] {
               confirm_decline(bx_.confirm);   // NO runs on_no
               bx_.cues.play(UiCue::Click);
               std::printf("[drag] confirm declined\n");
           });
}

void SpreadChrome::layout_tabs(const PageSpace& ps, WidgetList& wl) const {
    BookState& clip = bx_.st;
    BookConfirm& cf = bx_.confirm;
    // Right tab strip (top-tab ids 704-707; every switch clears the pending
    // order-target first — 0x5B1B60(0) in the originals' shared tab map):
    // News (11,9), Graphs (12,12), City Map (2 right), Save&Load (13,13).
    wl.add(kTabRId0, page_widget(ps, ui::tab_rect_r(0)), [this, &clip, &cf] {
        set_pages(clip, cf, BookLeft::News, BookRight::Blank);
        clip.news_tab = 0;
        bx_.cues.play(UiCue::Click);
    });
    wl.add(kTabRId0 + 1, page_widget(ps, ui::tab_rect_r(1)),
           [this, &clip, &cf] {
               set_pages(clip, cf, BookLeft::Graphs, BookRight::Graphs);
               bx_.cues.play(UiCue::Click);
           });
    wl.add(kTabRId0 + 2, page_widget(ps, ui::tab_rect_r(2)),
           [this, &clip, &cf] {
               // City Maps SECTION: the retail 706 tab -> setMode(2,2)
               // full-spread map; re-click returns to the gang
               // spread (the 172-curl leg).
               if (clip.left_mode == BookLeft::Map)
                   set_pages(clip, cf, BookLeft::Gang, BookRight::Map);
               else
                   set_pages(clip, cf, BookLeft::Map, BookRight::Map);
               clip.map_dirty = true;
               bx_.cues.play(UiCue::Click);
           });
    wl.add(kTabRId0 + 3, page_widget(ps, ui::tab_rect_r(3)),
           [this, &clip, &cf] {
               set_pages(clip, cf, BookLeft::SaveLoad, BookRight::SaveLoad);
               clip.sl_status.clear();
               bx_.cues.play(UiCue::Click);
           });
    // Left tab strip (ids 700-703): Gang (3,2) / Accountant (7,2) / Lawyer
    // (8,8) / Diplomacy (14,·).
    wl.add(kTabLId0, page_widget(ps, ui::tab_rect_l(0)), [this, &clip, &cf] {
        set_pages(clip, cf, BookLeft::Gang, BookRight::Map);
        bx_.cues.play(UiCue::Click);
    });
    // Accountant = the LEFT accountant page beside the city map
    // (0x5E5E70 case 701: setMode(7,2)); the accountant handler 0x5E84B0
    // has no 701 arm, so the tab is inert on its own page.
    wl.add(kTabLId0 + 1, page_widget(ps, ui::tab_rect_l(1)),
           [this, &clip, &cf] {
               bx_.cues.play(UiCue::Click);
               if (clip.left_mode == BookLeft::Accountant) return;
               set_pages(clip, cf, ui::kLeftTabPages[1].left,
                         ui::kLeftTabPages[1].right,
                         page_specialist_retained(bx_.app.world,
                                                  ui::kLeftTabPages[1].left));
           });
    wl.add(kTabLId0 + 2, page_widget(ps, ui::tab_rect_l(2)),
           [this, &clip, &cf] {
               // Lawyer: setMode(8,2); without a lawyer the
               // 0x414BA0 guard keeps right 8. The reports start closed (0x6011B0).
               // The lawyer page's own press map has no arm for its tab (0x5E8D70).
               bx_.cues.play(UiCue::Click);
               if (clip.left_mode == BookLeft::Lawyer) return;
               set_pages(clip, cf, BookLeft::Lawyer, BookRight::Map,
                         lawyer_retained(bx_.app.world));
               clip.lawyer_status.clear();
           });
    wl.add(kTabLId0 + 3, page_widget(ps, ui::tab_rect_l(3)),
           [this, &clip, &cf] {
               clip.dip_list = false;
               set_pages(clip, cf, BookLeft::Diplomacy, BookRight::Diplomacy);
               bx_.cues.play(UiCue::Click);
           });
}

void SpreadChrome::layout_curls(const PageSpace& ps, WidgetList& wl) const {
    // (LAY-2): the curls are tested FIRST on every page (0x58F100: records +350
    // and +364 of the right-page common table, before the left-page switch and the hotkeys),
    // through their button faces (fr123 / fr121 at record + hotspot, plus the frame's mask).
    const PieceHit bot = curl_piece(bx_.app.assets, ps, true);
    // (par.8): while PLANNING the bottom curl is the retail "Hit the
    // streets!" button - record +350 of the right-page common table, hit test 0x58F100 -> widget
    // 400; every view's dispatcher turns 400 into the week request (+17048 = 4), and update
    // 0x5E4500 case 4 raises "Begin the Working Week?" (0x406631 -> 0x5EE370) - the commit waits
    // behind that confirm.
    if (bx_.app.world.planning())
        bot.add(wl, kHitStreetsId, [this] {
            if (hooks_.begin_week) hooks_.begin_week();
        });
    // The corner curls are two fixed buttons on every page (0x58F100): the
    // bottom one (record +350) is widget 400, "Hit the streets!" - the begin-week request (above),
    // live only while planning (retail has no mid-week Organizer, so the QA-only mid-week book
    // has no bottom-curl action) - and the top one (record +364) is widget 438, the Help '?'
    // toggle (0x5E4500; handled in help_click). Neither returns to the city: the
    // recode's context return / close (kCurlId) is gone.
}

void SpreadChrome::layout_tail(const PageSpace& ps, WidgetList& wl) const {
    BookState& clip = bx_.st;
    // The spine bookmarks 739-741 = Pool / Vehicles
    // / Weapons (0x5E5E70 psL104-153). Closed (latch 0) -> open: 739 the
    // Hoods page (setMode(0,5)); 740 / 741 the Resources page with its
    // vehicle / weapon section up, targeting the selected lieutenant
    // (+15184 = 0, +15172 = +316). Lit (latch 1) -> close: 739 / 740
    // restore the right half (setMode(0,1)), 741 both (setMode(1,1)).
    // Each left page's handler has its own arms, and a page
    // with none lays none out (a press in the gutter there reached the gang
    // page's arms, and over the City Maps spread it took the map's press):
    //  - gang 0x5E5E70: all three, as above;
    //  - Accountant 0x5E84B0: 740 only (+15184 = 1, his vehicles; lit ->
    //    setMode(0,1));
    //  - Lawyer 0x5E8D70: 740 only (+15184 = 2, the lawyer's vehicles; lit ->
    //    setMode(0,1));
    //  - Resources 0x5E98F0: 739 unlit -> setMode(3,2) + 0x4181C0 (the gang
    //    page and the Hoods page), lit -> nothing; 740 / 741 unlit -> Enter
    //    Vehicles / Weapons with +15184 = 0, lit -> setMode(1,1);
    //  - City Maps 0x5E52D0, the target map 0x5E5920, Diplomacy 0x5ECBA0,
    //    the graphs 0x5EB900, the paper 0x5EB600, the objectives: none.
    const BookLeft lp = clip.left_mode;
    const bool gang_bm = lp == BookLeft::Gang;
    const bool res_bm = lp == BookLeft::Resources;
    const bool card_bm = lp == BookLeft::Accountant || lp == BookLeft::Lawyer;
    // (lane PAY1): the pool bookmark 739 is state 2 while the Hoods register is
    // empty (+15068 := 2 on +9796 == 0, 0x5FF5E0 0x600EF0): no press.
    const bool pool_empty = pool_hoods(bx_.app.world).empty();
    // (LAY-7): the strip's own hit (0x62ACA0 via 0x40569B, ui_book-14 S3): the inclusive
    // fr1-sized item boxes clipped to the fr0 plate, plate swallow = 10, a state-2 clip = 11
    // (inert, cursor 9). Without the art the old 640 rects, no swallow.
    const StripHit bm = bookmark_strip(bx_.app.assets, ps);
    const bool bm_art = bm.plate != nullptr && bm.lit != nullptr;
    bool bm_any = false;
    for (int i = 0; i < 3; ++i) {
        if (!gang_bm && !res_bm && !(card_bm && i == 1)) continue;
        bm_any = true;
        // State 2: 739 while the Hoods register is empty (PAY1), 740 / 741 on the gang page
        // with no lieutenant (0x5E6C20 L64 / L68, kept). 740 on the
        // accountant and the lawyer page without that man, or with him held (+15069 := 2, 0x601020 /
        // 0x6011B0; 0x5E8D70 case 740 acts on 0 and 1 only).
        const bool dead = (i == 0 && pool_empty) || (i > 0 && gang_bm && clip.roster.empty()) ||
                          (card_bm && !page_specialist_free(bx_.app.world, lp));
        const WidgetRect brect = bm_art ? bm.item(ui::kBBmItem[i]) : page_widget(ps, ui::kBmHit[i]);
        if (dead) {
            wl.add(kBmPoolId + i, brect).live = false;
            continue;
        }
        wl.add(kBmPoolId + i, brect,
               [this, &clip, i] {
                   bx_.cues.play(UiCue::Click);
                   const BookLeft l = clip.left_mode;
                   BookConfirm& cf = bx_.confirm;
                   if (ui::bookmark_lit(i, clip.right_mode,
                                        clip.res_section)) {
                       if (l == BookLeft::Resources) {
                           if (i != 0) {
                               set_pages(clip, cf, BookLeft::Restore,
                                         BookRight::Restore);
                               // 0x5E98F0 (@0x5E9B33-@0x5E9B59): a restore that
                               // lands on right 6 selects report 5 (+5324 := 5); the right
                               // page's stash +288 := 2 either way.
                               if (clip.right_mode == BookRight::Personnel)
                                   clip.report_tab = 5;
                               clip.prev_right = BookRight::Map;
                           }
                           return;
                       }
                       set_pages(clip, cf,
                                 i == 2 ? BookLeft::Restore : l,
                                 BookRight::Restore);
                       // 0x5E5E70 case 739 (@0x5E66E5-@0x5E66F5): the same +5324 := 5 when the
                       // pool bookmark's restore lands on right 6 (740 / 741 set nothing).
                       if (i == 0 && clip.right_mode == BookRight::Personnel)
                           clip.report_tab = 5;
                       return;
                   }
                   if (i == 0) {
                       set_pages(clip, cf,
                                 l == BookLeft::Resources ? BookLeft::Gang : l,
                                 BookRight::Hoods);
                       return;
                   }
                   // Enter Vehicles 0x5312D0 (+15184 = 1 from the
                   // accountant, 2 from the lawyer) / Enter Weapons 0x531030
                   // = setMode(10,10); already on the spread only the
                   // section switches.
                   if (i == 1)
                       ResourcesPage::enter_vehicles(
                           clip, cf,
                           l == BookLeft::Accountant ? 1
                           : l == BookLeft::Lawyer   ? 2
                                                     : 0);
                   else
                       ResourcesPage::enter_weapons(clip, cf);
               });
    }
    if (bm_any && bm_art) {
        // 0x62ACA0: on the plate with no item = 10, swallowed (cursor 8). The plate's
        // mask (0x6A1420) keeps its transparent rows off the spine widget (230).
        const int cx = bm.rx + bm.plate->hotspot_x, cy = bm.ry + bm.plate->hotspot_y;
        Widget& pw = wl.add(kBmPlateId, {bm.wx(cx), bm.wy(cy), bm.wx(cx + bm.plate->w) - bm.wx(cx),
                                         bm.wy(cy + bm.plate->h) - bm.wy(cy)});
        const assets::Sprite* sp = bm.plate;
        const int px0 = cx, py0 = cy, pox = ps.ox, poy = ps.oy;
        const float pse = ps.s;
        pw.mask = [sp, px0, py0, pox, poy, pse](int x, int y) {
            const int gx = static_cast<int>(std::floor(static_cast<float>(x - pox) / pse)) - px0;
            const int gy = static_cast<int>(std::floor(static_cast<float>(y - poy) / pse)) - py0;
            return gx >= 0 && gy >= 0 && gx < sp->w && gy < sp->h &&
                   sp->pixels[static_cast<std::size_t>(gy) * static_cast<std::size_t>(sp->w) +
                              static_cast<std::size_t>(gx)].a != 0;
        };
    }
    // Roster spine tabs (ids 709-716): only rows that exist are live ids.
    // And only where the strip is drawn. Retail has an arm for
    // them in the gang handler 0x5E5E70 (> 0x5EE200, +316) and the
    // Resources handler 0x5E98F0 (+15172) alone: the accountant
    // 0x5E84B0, the lawyer 0x5E8D70, the City Maps 0x5E52D0 and the graphs
    // 0x5EB900 have none, and on Diplomacy 0x5ECBA0 ids 709-713 are that
    // page's own gang tabs (+17076). Laid out on every left page, a press in
    // the strip there changed the selected lieutenant unseen.
    // (LAY-1): the strip is tested by 0x62A940 (gang, 0x58F810 L113) / 0x62ACA0 (Resources,
    // 0x591800 L8, only while +15184 == 0): all EIGHT tabs answer whether or not a lieutenant
    // holds the slot (n = 8), the plate answers 10. An empty tab only clicks (0x5E5E70);
    // on Resources it is state 2 (11: no sound, cursor 9).
    const bool res_page = clip.left_mode == BookLeft::Resources;
    const bool roster_tabs = clip.left_mode == BookLeft::Gang || (res_page && clip.res_target == 0);
    if (roster_tabs) {
        const RosterHit rh{bx_.app.assets, ps};
        const std::size_t n_tabs = rh.art ? 8 : clip.roster.size();
        for (std::size_t ti = 0; ti < n_tabs; ++ti) {
            const int i = static_cast<int>(ti);
            if (ti >= clip.roster.size()) {
                Widget& w = wl.add(kRosterId0 + i, rh.tab(ti));
                if (res_page) {
                    w.live = false;
                } else {
                    w.on_click = [this] { bx_.cues.play(UiCue::Click); };
                }
                continue;
            }
            wl.add(kRosterId0 + i, rh.tab(ti), [this, &clip, i] {
                   if (clip.left_mode == BookLeft::Resources && clip.roster_sel != i)
                       ResourcesPage::lieutenant_changed(clip);
                   clip.roster_sel = i;
                   // "reverting = click the lieutenant's tab".
                   clip.team_sel = SIZE_MAX;
                   clip.order_pref = SIZE_MAX;
                   // GU28: 0x5EE200 closes the OLD record's flags (0x416C90(1)); the
                   // new record's rows are already down (every leave closes them), so the sheet
                   // the new tab shows is: with the Reports column on report 5 (+5217 == 1,
                   // +5324 == 5) the list (+62 := 1, +5203 := 0), the mode left alone;
                   // else +17913 ? 0x417390(1) (the skills sheet, rec +50; the tab has its
                   // lieutenant, rec +20) : 0x417780(1) (the list).
                   if (clip.left_mode == BookLeft::Gang)
                       clip.show_skills = !clip.book_open && clip.report_tab == 5
                                              ? false
                                              : clip.skills_mode;
                   // With a card up 0x5EE200 -> 0x5B68C0 runs
                   // 0x5B6900(0), which also re-derives the crew cap for
                   // the new lieutenant (the spinner itself stays).
                   if (clip.order_pending >= 0) card_crew_cap(clip, bx_.app.world);
                   bx_.cues.play(UiCue::Click);
               });
        }
        if (rh.art) wl.add(kRosterPlateId, rh.plate());
    }
    // The spine plate is the Clipboard button (rec +2074: id 230,
    // tooltip 114; 0x5E5E70 / 0x5E84B0 / 0x5E8D70, guard !+11444).
    if (!clip.cb.open && (clip.left_mode == BookLeft::Gang ||
                          clip.left_mode == BookLeft::Accountant ||
                          clip.left_mode == BookLeft::Lawyer)) {
        const auto& spine = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
        int w = ps.W(24), h = ps.W(24);
        if (spine && 99 < spine->size()) {
            w = static_cast<int>(static_cast<float>((*spine)[99].w) * (ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f));
            h = static_cast<int>(static_cast<float>((*spine)[99].h) * (ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f));
        }
        wl.add(kClipOpenId, WidgetRect{ps.BX(ui::kBSpine), ps.BY(ui::kBSpine), w, h}, [this] {
            bx_.cues.play(UiCue::Click);
            clipboard_open(bx_);
        });
    }
}

bool SpreadChrome::help_live(const PageSpace& ps, float mx, float my) const {
    if (!sh_.help_popup.empty()) return true;
    // The top curl (record +364, widget 438) on every page, the vault included.
    // Through the curl record's face (curl_piece).
    return curl_piece(bx_.app.assets, ps, false).over(mx, my);
}

HelpClick SpreadChrome::help_click(const PageSpace& cps, float click_x,
                                   float click_y) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const auto& help_topics = bx_.app.assets.help_topics;
    bool& help_mode = sh_.help_mode;
    std::string& help_popup = sh_.help_popup;
    const ui::PageProbe hit{cps, click_x, click_y};
    // In-game HELP: an open topic popup dismisses on any click; the
    // "?" (baked on the top-right curl, retail widget 438) arms/disarms
    // help mode; with help armed the NEXT click "explains this" — the
    // clicked widget's authored Help.dat topic (record help ids are
    // 1-based: array row = id - 1; anchors pinned live this wave: 99
    // LIEUTENANTS / 131 LIEUTENANT TAB / 398 POOL / 144 REPORTS / 145
    // ORDERS / 115 LIEUTENANT NAME).
    if (!help_popup.empty()) {
        help_popup.clear();
        bx_.cues.play(UiCue::Click);
        return HelpClick::Done;
    }
    bool consumed = false;
    // The top curl toggles help mode on every page (0x5E4500: click, flip
    // dword_7C0BD8, redraw); in help mode its press shows Help.dat row 1 (the record's help id
    // 2) and the bottom curl's row 108 (id 109), whatever the page (0x5E4500).
    const bool top_curl = curl_piece(bx_.app.assets, cps, false).over(click_x, click_y);
    const int curl_topic = !help_mode ? -1
                           : top_curl ? 1
                           : curl_piece(bx_.app.assets, cps, true).over(click_x, click_y) ? ui::kHitStreetsHelp
                                                  : -1;
    if (top_curl && !help_mode) {
        help_mode = true;
        bx_.cues.play(UiCue::Click);
        consumed = true;
    }
    if (!consumed && help_mode && ((!clip.news && !clip.saveload) || curl_topic >= 0)) {
        int topic = curl_topic;
        for (int i = 0; i < 4 && topic < 0; ++i)
            if (hit(ui::tab_rect_l(i))) topic = 99 + i;
        for (int i = 0; i < 4 && topic < 0; ++i)
            if (hit(ui::tab_rect_r(i))) topic = 103 + i;
        const AppAssets& ca = bx_.app.assets;
        // Any of the eight tab rects (empty tabs and Resources included) -> 131; the
        // plate gap gives no topic (0x58F810 0x591800).
        if (topic < 0 && (clip.left_mode == BookLeft::Gang ||
                          (clip.left_mode == BookLeft::Resources && clip.res_target == 0))) {
            const RosterHit rh{ca, cps};
            if (rh.over(click_x, click_y) >= 0) topic = 131;
        }
        // REPORTS is tested first (0x58F810 L103 before L106). An empty roster has no
        // ORDERS on the gang page (state 2: 0x5E6C20).
        if (topic < 0 && tog_piece(ca, cps, true).over(click_x, click_y)) topic = 144;
        if (topic < 0 && !(clip.left_mode == BookLeft::Gang && clip.roster.empty()) &&
            tog_piece(ca, cps, false).over(click_x, click_y))
            topic = 145;
        // + the id - 1 caption rule: bookmark help 399+i ->
        // Help.dat rows 398+i (Pool / Vehicles / Weapons; the old 399
        // named the Vehicles topic on the Pool clip). The strip's own boxes.
        {
            const StripHit bmh = bookmark_strip(ca, cps);
            const bool bm_art = bmh.plate != nullptr && bmh.lit != nullptr;
            for (int i = 0; i < 3 && topic < 0; ++i)
                if (bm_art ? bmh.over_item(ui::kBBmItem[i], click_x, click_y) : hit(ui::kBmHit[i]))
                    topic = ui::kBmHelp0 + i;
        }
        // The accountant page's records (help u16 - 1): the four
        // card buttons 356..359 -> rows 355..358, the Reports strip
        // 360+i -> 359+i, the Orders strip 365 -> 364; the ledger's close
        // control 146 (help 160 -> row 159 "Close Page").
        if (topic < 0 && clip.left_mode == BookLeft::Accountant) {
            for (int k = 0; k < 4 && topic < 0; ++k)
                if (ll_btn(ca, cps, ui::kBCardBtn[k],
                           static_cast<std::size_t>(k == 0 ? 6 : k == 1 ? 9 : k == 2 ? 18 : 14), k == 3)
                        .over(click_x, click_y))
                    topic = kAcctBtnCap[k];
            const int n = clip.acct_strip == BookState::kAcctStripReports
                              ? kAcctReports
                              : 1;
            for (int i = 0; i < n && topic < 0; ++i)
                if (hit.berth(ui::rep_tab_b(i), 34, 34))
                    topic = n == 1 ? kAcctAuditOrderCap
                                   : kAcctReportCap0 + i;
            // The name rows +98/+118/+138 (120,63..109) carry help 355
            // (the wplace2 p bytes 0x0163) -> row 354.
            if (topic < 0 && hit(120, 63, 90, 46)) topic = 354;
        }
        if (topic < 0 && clip.right_mode == BookRight::Ledger &&
            ui::point_in_rect(click_x, click_y, cps.BX(ui::kBLedgerClose),
                              cps.BY(ui::kBLedgerClose), cps.W(22),
                              cps.W(21)))
            topic = ui::kLedgerCloseHelp;
        if (topic < 0 && clip.left_mode != BookLeft::Accountant &&
            hit(120, 46, 130, 62))
            topic = 115;
        if (topic < 0 && clip.left_mode == BookLeft::Gang &&
            !clip.book_open) {
            for (int t = 0; t < ui::kRepTabs && topic < 0; ++t)
                if (hit.berth(ui::rep_tab_b(t), 34, 34))
                    topic = ui::kRepTipBase + t;
        }
        if (topic < 0 && clip.left_mode == BookLeft::Gang &&
            clip.book_open) {
            // GL1: the strips' own hit (book/strip_hit.h).
            const AppAssets& ha = bx_.app.assets;
            const StripHit cat_hit{cps, book_bank(ha, cps.hi, ha.mg_ll), ui::kBCatCol,
                                   ui::kCatBaseFr, ui::kCatLitFr};
            for (int i = 0; i < 4 && topic < 0; ++i)
                if (cat_hit.over_item(ui::cat_tab_b(i), click_x, click_y))
                    topic = 152 + i;
            if (topic < 0 && clip.right_mode == BookRight::Map &&
                !clip.roster.empty()) {
                const ui::VerbCat& hc =
                    ui::kVerbCats[clip.book_cat];
                const StripHit verb_hit{cps, book_bank(ha, cps.hi, ha.mg_lr),
                                        ui::kBVerbStrip, hc.base_fr, hc.lit_fr};
                for (int j = 0; j < hc.count && topic < 0;
                     ++j)
                    if (verb_hit.over_item(ui::verb_slot_b(ui::kBVerbStrip, j),
                                           click_x, click_y))
                        topic = static_cast<int>(
                            hc.verbs[j].caption);
            }
        }
        if (topic < 0 && clip.right_mode == BookRight::Graphs) {
            for (int t = 0; t < 11 && topic < 0; ++t)
                if (hit(ui::graph_icon_x(t),
                        ui::kGraphIconY - 2, ui::kGraphIconW,
                        ui::kGraphIconH))
                    topic = t < 6    ? 442 + t
                            : t == 6 ? -2
                                     : 441 + t;   // 448+ views
        }
        if (topic < 0 && clip.right_mode == BookRight::Court &&
            mw_corner_piece(bx_.app.assets, cps).over(click_x, click_y))
            topic = 159;   // Record +200, help 160 -> row 159 "Close Page"
        // Open the topic (the 0x589F90 miss string covers
        // unmapped/empty rows) and disarm the mode.
        if (topic >= 0 &&
            static_cast<std::size_t>(topic) <
                help_topics.size() &&
            !help_topics[static_cast<std::size_t>(topic)]
                 .empty())
            help_popup =
                help_topics[static_cast<std::size_t>(topic)];
        else
            help_popup =
                "Sorry, No help available on this topic.";
        help_mode = false;
        bx_.cues.play(UiCue::Click);
        std::printf("[help] topic %d opened\n", topic);
        return HelpClick::Done;
    }
    return consumed ? HelpClick::Toggled : HelpClick::None;
}

void SpreadChrome::draw_spread(const BookPaint& p) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const auto& mg_ll = a.mg_ll; const auto& mg_ll1 = a.mg_ll1;
    const auto& mg_lr = a.mg_lr; const auto& mg_lr1 = a.mg_lr1;
    // Spread background + page furniture (§3). At 800 the LL1 fr0
    // base is the LEFT page only and LR1 fr0 completes the spread
    // (the recode draws both on both rungs — same composition).
    p.put_hotB(mg_ll1, 0, ui::kBSpreadL);
    if (ps.hi) p.put_hotB(mg_lr1, 0, ui::kBSpreadR);
    p.put_hotB(mg_ll, 0, ui::kBTabL);          // left tab strip base
    const auto tab_lit = [&](const std::optional<assets::SpriteBank>& bank,
                             const ui::B& base, int i) {
        const ui::B it{static_cast<short>(base.x6 + ui::kTabOffX6[i]), ui::kTabOffY6,
                       static_cast<short>(base.x8 + ui::kTabOffX8[i]), ui::kTabOffY8};
        p.put_hotB(bank, 1 + static_cast<std::size_t>(i), it);
    };
    {   // active left tab (t4 offsets 0/68/136/204, y 2)
        // B23: 0x477E70 and 0x4780F0 force no left tab lit; 0x4766B0 (Resources)
        // lights its target's tab (+15184).
        const int lt = clip.saveload || clip.left_mode == BookLeft::Graphs ? -1
                       : clip.left_mode == BookLeft::Resources             ? clip.res_target
                       : clip.left_mode == BookLeft::Diplomacy             ? 3
                       : clip.left_mode == BookLeft::Lawyer                ? 2
                       : clip.left_mode == BookLeft::Accountant            ? 1
                                                                           : 0;
        if (lt >= 0 && lt < 4) tab_lit(mg_ll, ui::kBTabL, lt);
    }
    p.put_hotB(mg_lr, 0, ui::kBTabR);          // right tab strip base
    if (clip.saveload)   // Save&Load tab active (i=3)
        tab_lit(mg_lr, ui::kBTabR, 3);
    else if (clip.right_mode == BookRight::Graphs)   // Graphs (i=1)
        tab_lit(mg_lr, ui::kBTabR, 1);
    else if (clip.right_mode == BookRight::Map)      // City Map (i=2)
        tab_lit(mg_lr, ui::kBTabR, 2);
    p.put_hotB(mg_lr, 121, ui::kBCurlTop);     // top curl (0x6A0820 adds the hotspot: 640 hot (-1,0))
    p.put_hotB(mg_lr, 123, ui::kBCurlBot);     // bottom curl (B23: hot (1,-13) at 800)
    // Orders-mode category column (the retail 729-732 tab strip:
    // LieutLeft fr83 plate at (243,44)/(307,51), offsTab-2 slots, lit
    // fr53+i on the selected tab — state-0 tabs show their baked
    // faces). Drawn BEFORE the spine plate, the 0x46FD00 record
    // order, so the binding art overlays the column's right band.
    if (!clip.saveload && clip.left_mode == BookLeft::Gang &&
        clip.book_open && !clip.roster.empty()) {
        p.put_hotB(mg_ll, ui::kCatBaseFr, ui::kBCatCol);
        if (ps.hi)
            p.put_at(mg_ll,
                   ui::kCatLitFr + static_cast<std::size_t>(clip.book_cat),
                   ps.BX(ui::kBCatCol) +
                       static_cast<int>(ui::kCatItemX8 * ps.s),
                   ps.oy + static_cast<int>(
                               ui::kCatItemY8[clip.book_cat] * ps.s),
                   true);
        else
            p.put_hot(mg_ll,
                    ui::kCatLitFr +
                        static_cast<std::size_t>(clip.book_cat),
                    ui::kCatColX + ui::kCatSlotX,
                    ui::kCatColY + ui::kCatSlotY[clip.book_cat]);
    } else if (!clip.saveload && clip.left_mode == BookLeft::Gang &&
               !clip.roster.empty()) {
        // REPORTS BOOK column (retail widget-118 state, ids
        // 719-724): the fr82 plate carries the six baked tab faces
        // (order sheets / sheet pair / gravestone / rival / jail
        // bars / recruits); the authored lit face fr41+t marks the
        // selected report. Shown while the orders book is CLOSED —
        // the retail default left-column state (+5217=1).
        p.put_hotB(mg_ll, ui::kRepBaseFr, ui::kBCatCol);
        if (clip.report_tab >= 0) {
            if (ps.hi)
                p.put_at(mg_ll,
                       ui::kRepLitFr +
                           static_cast<std::size_t>(clip.report_tab),
                       ps.BX(ui::kBCatCol) +
                           static_cast<int>(ui::kCatItemX8 * ps.s),
                       ps.oy +
                           static_cast<int>(
                               ui::kRepItemY8[clip.report_tab] * ps.s),
                       true);
            else
                p.put_hot(mg_ll,
                        ui::kRepLitFr +
                            static_cast<std::size_t>(clip.report_tab),
                        ui::kCatColX + ui::kCatSlotX,
                        ui::kRepItemY6[clip.report_tab]);
        }
        // An empty report's tab is greyed, frB = LL fr47+i (0x5FF5E0).
        if (report_enabled_)
            for (int t = 0; t < ui::kRepTabs; ++t) {
                if (report_enabled_(t) || t == clip.report_tab) continue;
                if (ps.hi)
                    p.put_at(mg_ll, 47 + static_cast<std::size_t>(t),
                             ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                             ps.oy + static_cast<int>(ui::kRepItemY8[t] * ps.s), true);
                else
                    p.put_hot(mg_ll, 47 + static_cast<std::size_t>(t),
                              ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[t]);
            }
    }
    // Spine plate + bookmark clips (row-1): the
    // capsule base fr0 carries the three PLAIN circles (the ref4 idle
    // look); a red-ring lit face fr1+i draws ONLY while that clip's
    // section is open (ref3: one ring). The old unconditional loop
    // stamped all three lit faces every frame — three permanent
    // "deny" medallions down the gutter. fr100 lights the order-sheet
    // medallion while the orders panel is up. The gun clip (i=2) has
    // no surface and never lights (identity note)
    // the three clips are Pool / Vehicles / Weapons.
    draw_spine(p);
}

// Also redrawn after the Accountant / Lawyer column plates (0x4747C0 /
// 0x475570 draw the strip first, then +2074 and +2088).
void SpreadChrome::draw_spine(const BookPaint& p) const {
    const BookState& clip = bx_.st;
    const AppAssets& a = bx_.app.assets;
    const auto& mg_ll = a.mg_ll;
    const auto& mg_spres = a.mg_spres;
    p.putB(mg_ll,
         ui::spine_plate_fr(clip.cb.open),
         ui::kBSpine);
    if (mg_spres) {
        // 0x629B10: every face through 0x6A0820, which adds the frame's hotspot.
        p.put_hotB(mg_spres, 0, ui::kBBmBase);
        // (lane PAY1): the strip record +2088 (0x7A62E8: t7, SP_Res base fr0, lit
        // fr1+i, dim fr4+i, n 3, id 739) draws item 0 dim while the Hoods register is
        // empty (state +15068 = 2; leaving the Hoods page resets it, 0x414BA0 L575).
        const bool pool_empty = pool_hoods(bx_.app.world).empty();
        // 0x601020 / 0x6011B0, the entry of the accountant and the lawyer page: 739 and 741
        // are state 2 (+15068 / +15070), 740 without that man or with him held (+15069).
        const bool card_bm = clip.left_mode == BookLeft::Accountant || clip.left_mode == BookLeft::Lawyer;
        const bool card_free = !card_bm || page_specialist_free(bx_.app.world, clip.left_mode);
        for (int i = 0; i < 3; ++i) {
            if (card_bm) {
                if (i != 1 || !card_free)
                    p.put_hotB(mg_spres, 4 + static_cast<std::size_t>(i), ui::kBBmItem[i]);
                continue;
            }
            if (i == 0 && pool_empty && clip.right_mode != BookRight::Hoods) {
                p.put_hotB(mg_spres, 4, ui::kBBmItem[0]);
                continue;
            }
            // 740 / 741 are state 2 on the gang page with no lieutenant (0x5E6C20 L64 /
            // L68): the dim face fr4 + i (0x629B10).
            if (i > 0 && clip.left_mode == BookLeft::Gang && clip.roster.empty()) {
                p.put_hotB(mg_spres, 4 + static_cast<std::size_t>(i), ui::kBBmItem[i]);
                continue;
            }
            if (ui::bookmark_lit(i, clip.right_mode, clip.res_section))
                p.put_hotB(mg_spres, 1 + static_cast<std::size_t>(i),
                     ui::kBBmItem[i]);
        }
    }
}

void SpreadChrome::draw_confirm(const BookPaint& p) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const BookConfirm& book_confirm = bx_.confirm;
    const auto& ui_font = a.ui_font;
    if (!book_confirm.active) return;
    // Up to seven rivals can change stance together. Grow upward from
    // the normal OK button so its mouse and keyboard handling stays intact.
    if (ui_font && !book_confirm.diplomacy_lines.empty()) {
        float ts = ps.ts;
        int width = ps.W(kCfPlW);
        for (const auto& line : book_confirm.diplomacy_lines) {
            const int pixels = ui_font->text_width(line, ts);
            if (pixels > ps.W(560))
                ts *= static_cast<float>(ps.W(560)) / static_cast<float>(pixels);
            width = std::max(width, ui_font->text_width(line, ts) + ps.W(24));
        }
        width = std::min(width, ps.W(600));
        const int step = ui_font->line_height(ts) + ps.W(3);
        const int centre = ps.X(kCfPlX + kCfPlW / 2);
        const int top = ps.Y(kCfYesY - 12) - step * (1 + static_cast<int>(book_confirm.diplomacy_lines.size()));
        const int height = ps.Y(kCfPlY + kCfPlH) - top;
        fill_rect_alpha(out, centre - width / 2, top, width, height, Rgba{212, 196, 160, 255}, 245);
        outline_rect(out, centre - width / 2, top, width, height, std::max(1, ps.W(2)), Rgba{74, 58, 30, 255});
        int y = top + ps.W(6);
        ui_font->draw_centred(out, centre, y, book_confirm.text, Rgba{122, 29, 18, 255}, ts);
        for (const auto& line : book_confirm.diplomacy_lines) {
            y += step;
            ui_font->draw_centred(out, centre, y, line, Rgba{40, 28, 12, 255}, ts);
        }
    } else {
        fill_rect_alpha(out, ps.X(kCfPlX), ps.Y(kCfPlY), ps.W(kCfPlW),
                        ps.W(kCfPlH), Rgba{212, 196, 160, 255}, 245);
        outline_rect(out, ps.X(kCfPlX), ps.Y(kCfPlY), ps.W(kCfPlW),
                     ps.W(kCfPlH), std::max(1, ps.W(2)),
                     Rgba{74, 58, 30, 255});
        if (ui_font) {
            // Greedy word wrap into the plaque width; each line drawn
            // CENTRED in the plaque. Corpus note: the
            // retail type-14 dialog left-anchors its wrapped text
            // (0x6A3380 draws at cursor+margin, space-justify only
            // when a line nearly fills), but its window HUGS the
            // prompt (0x5EE370 spawns 200x100 for this text) so the
            // block reads balanced; the recode's fixed 300-wide
            // plaque centres the line block to reproduce that look.
            int ty = ps.Y(kCfPlY + 8);
            std::istringstream ws(book_confirm.text);
            std::string word, line;
            const int avail = ps.W(kCfPlW - 20);
            const auto flush = [&]() {
                if (line.empty()) return;
                ui_font->draw_centred(out, ps.X(kCfPlX + kCfPlW / 2),
                                      ty, line, Rgba{40, 28, 12, 255},
                                      ps.ts);
                ty += ui_font->line_height(ps.ts) + 2;
                line.clear();
            };
            while (ws >> word) {
                const std::string cand =
                    line.empty() ? word : line + " " + word;
                if (!line.empty() &&
                    ui_font->text_width(cand, ps.ts) > avail) {
                    flush();
                    line = word;
                } else {
                    line = cand;
                }
            }
            flush();
        }
    }
    if (book_confirm.buttons == kConfirmNoButtons) return;   // Text only
    // A one-button message box paints its Buttons.spr face; the +1 (red-ringed)
    // twin while the press is latched (0x4A5730, 0x4A6060). Return-held is not
    // wired (needs a held-key state on the platform frame: NOT DONE).
    if (const int fr = confirm_button_frame(book_confirm.buttons); fr >= 0) {
        const WidgetRect r = confirm_single_rect(ps, a, book_confirm.buttons);
        // 0x4A5730: a slot with bit 0x80 draws frame (slot & 0x7F) + 1, the pressed face.
        const std::size_t shown = static_cast<std::size_t>(fr) + (book_confirm.held ? 1u : 0u);
        if (a.msgbox_buttons && shown < a.msgbox_buttons->size())
            draw_sprite_scaled(out,
                               (*a.msgbox_buttons)[shown],
                               r.x, r.y, r.w, r.h);
        return;
    }
    const auto cf_btn = [&](int x, int y, const char* lbl,
                            Rgba face) {
        fill_rect_alpha(out, ps.X(x), ps.Y(y), ps.W(kCfBtnW),
                        ps.W(kCfBtnH), face, 240);
        outline_rect(out, ps.X(x), ps.Y(y), ps.W(kCfBtnW),
                     ps.W(kCfBtnH), 1, Rgba{60, 44, 20, 255});
        if (ui_font)
            ui_font->draw_centred(
                out, ps.X(x + kCfBtnW / 2),
                ps.Y(y) +
                    (ps.W(kCfBtnH) - ui_font->line_height(ps.ts)) / 2,
                lbl, Rgba{34, 24, 10, 255}, ps.ts);
    };
    cf_btn(kCfYesX, kCfYesY, "YES", Rgba{170, 178, 128, 255});
    cf_btn(kCfNoX, kCfNoY, "NO", Rgba{188, 138, 118, 255});
}

void SpreadChrome::draw_curl_hint(const BookPaint& p, float mx,
                                  float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    (void)mx;
    (void)my;
    const auto& ui_font = a.ui_font; const auto& tip_font = a.tip_font;
    const auto& pal = a.pal;
    // Hover hint on the curls (posted by post_tips). U15: the hint is the
    // book's Tooltip (1000 ms, ui/tip_clock.h); the clock runs here once for
    // the frame unless the verb strip ran it (tip_step), then the curl's
    // text shows at the curl record's anchor (x + 5, y - 10) (d:
    // 0x62A6C0 L14 / L16), posted by post_tips.
    BookState& st = bx_.st;
    const int shown = tip_step(st, 0, 0, 0);
    // U17: on the Tooltip's own surface (0x42B0B0) at the anchor
    // the curl's button record gave when it showed (post_tips).
    // The vault (Game Options) paints no overlay pass, so its plate tips (the tab
    // strips, the button row) are drawn here too.
    if (shown != 0 && shown == st.tip_shown.id &&
        (st.tip_shown.style == BookState::kTipCurl ||
         (st.saveload && st.tip_shown.style == BookState::kTipPlate)) && pal) {
        const SprFont* hf = tip_font ? &*tip_font
                                     : (ui_font ? &*ui_font : nullptr);
        if (hf)
            draw_tip_surface(out, *hf, *pal, st.verb_tip.ax, st.verb_tip.ay,
                             st.tip_shown.text, ps.ts);
    }
}

std::string roster_tab_tip(const BookContext& bx, std::size_t ent) {
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size()) return {};
    const core::Entity& e = all[ent];
    const AppAssets& a = bx.app.assets;
    core::PersonName n;
    if (!core::person_name_parts(playing_names(bx.app.world, a), e, n)) {
        n.first = bx.wq.person_name(e);
        n.nick.clear();
        n.sur.clear();
    }
    return n.first + " \"" + n.nick + "\" " + n.sur + '\n' + e.team_name;
}

// A point in the active rung's canvas px -> window px (the same map as roster_tab_anchor).
static void rung_to_window(const PageSpace& ps, int cx, int cy, int& x, int& y) {
    x = ps.hi ? ps.ox + static_cast<int>(static_cast<float>(cx) * ps.s) : ps.X(cx);
    y = ps.hi ? ps.oy + static_cast<int>(static_cast<float>(cy) * ps.s) : ps.Y(cy);
}

void roster_tab_anchor(const AppAssets& a, const PageSpace& ps, int i, int& x, int& y) {
    static constexpr short kYOff6[8] = {6, 58, 110, 162, 214, 266, 318, 370};
    static constexpr short kYOff8[8] = {4, 68, 134, 199, 264, 329, 394, 459};
    const int k = std::clamp(i, 0, 7);
    // Frame 63 of the rung's LieutenantsLeftScreen bank (0x6A08C0 / 0x6A08D0:
    // the frame's width / height words).
    int fw = 33, fh = 52;
    const auto& bank = book_bank(a, ps.hi, a.mg_ll);
    if (bank && 63 < bank->size() && (*bank)[63].w > 0) {
        fw = (*bank)[63].w;
        fh = (*bank)[63].h;
    }
    const int rx = 11, ry = ps.hi ? 48 : 41;
    const int ux = rx + fw + 10;
    const int uy = ry + (fh >> 1) + (ps.hi ? kYOff8[k] : kYOff6[k]);
    // Rung pixels -> screen: the 640 rung's design map, the 800 set raw * s.
    x = ps.hi ? ps.ox + static_cast<int>(static_cast<float>(ux) * ps.s) : ps.X(ux);
    y = ps.hi ? ps.oy + static_cast<int>(static_cast<float>(uy) * ps.s) : ps.Y(uy);
}

void SpreadChrome::post_tips(const BookPaint& p, float mx, float my) const {
    BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const auto& tooltips = a.tooltips;
    // No tip is posted while a save / load is pending (0x42B940(0) latches the tip
    // object off for the two busy updates).
    if (clip.saveload && clip.opt.busy) return;
    // The curls (while PLANNING the bottom curl is the retail "Hit the
    // streets!" button, record +350, widget 400, tooltip 109 - Tooltips.dat
    // row 108; else the curls are the recode's context return / close).
    const bool on_bot = curl_piece(a, ps, true).over(mx, my);
    const bool on_top = curl_piece(a, ps, false).over(mx, my);
    if (on_top || on_bot) {
        // The top curl is the Help button (Tooltips.dat row 107, id 108), the bottom
        // one "Hit the streets!" (row 108): the same text in and out of planning.
        const bool top_tip = on_top;
        const std::size_t ht = static_cast<std::size_t>(top_tip ? ui::kHelpTip : ui::kHitStreetsTip);
        std::string curl_hint = ht < tooltips.size() && !tooltips[ht].empty()
                                    ? tooltips[ht]
                                    : std::string(top_tip ? "Help" : "Hit the streets!");
        // U17: the curls are button records of the right-page
        // common table: +350 the bottom (640 (599,427), 800 (747,555); id 400's
        // record, tooltip 109) and +364 the top (640 (598,0), 800 (748,0);
        // tooltip 108). 0x62A6C0 anchors the tip at (x + 5, y - 10); the
        // surface then clamps to the screen (0x42B600's tail).
        const bool bot = on_bot;
        const ui::B rec = bot ? ui::B{599, 427, 747, 555} : ui::B{598, 0, 748, 0};
        const ui::B at{static_cast<short>(rec.x6 + 5), static_cast<short>(rec.y6 - 10),
                       static_cast<short>(rec.x8 + 5), static_cast<short>(rec.y8 - 10)};
        tip_post(clip, bot ? kTipCurlBotId : kTipCurlTopId, ps.BX(at), ps.BY(at),
                 std::move(curl_hint), BookState::kTipCurl);
    }
    // The two top tab strips (ids 700-703 / 704-707), the records at gang +0 / right
    // common +0 ({x, y, bank 4, offsTab 4, count 4, id 700 / 704, help 100 / 104, tooltip 100 /
    // 104}; the exe's record bytes 0x7A5AC0 / 0x7A6310). The strip hit 0x62A940 sets the hovered
    // id to the record's tooltip id + the tab index (+5052 = i + a2[7]) = Tooltips.dat rows 99-106
    // (Lieutenants, Accountant, Lawyer, Diplomacy, Newspaper, Graphs, City Maps, Game Options),
    // and the offsTab-4 anchor (case 4): x = the record x + the t4 x offset of tab i, y = the record
    // y + the item frame's (frame 1 of the strip's bank) height + 5. The tab hover rects are the
    // recode's click rects (tab_rect_l / tab_rect_r).
    {
        const auto tab_tip = [&](bool right, int i) {
            const ui::PageRect pr = right ? ui::tab_rect_r(i) : ui::tab_rect_l(i);
            const WidgetRect r = page_widget(ps, pr);
            if (!point_in_rect(mx, my, r.x, r.y, r.w, r.h)) return false;
            const auto& bank = book_bank(a, ps.hi, right ? a.mg_lr : a.mg_ll);
            const ui::B& base = right ? ui::kBTabR : ui::kBTabL;
            int ih = pr.h;
            if (bank && 1 < bank->size() && (*bank)[1].h > 0) ih = (*bank)[1].h;
            const std::size_t row = static_cast<std::size_t>(ui::kTabTipRow0 + (right ? 4 : 0) + i);
            if (row >= tooltips.size() || tooltips[row].empty()) return true;
            const int cx = (ps.hi ? base.x8 + ui::kTabOffX8[i] : base.x6 + ui::kTabOffX6[i]);
            const int cy = (ps.hi ? base.y8 : base.y6) + ih + 5;
            int ax = 0, ay = 0;
            rung_to_window(ps, cx, cy, ax, ay);
            tip_post(clip, (right ? kTabRId0 : kTabLId0) + i, ax, ay, tooltips[row],
                     BookState::kTipPlate);
            return true;
        };
        for (int i = 0; i < 4; ++i)
            if (tab_tip(true, i)) break;
        for (int i = 0; i < 4; ++i)
            if (tab_tip(false, i)) break;
    }
    // The Most Wanted corner's "Close Page" (Tooltips row 159) at (x + 5, y - 10), shown
    // whenever the right page is 8 (0x58F100: no report need be open).
    if (clip.right_mode == BookRight::Court && !clip.news && !clip.saveload &&
        mw_corner_piece(a, ps).over(mx, my) && 159 < tooltips.size() && !tooltips[159].empty()) {
        const ui::B at{static_cast<short>(kBMwCorner.x6 + 5), static_cast<short>(kBMwCorner.y6 - 10),
                       static_cast<short>(kBMwCorner.x8 + 5), static_cast<short>(kBMwCorner.y8 - 10)};
        tip_post(clip, kMwCornerId, ps.BX(at), ps.BY(at), tooltips[159], BookState::kTipPlate);
    }
    // The roster tab's identity tip (0x58EFD0 gives a hovered roster
    // tab a text tip through 0x4081D9). U17: its text and anchor
    // are retail's (roster_tab_tip, roster_tab_anchor).
    const BizHover& spine_hover = sh_.spine_hover;
    // Every tab answers (0x58EFD0): an occupied tab the name chip, an EMPTY one
    // the generic caption "Lieutenant N" (Tooltips row 131 + i) at the same anchor; on the gang
    // page and on Resources while +15184 == 0.
    if (spine_hover.id > 0 && !clip.news && !clip.saveload && !sh_.drag.active() &&
        (clip.left_mode == BookLeft::Gang ||
         (clip.left_mode == BookLeft::Resources && clip.res_target == 0))) {
        const std::size_t ti = static_cast<std::size_t>(spine_hover.id - 1);
        int ax = 0, ay = 0;
        roster_tab_anchor(a, ps, static_cast<int>(ti), ax, ay);
        if (ti < clip.roster.size()) {
            tip_post(clip, kTipSpineId0 + static_cast<int>(ti), ax, ay,
                     roster_tab_tip(bx_, clip.roster[ti]), BookState::kTipPlate);
        } else if (131 + ti < tooltips.size() && !tooltips[131 + ti].empty()) {
            tip_post(clip, kTipSpineId0 + static_cast<int>(ti), ax, ay, tooltips[131 + ti],
                     BookState::kTipPlate);
        }
    }
    // A bookmark clip's caption (Tooltips rows 398 / 399 / 400), written by 0x62ACA0 before
    // the state test (so a dead clip still shows it) at the case-7 anchor (x - 55, y + yo[i]).
    if (!clip.news && !clip.saveload && !sh_.drag.active() &&
        (clip.left_mode == BookLeft::Gang || clip.left_mode == BookLeft::Resources ||
         clip.left_mode == BookLeft::Accountant || clip.left_mode == BookLeft::Lawyer)) {
        const StripHit bm = bookmark_strip(a, ps);
        if (bm.plate && bm.lit) {
            for (int i = 0; i < 3; ++i) {
                if (clip.left_mode != BookLeft::Gang && clip.left_mode != BookLeft::Resources &&
                    i != 1)
                    continue;
                if (!bm.over_item(ui::kBBmItem[i], mx, my)) continue;
                const std::size_t row = 398 + static_cast<std::size_t>(i);
                if (row < tooltips.size() && !tooltips[row].empty()) {
                    const ui::B at{static_cast<short>(ui::kBBmBase.x6 - 55), ui::kBBmItem[i].y6,
                                   static_cast<short>(ui::kBBmBase.x8 - 55), ui::kBBmItem[i].y8};
                    tip_post(clip, kTipBmId0 + i, ps.BX(at), ps.BY(at), tooltips[row],
                             BookState::kTipPlate);
                }
                break;
            }
        }
    }
}

void SpreadChrome::draw_overlays(const BookPaint& p, float mx,
                                 float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const auto& ui_font = a.ui_font; const auto& tip_font = a.tip_font;
    const auto& pal = a.pal;
    const std::string& help_popup = sh_.help_popup;
    const DragPayload& drag = sh_.drag;
    const auto cached_portrait = [this](std::uint32_t seed) {
        return hooks_.portrait ? hooks_.portrait(seed) : nullptr;
    };
    // In-game HELP surfaces: the topic popup (the retail case-11 popup: growing wrap, <= 6
    // lines — 0x589D80; the topic's ALL-CAPS heading is baked into
    // the Help.dat text). Any click dismisses (the input side).
    // No armed-mode banner - retail's book draws nothing for dword_7C0BD8 (the cursor 20,
    // 0x5FF080, is the only feedback; the strip's lit '?' is the hud's).
    if (!help_popup.empty() && ui_font) {
        // Wrap to the plaque width; grow the height to the line
        // count (cap ~10 — authored topics run longer than the
        // retail 6-line tutor snippets).
        const int plw = 340;
        std::vector<std::string> hl;
        {
            std::istringstream hs(help_popup);
            std::string ln;
            while (std::getline(hs, ln)) {
                std::istringstream wsv(ln);
                std::string w, cur;
                while (wsv >> w) {
                    const std::string cand =
                        cur.empty() ? w : cur + " " + w;
                    if (!cur.empty() &&
                        ui_font->text_width(cand, ps.ts) >
                            ps.W(plw - 24)) {
                        hl.push_back(cur);
                        cur = w;
                    } else {
                        cur = cand;
                    }
                }
                if (!cur.empty()) hl.push_back(cur);
                if (hl.size() >= 10) break;
            }
        }
        const int lh = ui_font->line_height(ps.ts);
        const int plh_px =
            static_cast<int>(hl.size()) * (lh + 2) + ps.W(24);
        const int px0 = ps.X(320) - ps.W(plw) / 2;
        const int py0 = ps.Y(240) - plh_px / 2;
        fill_rect_alpha(out, px0, py0, ps.W(plw), plh_px,
                        Rgba{212, 196, 160, 255}, 248);
        outline_rect(out, px0, py0, ps.W(plw), plh_px,
                     std::max(1, ps.W(2)), Rgba{74, 58, 30, 255});
        int hy = py0 + ps.W(10);
        for (std::size_t li = 0; li < hl.size(); ++li) {
            ui_font->draw(out, px0 + ps.W(12), hy, hl[li],
                          li == 0 ? Rgba{120, 30, 20, 255}
                                  : Rgba{40, 28, 12, 255},
                          ps.ts);
            hy += lh + 2;
        }
    }
    // The spine-tab identity tooltip (the popup caption plate style)
    // names the hovered roster tab's member in the telegram form so the tabs
    // read as PEOPLE without clicking.
    // U15: and the gang page's hover hints - the book's Tooltip (posted by
    // post_tips / GangPage::draw, shown by the clock tip_step ran this
    // frame) on the recode's plate at the anchor taken when it showed.
    if (clip.verb_tip.shown != 0 && clip.verb_tip.shown == clip.tip_shown.id &&
        clip.tip_shown.style == BookState::kTipPlate && !clip.news && !clip.saveload &&
        !drag.active() && pal) {
        // U17: the Tooltip's own surface (0x42B0B0) in place of
        // the recode's caption plate.
        const SprFont* cf =
            tip_font ? &*tip_font : (ui_font ? &*ui_font : nullptr);
        if (cf)
            draw_tip_surface(out, *cf, *pal, clip.verb_tip.ax, clip.verb_tip.ay,
                             clip.tip_shown.text, ps.ts);
    }
    // ---- the drag ghost (0x62F470 @0x62F684-0x62F6AD): each present draws the PAYLOAD
    // object (dword_80C3E0) frame dword_80C3B8 at the mouse point, the cursor over it. For the
    // person codes 1-6 the payload is the composed-person node of the source slot
    // (0x5ED7A0 -> 0x53EC30: `srcObj[+8]`, frame 0, offsets 0): the SAME portrait the slot shows
    // (tinted if the slot is), 1:1, top-left at the mouse - no backing, no outline, no offset
    // (the "Sprites.spr frame 0 plate" misread the draw). `ghost_seed` is the person's
    // id + 1, which the shell's hook maps to person_portrait: the very cache entry the page used.
    if (drag.active() && !is_resource_drag(drag.code) && mx >= 0.0f && my >= 0.0f) {
        if (const assets::Sprite* gs = cached_portrait(drag.ghost_seed)) {
            const int gw = ps.hi ? static_cast<int>(static_cast<float>(gs->w) * ps.s) : ps.W(gs->w);
            const int gh = ps.hi ? static_cast<int>(static_cast<float>(gs->h) * ps.s) : ps.W(gs->h);
            draw_sprite_scaled(out, *gs, static_cast<int>(mx), static_cast<int>(my), gw, gh);
        }
    }
}

}  // namespace goc::game::ui::book
