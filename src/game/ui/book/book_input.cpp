// The book's INPUT, moved out of run()'s PLAYING branch
// verbatim — the Organizer keys, the drag machine, the click /
// right-click / right-tap back-out, the spine hover and the draw
// pass's per-frame mirrors. The locals alias the book context under run()'s
// historical names.
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/book_screen.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/session.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/page_space.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"

namespace goc::game::ui::book {

// Retail type-14 dialog keyboard: RETURN presses the FIRST
// option (0x4A6060 — widgets 408..411, RETURN =
// first) = YES on the book confirm (begin-week / drag verbs).
void BookScreen::confirm_key(ActionFrame& act) {
    const BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    if (act.fired(Action::Confirm) && clip.open &&
        book_confirm.active) {
        auto fn = std::move(book_confirm.on_yes);
        book_confirm = BookConfirm{};
        if (fn) fn();
        act.consume(Action::Confirm);
    }
}

// The Organizer's Ctrl+Q (widget 420, 0x593080 -> 0x5E4500
// exit state 4 + the quit latch) leaves for the main menu with no
// confirm. The platform's Ctrl+Q also raises Esc (the street's overlay); the
// book eats that one. Like every key of 0x593080 it does nothing while the
// Clipboard's search box has the keyboard (`!dword_7B3B80`).
bool BookScreen::quit_chord(ActionFrame& act) {
    if (!bx_.st.open || !act.fired(Action::BookQuitChord, kCtxBookPage))
        return false;
    act.consume(Action::BookQuitChord);
    act.consume(Action::Cancel);
    return !ui::book::clipboard_has_keyboard(bx_.st) &&
           !ui::book::team_line_has_keyboard(bx_.st) &&
           !ui::book::save_name_has_keyboard(bx_.st) &&
           !ui::book::setup_has_keyboard(bx_.st.setup) && !map.legends.has_keyboard();
}

// The retail Organizer SECTION KEYS while
// the book is open (0x593080 -> 700-707) — F1 Lieutenants / F2
// Accountant / F3 Lawyer / F4 Diplomacy / F5 Newspaper (no longer ceded to a
// quick slot) / F6 Graphs / F7 City Maps /
// F8 Game Options (the save vault), Ctrl+L / Ctrl+S (418 / 419:
// the save & load spread with the matching list selected), and the retail 1-8
// team keys as roster-row selection (the recode's per-member
// pages ride the roster strip, C3). The handler runs
// in every view, the Game Options vault included (F1-F8 leave /
// re-enter it through setMode); Ctrl+S / Ctrl+L inject 100 /
// 101 — the save / load list opens unless it is already lit
// (Load greyed without a save: nothing); Ctrl+Q (420) is handled
// ahead of the Esc ladder.
void BookScreen::key_input(FrameContext& frame, ActionFrame& act,
                           platform::InputFrame& in, bool mouse_rev) {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    if (clip.open && clip.setup.front.open) return;
    BookConfirm& book_confirm = bx_.confirm;
    UiCues& ui_cues = bx_.cues;
    const present::Framebuffer& fb = frame.fb;
    auto clip_set_pages = [&](BookLeft l, BookRight r) {
        // GU22: the 0x414BA0 guard reads the literal page's specialist.
        ui::book::set_pages(clip, book_confirm, l, r,
                            ui::book::page_specialist_retained(world, l));
    };
    if (clip.open && !clip.news && !book_confirm.active) {
        // The Clipboard's search box has the keyboard: none of the hotkeys of
        // 0x593080 fires (its whole body sits under `!dword_7B3B80`): the
        // section keys and chords here, the team and C / H / V / W keys below.
        // Read once for the frame (the Return that gives the keyboard back
        // is the last key the box takes).
        // The card's team-name line is the same kind of edit box.
        ui::book::team_line_sync(bx_, page_space(fb.w, fb.h).hi);
        ui::book::pay_clip_sync(bx_);   // (U11.3)
        // U13: the vault's save-name edit too.
        const bool typing = ui::book::clipboard_has_keyboard(clip) ||
                            ui::book::team_line_has_keyboard(clip) ||
                            ui::book::save_name_has_keyboard(clip) ||
                            ui::book::setup_has_keyboard(clip.setup) ||   // GAPUI: the picker's box
                            map.legends.has_keyboard();                  // LEGEND-BOOK: the list's
        if (!typing && !clip.saveload && !in.lmb_down && !in.clicked &&
            (act.fired(Action::Confirm, kCtxBookPage) || act.fired(Action::BookMapLevel, kCtxBookPage)) &&
            hire.assign_selected()) {
            act.consume(Action::Confirm);
            act.consume(Action::BookMapLevel);
            in.enter = in.space = false;
            return;
        }
        // 0x4A6060: even when a long briefing puts OK off
        // screen, Return lights the first button and fires on release.
        if (clip.saveload && clip.opt.objectives && !typing) {
            auto& o = clip.opt;
            if (world.fix_original_bugs()) {
                const int dy = in.key_pgdn_held ? 39 : in.key_pgup_held ? -39 :
                    in.key_down_held ? 4 : in.key_up_held ? -4 : 0;
                o.objectives_scroll = std::max(0, o.objectives_scroll + dy);
            }
            if (in.enter_held) {
                if (!o.objectives_enter) ui_cues.play(ui::UiCue::Click);
                o.objectives_enter = true;
                act.consume(Action::Confirm);
            } else if (o.objectives_enter) {
                o.objectives_enter = false;
                o.objectives = false;
                if (o.latch == 408) o.latch = 0;
            }
        }
        for (const ActionEvent& e : act.events()) {
            if (!(e.ctx & kCtxBookPage) || typing) continue;
            bool hitk = true;
            switch (e.action) {
                case Action::BookLieutenants:
                    clip_set_pages(BookLeft::Gang, BookRight::Map);
                    break;
                case Action::BookAccountant:
                    // Tab 701's pages (7,2).
                    clip_set_pages(ui::kLeftTabPages[1].left,
                                   ui::kLeftTabPages[1].right);
                    break;
                case Action::BookLawyer:
                    // 702 = setMode(8,2), as the tab.
                    if (clip.left_mode != BookLeft::Lawyer)
                        clip_set_pages(ui::kLeftTabPages[2].left, ui::kLeftTabPages[2].right);
                    clip.lawyer_status.clear();
                    break;
                case Action::BookDiplomacy:
                    // 703 = setMode(14,14), as the tab.
                    clip.dip_list = false;
                    clip_set_pages(ui::kLeftTabPages[3].left, ui::kLeftTabPages[3].right);
                    break;
                case Action::BookNewspaper:
                    // 704 = the News tab (11,9).
                    clip_set_pages(BookLeft::News, BookRight::Blank);
                    clip.news_tab = 0;
                    break;
                case Action::BookGraphs:
                    // Graphs = the full spread (retail 705
                    // -> setMode(12,12)).
                    clip_set_pages(BookLeft::Graphs, BookRight::Graphs);
                    break;
                case Action::BookCityMaps:
                    // City Maps section = the full-spread map
                    // (retail F7).
                    clip_set_pages(BookLeft::Map, BookRight::Map);
                    break;
                case Action::BookOptions:
                    clip_set_pages(BookLeft::SaveLoad, clip.right_mode);
                    break;
                case Action::BookLoadChord:
                case Action::BookSaveChord: {
                    // 418/419 -> setMode(13,13) when the view is
                    // not up (step 7), then the 100 /
                    // 101 injection (+17905 = 2 / 1).
                    if (!clip.saveload)
                        clip_set_pages(BookLeft::SaveLoad,
                                       BookRight::SaveLoad);
                    clip.sl_status.clear();
                    const bool save =
                        e.action == Action::BookSaveChord;
                    const int mode = save ? 4 : 1;
                    ui::book::OptionsState& o = clip.opt;
                    const bool lit =
                        o.panel == ui::book::OptPanel::SlotList &&
                        o.slot_mode == mode;
                    if (!lit && (save ||
                                 saveload.any_slot())) {
                        ui::book::options_reset(clip);
                        o.panel = ui::book::OptPanel::SlotList;
                        o.slot_mode = mode;
                    }
                    break;
                }
                default: hitk = false; break;
            }
            if (hitk) ui_cues.play(ui::UiCue::Click);
        }
        // Retail Organizer hotkey (GOG ReadMe §IV): Space toggles
        // the book map City Plan <-> Rooftop (ui/book_map.h levels
        // 1/2); consumed here so it never reaches the pause toggle.
        // Not while the Clipboard's search box has the keyboard
        // (the map child's key block 0x754E30 sits under `!dword_7B3B80`):
        // Space is then a character of the box.
        if (act.fired(Action::BookMapLevel, kCtxBookPage) && !typing &&
            (clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map)) {
            clip.map_zoom = clip.map_zoom == 2 ? 1 : 2;
            clip.map_dirty = true;
            act.consume(Action::BookMapLevel);
            ui_cues.play(ui::UiCue::Click);
        }
        // Map-view controls: the retail map-window SCROLL
        // INPUTS, live on the book map. Retail scrolls its map
        // children by RMB-drag (view_drag_scroll 0x7079B0 /
        // RooftopCam_drag 0x753C80) and held arrow keys
        // (view_key_scroll 0x708190); the recode's book map had
        // neither — the only scroll was the unarmed
        // click-recentre, so an ARMED order (every click stages or
        // deny-beeps) left NO pan affordance at all. The platform
        // layer already merges both sources into in.pan_x/pan_y
        // (the street view's feed, consumed there under
        // !clip.open); the book consumes them whenever a map page
        // is up. Mouse Reversal (SP_MOUSE I6) applies like the
        // street drag; no flip term — the book map is an aux
        // camera and stays north-up (camera.h note).
        if ((clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map) &&
            (in.pan_x != 0.0f || in.pan_y != 0.0f) &&
            clip.map_scale > 0.0f && world.grid()) {
            const float rev =
                mouse_rev ? -1.0f : 1.0f;
            // World px on the flat view; rebuild clamps (0x4EB1A0 /
            // 0x753910) and writes the clamped centre back.
            clip.map_cx += rev * in.pan_x / clip.map_scale;
            clip.map_cy += rev * in.pan_y / clip.map_scale;
            clip.map_dirty = true;
            in.pan_x = 0.0f;
            in.pan_y = 0.0f;
        }
        // Wheel over the map rect steps the SAME level ladder as
        // the zoom strip (City Plan / Rooftop) —
        // DEVIATION-INTENTIONAL (QoL): retail bound no wheel
        // anywhere (1998), but the recode's street view zooms on
        // wheel and the one-binary inconsistency (wheel dead over
        // the book map only) read as a broken control in the
        // audit. No new zoom values, just the authored
        // rungs — CURSOR-ANCHORED (the world point under the
        // wheel stays put; the strip buttons keep their
        // centre-held step).
        if (in.zoom_mul != 1.0f &&
            (clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map)) {
            const PageSpace bps = page_space(fb.w, fb.h);
            const WidgetRect mr = book_map_wrect(clip, bps);
            if (ui::point_in_rect(in.mouse_x, in.mouse_y, mr.x, mr.y, mr.w, mr.h)) {
                const int nz = std::clamp(
                    clip.map_zoom + (in.zoom_mul > 1.0f ? 1 : -1),
                    ui::kBookMapPlanLevel, ui::kBookMapRoofLevel);
                if (nz != clip.map_zoom && clip.map_scale > 0.0f) {
                    const float ns = ui::book_map_zoom(nz) * bps.s;
                    clip.map_cx = ui::book_zoom_recentre(
                        clip.map_cx,
                        in.mouse_x - (static_cast<float>(mr.x) + mr.w * 0.5f),
                        clip.map_scale, ns);
                    clip.map_cy = ui::book_zoom_recentre(
                        clip.map_cy,
                        in.mouse_y - (static_cast<float>(mr.y) + mr.h * 0.5f),
                        clip.map_scale, ns);
                    clip.map_zoom = nz;
                    clip.map_dirty = true;
                }
                in.zoom_mul = 1.0f;
            }
        }
        ui::book::clipboard_track(bx_);
        if (clip.cb.search_held) {
            // 0x5FAAF0 runs on every tick while the button stays down
            // after a press on the box (+148 latched at 9): a drag moves the caret.
            const PageSpace sps = page_space(fb.w, fb.h);
            if (!in.lmb_down || !clip.cb.open) {
                clip.cb.search_held = false;
            } else {
                const float bx0 = static_cast<float>(ui::book::clipboard_search_x(sps));
                ui::book::clipboard_search_press(
                    bx_, bx_.app.assets.ui_font ? &*bx_.app.assets.ui_font : nullptr,
                    std::max(0.0f, in.mouse_x - bx0), sps.ts, sps.hi);
            }
        }
        if (clip.setup.box.held) {
            // GAPUI: 0x5FAAF0 for the picker's box: a drag moves the caret.
            if (!in.lmb_down || !clip.setup.open) {
                clip.setup.box.held = false;
            } else {
                const PageSpace sps = page_space(fb.w, fb.h);
                const float bx0 = static_cast<float>(ui::book::clipboard_search_x(sps));
                ui::book::setup_box_press(
                    bx_, bx_.app.assets.ui_font ? &*bx_.app.assets.ui_font : nullptr,
                    std::max(0.0f, in.mouse_x - bx0), sps.ts, sps.hi);
            }
        }
        // (0x5420B0): the held Down / PgDn / Up / PgUp act on every update
        // while the organiser is hovered (this+12; the open book is the container). CHOICE (named): the
        // book's frame is the update.
        if (clip.setup.open)
            ui::book::setup_keys(clip.setup, in.key_down_held, in.key_pgdn_held, in.key_up_held,
                                 in.key_pgup_held, world.fix_original_bugs());
        if (typing && ui::book::setup_has_keyboard(clip.setup)) {
            // GAPUI: the Set Up picker's type-ahead box (0x5FAAF0 -> message 9 -> 0x5FF120 case 9 ->
            // 0x541B90; a found row runs 0x541FA0 and 0x542540).
            const std::size_t cap = ui::book::clipboard_search_max(page_space(fb.w, fb.h).hi);
            bool found = ui::book::setup_box_type(clip.setup, in.text, cap, clip.clock_ms);
            if (in.backspace)
                found = ui::book::setup_box_backspace(clip.setup, clip.clock_ms) || found;
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek))
                    found = ui::book::setup_box_key(clip.setup, ek, cap, clip.clock_ms) || found;
            }
            if (found) ui::book::setup_row_staged(clip, bx_.app.world);
            if (in.enter) clip.setup.box.focus = false;   // 0x5FAAF0
        } else if (typing && map.legends.has_keyboard()) {
            // LEGEND-BOOK: the list window's box (0x5FAAF0 -> message 9 -> the typed search 0x544350).
            std::vector<ui::book::EditKey> eks;
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek)) eks.push_back(ek);
            }
            const int pick = map.legends.kind_pick();
            map.legends.type(in.text, in.backspace, eks, in.enter);
            if (map.legends.kind_pick() != pick) clip.map_dirty = true;
        } else if (typing && ui::book::save_name_has_keyboard(clip)) {
            // U13: the save-name edit's keys (the same 0x5FAAF0 edit).
            ui::book::save_name_type(clip, in.text);
            if (in.backspace) ui::book::save_name_backspace(clip);
            // U17: the caret keys and Delete.
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek)) ui::book::save_name_key(clip, ek);
            }
            if (in.enter) clip.save_name_focus = false;
        } else if (typing && ui::book::team_line_has_keyboard(clip)) {
            // The line's keys (the 0x5FAAF0 edit, as the box's).
            const bool hi_rung = page_space(fb.w, fb.h).hi;
            ui::book::team_line_type(bx_, in.text, hi_rung);
            if (in.backspace) ui::book::team_line_backspace(bx_);
            // U15: the caret keys 0x83 / 0x84 / 0x80 / 0x85;
            // U17: and 0x89 Delete (platform::Key::Delete).
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek)) ui::book::team_line_key(bx_, ek, hi_rung);
            }
            if (in.enter) clip.team_focus = false;
        } else if (typing) {
            ui::book::clipboard_type(bx_, in.text, page_space(fb.w, fb.h).hi);
            // The edit box's Backspace (0x5FAAF0 case 8).
            if (in.backspace) ui::book::clipboard_backspace(bx_);
            // The caret keys 0x83 / 0x84 / 0x80 / 0x85 and 0x89 Delete.
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek))
                    ui::book::clipboard_key(bx_, ek, page_space(fb.w, fb.h).hi);
            }
            // Return gives the keyboard back (0x5FAAF0).
            if (in.enter) ui::book::clipboard_return(bx_);
        }
        for (const ActionEvent& e : act.events()) {
            // The team / C-H-V-W keys belong to views 3/7/8/10
            // (0x593080's per-view switch) — not the vault.
            if (!(e.ctx & kCtxBookPage) || clip.saveload) continue;
            // The Clipboard's list keys (0x50E330). Nothing else in
            // the book takes PgUp / PgDn (B24 removed the recode's ledger paging).
            if (e.action == Action::BookListUp || e.action == Action::BookListDown ||
                e.action == Action::BookPrevPage || e.action == Action::BookNextPage) {
                const bool up = e.action == Action::BookListUp ||
                                e.action == Action::BookPrevPage;
                const bool page = e.action == Action::BookPrevPage ||
                                  e.action == Action::BookNextPage;
                if (clip.cb.open)
                    ui::book::clipboard_step(bx_, (up ? -1 : 1) * (page ? 11 : 1));
                continue;
            }
            // The search box has the keyboard (+11588, 0x593080's
            // dword_7B3B80 gate): typed keys are not hotkeys.
            const int slot =
                static_cast<int>(e.action) -
                static_cast<int>(Action::RosterSlot1);
            const bool team_key = slot >= 0 && slot < 8;
            if (typing && (team_key || e.action == Action::BookClipboard ||
                           e.action == Action::BookHoods ||
                           e.action == Action::BookVehicles ||
                           e.action == Action::BookArmoury))
                continue;
            // The team and C / H / V / W keys are the per-view
            // switch of 0x593080 on the left view (this+276; the byte array is
            // the DirectInput key state, 0x8FCC10 + scan code):
            //  - view 3 (gang) and view 10 (Resources): key n (DIK 2..9) ->
            //    709 + n while n is under the lieutenant count (+312) and is
            //    not the page's own pick (+316 / +15172); C (0x2E) -> 230;
            //    H (0x23) -> 739; V (0x2F) -> 740; W (0x11) -> 741;
            //  - views 7 and 8 (Accountant, Lawyer): C -> 230 and V -> 740;
            //  - every other view: none of them.
            // The id then goes to the page's own handler, the one a press on
            // that widget reaches: the chrome tail lays out each id only on the
            // pages whose handler has an arm for it.
            const BookLeft lv = clip.left_mode;
            const bool team_view =
                lv == BookLeft::Gang || lv == BookLeft::Resources;
            const bool card_view =
                lv == BookLeft::Accountant || lv == BookLeft::Lawyer;
            int id = 0;
            if (team_key) {
                if (team_view && slot < static_cast<int>(clip.roster.size()) &&
                    slot != clip.roster_sel)
                    id = kRosterId0 + slot;
            } else if (e.action == Action::BookClipboard) {
                if (team_view || card_view) id = kClipOpenId;
            } else if (e.action == Action::BookHoods) {
                if (team_view) id = kBmPoolId;
            } else if (e.action == Action::BookVehicles) {
                if (team_view || card_view) id = kBmVehId;
            } else if (e.action == Action::BookArmoury) {
                if (team_view) id = kBmWpnId;
            }
            if (id != 0) press_chrome(page_space(fb.w, fb.h), id);
        }
    }
}

bool BookScreen::press_chrome(const PageSpace& ps, int id) const {
    WidgetList wl;
    page_layout(chrome.tail(), ps, wl, -1.0f, -1.0f);
    for (const Widget& w : wl.widgets())
        if (w.id == id) {
            if (w.on_click) w.on_click();
            return true;
        }
    return false;
}

// ---- the drag machine (latch -> registrar -> drop).
// Runs every frame the book is up, BEFORE the click chain — the
// retail page tracks run inside the same frame pass that later
// clears the payload (0x62D850 @0x62DCF1). Order per frame:
// latch step (0x765550), registrars (0x5ED7A0 gate: latch on +
// no payload + page enabled), drop consumption on the release
// edge (0x62F830 — the ONE-frame window), then the frame-driver
// cancel: any payload still alive while LMB is up dies silently
// (no sound, no snap-back). The recode's clicks fire on the
// PRESS edge, so a completed drag cannot double-fire a widget —
// the retail click-consume maps onto "no release-click exists".
void BookScreen::input(FrameContext& frame, platform::InputFrame& in,
                       DragLatch& drag_latch, DragPayload& drag) {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    const present::Framebuffer& fb = frame.fb;
    // Leave the paper and any existing modal in control until the book is visible.
    if (clip.open && world.planning() && !clip.news && !clip.saveload &&
        !book_confirm.active && !clip.dip_changes.empty()) {
        book_confirm = BookConfirm{};
        book_confirm.buttons = 0;
        book_confirm.active = true;
        book_confirm.text = "DIPLOMACY";
        book_confirm.diplomacy_lines.swap(clip.dip_changes);
        bx_.cues.play(UiCue::Message);
    }
    drag_latch.step(in.lmb_down, in.mouse_x, in.mouse_y);
    if (clip.open && clip.setup.front.open) {
        const PageSpace ps = page_space(fb.w, fb.h);
        if (in.clicked) click(frame, in.click_x, in.click_y);
        setup_front_track(clip, ps, in.mouse_x, in.mouse_y, in.lmb_down);
        in.clicked = in.right_clicked = false;
        if (!in.lmb_down) drag.clear();
        return;
    }
    // LEGEND-BOOK: a press on the map's list window is the window's until the button is up.
    if (map.legend_input(in, frame.wnd_scale)) {
        in.clicked = false;
        drag.clear();
        return;
    }
    // The one-frame double-click pulse (0x765550 / 0x765760), ticked once per frame before
    // any consumer.
    clip.dbl.step(in.lmb_down || in.clicked, static_cast<double>(clip.clock_ms) / 1000.0);
    // Commit on a switch / leave; U17: the refill is cut to the
    // rung's capacity (0x5FB5F0).
    ui::book::team_line_sync(bx_, page_space(fb.w, fb.h).hi);
    ui::book::pay_clip_sync(bx_);    // (U11.3): likewise
    ui::book::book_spin_tick(bx_, in.lmb_down);   // The held money-clip spinner
    // The gang page track on a frame without a person (0x5E6C20): 0x5B1B60(0)
    // closes the orders book and the job card, no report is selected (+5324 = -1), the reports
    // column is up (+5217 = 1). (Recode trigger: the roster is empty.)
    if (clip.open && !clip.news && !clip.saveload && clip.left_mode == BookLeft::Gang &&
        clip.roster.empty() && (clip.book_open || clip.order_pending >= 0 || clip.report_tab >= 0)) {
        clip.book_open = false;
        ui::book::drop_job_card(clip);
        clip.report_tab = -1;
        clip.map_dirty = true;
        clip.order_status.clear();
    }
    // (8): the armed area pick's band (0x754E30).
    if (clip.open && !clip.news && !clip.saveload && !book_confirm.active &&
        map.band_step(page_space(fb.w, fb.h), drag_latch.press_x(),
                      drag_latch.press_y(), in.left_released ? in.release_x : in.mouse_x,
                      in.left_released ? in.release_y : in.mouse_y,
                      drag_latch.latched(), drag_latch.released(), in.lmb_down))
        in.clicked = false;
    // The map child's held-button service (0x4EC770 / 0x754E30).
    map.plain_hold(page_space(fb.w, fb.h), in.mouse_x, in.mouse_y, in.lmb_down,
                   clip.open && !clip.news && !clip.saveload && !book_confirm.active);
    if (!clip.open || clip.news || clip.saveload ||
        book_confirm.active) {
        // Sources live on the regular book spread only (the retail
        // this+0xC page-enabled gate); page teardown loses the
        // payload exactly like the retail mode switch.
        drag.clear();
    } else {
        const PageSpace dps = page_space(fb.w, fb.h);
        const float dmx = in.mouse_x, dmy = in.mouse_y;
        const ui::PageProbe dover{dps, dmx, dmy};
        // Watch-window opener: a PLAIN CLICK on the card
        // photo (press+release on the pane with no drag) opens
        // the member's watch window — the retail photo widgets
        // 218/219 (0x5ED7A0) double as the drag registrar and
        // the watch opener; the window lives on the WORLD layer
        // and appears when the book closes (the retail layer-1
        // model: world panels persist under the book).
        if (drag_latch.released() && !drag.active() &&
            clip.left_mode == BookLeft::Gang && !clip.roster.empty()) {
            const float pxp = drag_latch.press_x(),
                        pyp = drag_latch.press_y();
            const ui::PageProbe pover{dps, pxp, pyp};
            if (pover(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS) &&
                dover(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS)) {
                const std::size_t sel_e = clip.roster
                    [static_cast<std::size_t>(std::clamp(
                        clip.roster_sel, 0,
                        static_cast<int>(clip.roster.size()) -
                            1))];
                if (hooks_.open_watch) hooks_.open_watch(frame, sel_e);
            }
        }
        const auto& all_d = world.entities().all();
        // Registrars — the four live sources (§1.2) mapped onto the
        // recode's book surfaces:
        //   gang page selected portrait (221,70,64x64) = retail
        //     widgets 218/219 (payload 2 lieutenant / 3 member by
        //     the selectee's rank; the tag-31 boss never drags —
        //     retail's 218 is the TAB lieutenant, not the boss);
        //   personnel-page row portraits = the retail hoods-page
        //     pool slots (payload 1 for tag-29 pool hoods; a tag-28
        //     row arms payload 2 so the demote verbs reach it);
        //   hire-page row portraits = the retail hire-market rows
        //     (payload 6, pool_row).
        if (drag_latch.latched() && !drag.active()) {
            // GH#1 (player report: "can't drag hoods into the lieutenant's pool"): retail
            // registers the drag source on the PRESS (0x5E7990 / 0x5ED7A0 hit-test the press
            // point; the move only lifts it), so the sources below test the press position,
            // not where the cursor is on the first moved frame (a quick flick left the 64 x 64
            // portrait before the latch and armed nothing).
            const ui::PageProbe dpress{dps, drag_latch.press_x(), drag_latch.press_y()};
            const float pmx = drag_latch.press_x(), pmy = drag_latch.press_y();
            // Portrait berth mirrors the draw pass (the
            // card plate's photo pane — one constant rect, clear
            // of the category column).
            if (clip.left_mode == BookLeft::Gang &&
                !clip.roster.empty() &&
                dpress(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS)) {
                const std::size_t sel_e =
                    clip.roster[static_cast<std::size_t>(std::clamp(
                        clip.roster_sel, 0,
                        static_cast<int>(clip.roster.size()) - 1))];
                const std::uint8_t tag = all_d[sel_e].raw_tag;
                if (tag == 28 || tag == 29) {
                    drag.code = tag == 28 ? ui::kDragLieutenant
                                          : ui::kDragMember;
                    drag.person = sel_e;
                    drag.ghost_frame = 0;
                    drag.ghost_seed = all_d[sel_e].id + 1;
                    std::printf("[drag] payload %d armed "
                                "(entity %zu)\n", drag.code, sel_e);
                }
            }
            // GU24: zone 219, the team row's portrait (rec +1428, 0x58F810): with the
            // list or the row's sheet up it drags the record's row L[+40] with payload 3
            // (0x5E6C20), whether or not his portrait is drawn there.
            if (!drag.active() && dpress.berth(ui::kBHoodPort, ui::kCardPortS, ui::kCardPortS)) {
                const std::size_t hp = hood_port_person(clip, world);
                if (hp != SIZE_MAX) {
                    drag.code = ui::kDragMember;
                    drag.person = hp;
                    drag.ghost_frame = 0;
                    drag.ghost_seed = all_d[hp].id + 1;
                    std::printf("[drag] payload %d armed (entity %zu)\n", drag.code, hp);
                }
            }
            if (!drag.active() &&
                (clip.right_mode == BookRight::Hoods ||
                 clip.right_mode == BookRight::Personnel)) {
                // Right 6 = the market (source 6), right 5 =
                // the hoods pool (source 1, 0x418170).
                const bool hire_page =
                    clip.right_mode == BookRight::Personnel;
                const int scroll = hire_page ? clip.hire_scroll
                                             : clip.pers_scroll;
                // The page's own rows (HOODS sorted by the
                // key, PERSONNEL by the type tab) under the slot
                // portraits (+18, 64x64 at y 44 + 69k).
                const std::vector<std::size_t> rows_d =
                    ui::book::hire_page_rows(clip, world);
                const int total = static_cast<int>(rows_d.size());
                for (int row = 0; row < 4; ++row) {
                    const int i = scroll + row;
                    if (i >= total) break;
                    const ui::WidgetRect pr =
                        ui::book::hp_portrait_widget(dps, row);
                    if (!ui::point_in_rect(pmx, pmy, pr.x, pr.y,
                                           pr.w, pr.h))
                        continue;
                    if (hire_page) {
                        const int pi = static_cast<int>(
                            rows_d[static_cast<std::size_t>(i)]);
                        drag.code = ui::kDragHireRow;
                        drag.pool_row = pi;
                        drag.ghost_frame = 0;
                        drag.ghost_seed =   // A listed person
                            all_d[static_cast<std::size_t>(pi)].id + 1;
                    } else {
                        const std::size_t ei =
                            rows_d[static_cast<std::size_t>(i)];
                        // GU24 (OpenGOC lead, verified 2026-12-03): 0x5E7990 starts the
                        // HOODS slot drag only while the slot's jailed (+0x0B, slot 0 = +9615) and
                        // kidnapped (+0x0C, +9616) bytes are clear - the bytes 0x471AD0 draws as the
                        // jail / kidnap overlays.
                        if (!ui::book::hp_slot_draggable(world, ei)) break;
                        drag.code = ui::kDragPoolHood;
                        drag.person = ei;
                        drag.ghost_frame = 0;
                        drag.ghost_seed = all_d[ei].id + 1;
                    }
                    std::printf("[drag] payload %d armed (row %d)\n",
                                drag.code, i);
                    break;
                }
            }
            // The Resources row icons (0x5ED2E0, payload
            // codes 7..33; the left / right page tracks 0x5E9FD0 /
            // 0x5EAB70).
            if (!drag.active() &&
                clip.right_mode == BookRight::Resources) {
                // SHOP-01 (GitHub #6): the icon under the PRESS, as the other sources take it
                // (0x417D00): a quick drag is off the small icons by its first frame.
                const int rc = resources.drag_source(
                    dps, pmx, pmy);
                if (rc != 0) {
                    drag.code = rc;
                    drag.ghost_frame = 0;
                    drag.ghost_seed = 0;
                    std::printf("[drag] payload %d armed "
                                "(resources)\n", rc);
                }
            }
        }
        // Drop consumption — the one-frame window (§1.1). Zones
        // (§1.3) mapped onto the recode spread: the roster-tab
        // strip (the 8 lieutenant tabs 709-716), the spine plate
        // 739 (the drawn spine + bookmark column), the whole left
        // page beside them (page_drop_0x5E6C20), and the hoods page
        // itself (payloads 2/3 = the demote drop, §1.3's extra
        // zone). Anything else = silent cancel.
        if (drag_latch.released() && drag.active()) {
            const bool left_gang = clip.left_mode == BookLeft::Gang;
            const bool on_tabs =
                left_gang && RosterHit{bx_.app.assets, dps}.over(dmx, dmy) >= 0;
            // Retail tests the Pool clip's own box (0x404B3D -> 0x62A940 == 739: the
            // stateless walk, plate mask then the inclusive item 0), not the whole spine.
            const StripHit bmh = bookmark_strip(bx_.app.assets, dps);
            const bool on_spine =
                bmh.plate != nullptr && bmh.lit != nullptr
                    ? (bmh.on_plate(dmx, dmy) && bmh.over_item(ui::kBBmItem[0], dmx, dmy))
                    : dover(255, 285, 38, 150);
            // §1.3's extra zone is the HOODS page (0x5E7990
            // @0x5E7A43/0x5E7A78): mouse x past the common
            // record +238 (640 x 324 / 800 x 410) — no y bound
            // (§1.4 corrects).
            const bool on_pers =
                clip.right_mode == BookRight::Hoods &&
                dmx > static_cast<float>(
                          dps.BX(ui::book::kBHoodsDemoteX));
            const auto right_of = [&](const ui::B& b) {
                return dmx > static_cast<float>(dps.BX(b));
            };
            const auto left_of = [&](const ui::B& b) {
                return dmx < static_cast<float>(dps.BX(b));
            };
            ui::PageDropPoint at;
            at.on_page = left_gang && right_of(ui::kBTeamDropX0) && left_of(ui::kBTeamDropX1);
            at.on_hire_page = left_gang && right_of(ui::kBTeamDropX0) && left_of(ui::kBHireDropX1);
            at.on_pool_clip = on_spine;
            at.on_tab = on_tabs;
            const int hgi_d = human_gang_idx(world);
            const int lieuts =
                hgi_d < 0 ? 0
                          : ui::lieutenant_count(all_d, hgi_d);
            bool consumed_drop = true;
            switch (drag.code) {
                case ui::kDragLieutenant:
                    if (on_spine || on_pers)
                        verbs.drag_demote_lieutenant(drag.person);
                    else
                        consumed_drop = false;
                    break;
                case ui::kDragMember:
                    if (on_tabs)
                        verbs.drag_promote_member(drag.person);
                    else if (on_spine || on_pers)
                        verbs.drag_demote_member(drag.person);
                    else
                        consumed_drop = false;
                    break;
                case ui::kDragPoolHood:
                case ui::kDragHireRow: {
                    const std::size_t row = static_cast<std::size_t>(std::max(0, drag.pool_row));
                    const bool specialist =
                        drag.code == ui::kDragHireRow && row < all_d.size() &&
                        (all_d[row].raw_tag == 26 || all_d[row].raw_tag == 27);
                    switch (ui::page_drop_0x5E6C20(drag.code, at, lieuts, specialist)) {
                        case ui::PageDrop::Promote: verbs.drag_promote_member(drag.person); break;
                        case ui::PageDrop::Assign: verbs.drag_assign_to_team(drag.person); break;
                        case ui::PageDrop::HireLieutenant: verbs.drag_hire_as_lieutenant(drag.pool_row); break;
                        case ui::PageDrop::HireMember: verbs.drag_hire_as_member(drag.pool_row); break;
                        case ui::PageDrop::HirePool: verbs.drag_hire_to_pool(drag.pool_row); break;
                        case ui::PageDrop::None: consumed_drop = false; break;
                    }
                    break;
                }
                default:
                    // The Resources drop decoder.
                    consumed_drop =
                        ui::book::is_res_drag(drag.code) &&
                        clip.right_mode == BookRight::Resources &&
                        resources.drop(drag.code, dps,
                                                   dmx, dmy);
                    break;
            }
            if (!consumed_drop)
                std::printf("[drag] payload %d cancelled "
                            "(silent)\n", drag.code);
        }
    }
    // Frame-driver cancel (0x62DCF1): consumers had their one frame.
    if (!in.lmb_down) drag.clear();

    // Clipboard input: consumes all pointer input while open.
    if (clip.open && in.clicked) {
        // The book's click chain (game/ui/book/book_screen —
        // confirm, help, the paper / vault, the tab strips, the
        // pages, the chrome tail, the map).
        click(frame, in.click_x, in.click_y);
        // A quick drag can start and finish in one SDL poll. The press above
        // just armed it, so there will be no held frame or latch release.
        if (clip.area_click_pending && in.left_released && !in.lmb_down)
            map.band_step(page_space(fb.w, fb.h), in.click_x, in.click_y,
                          in.release_x, in.release_y, false, true, false);
        // The book had this click — spend it for the rest
        // of the frame. The world click chain below guards on
        // !clip.open, which correctly walls off every click while
        // the book STAYS open but re-admits the SAME press when a
        // handler closes the book mid-frame (begin-week gate, the
        // auto paper's dismiss-to-city): the release then fell
        // through to the world inspect and popped a "Nothing of
        // interest here." chip as the week's first frame. The
        // block's contract is "consumes all pointer input while
        // open" — enforce it at the exit.
        in.clicked = false;
    }
    // The Game Options view's per-frame service (the
    // knob drag while LMB holds, the Quit lits, the CD panel's
    // tail, the Test.wav stream following its lit byte — closed
    // once the view or the book is left).
    saveload.track(page_space(fb.w, fb.h), in.mouse_x,
                               in.mouse_y, in.lmb_down);
    // The hire pages' latched ids (0x5E7990 / 0x5E8140 run before the press handlers).
    hire.track(page_space(fb.w, fb.h), in.mouse_x, in.mouse_y, in.lmb_down);
    chrome.confirm_track(page_space(fb.w, fb.h), in.mouse_x, in.mouse_y, in.lmb_down);
    // The diplomacy clip's latched Accept (0x5E4500 case 0xE).
    diplomacy.track(page_space(fb.w, fb.h), in.mouse_x, in.mouse_y, in.lmb_down);
    // The gang page's right-click verbs (game/ui/book/
    // gang_page): the card's PAY slot -$5, then the
    // MEN spinner's decrement ("right click to decrease").
    if (clip.open && in.right_clicked) {
        const PageSpace cps = page_space(fb.w, fb.h);
        if (gang.right_click(cps, in.click_x, in.click_y))
            in.right_clicked = false;
    }
    // No right-tap back-out - retail's book reads the right button only
    // for the MEN spinner (0x5B1600); a right press never touches a pending order.
}

void BookScreen::spine_hover_step(const FrameContext& frame,
                                  const platform::InputFrame& in, double dt,
                                  BizHover& spine_hover) const {
    const BookState& clip = bx_.st;
    const present::Framebuffer& fb = frame.fb;
    // U13: the book's clock for the tooltip (0x42B600 reads GetTickCount).
    if (dt > 0.0) bx_.st.clock_ms += static_cast<std::uint32_t>(dt * 1000.0 + 0.5);
    int shov = 0;
    // The roster strip's own hit (0x62A940 / 0x62ACA0): every tab, occupied or not,
    // on the gang page and on Resources while +15184 == 0 (the tip is written before the
    // state test, 0x62ACA0).
    if (clip.open && !clip.news && !clip.saveload &&
        (clip.left_mode == BookLeft::Gang ||
         (clip.left_mode == BookLeft::Resources && clip.res_target == 0))) {
        const PageSpace sps = page_space(fb.w, fb.h);
        const RosterHit rh{bx_.app.assets, sps};
        const int hit_tab = rh.over(in.mouse_x, in.mouse_y, rh.art ? 8 : clip.roster.size());
        if (hit_tab >= 0) shov = 1 + hit_tab;
    }
    if (shov == spine_hover.id) {
        if (shov != 0) spine_hover.t += dt;
    } else {
        spine_hover.id = shov;
        spine_hover.t = 0.0;
    }
}

void BookScreen::begin_draw(FrameContext& /*frame*/,
                            const platform::InputFrame& in) {
    BookState& clip = bx_.st;
    clip.lmb = in.lmb_down;   // pressed-face state (verb strip)
    set_pointer(in.mouse_x, in.mouse_y);
}

}  // namespace goc::game::ui::book
