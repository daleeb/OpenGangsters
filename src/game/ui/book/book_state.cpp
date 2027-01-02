#include "game/ui/book/book_state.h"

#include <algorithm>

#include "core/sim/world.h"
#include "game/ui/book/lawyer_page.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

void rebuild_roster(BookState& st, const core::World& w) {
    // The selection is a person, not a row number. He keeps the
    // selection through a rebuild (a sack, a death or a hire above him moves
    // his row); when he has left the roster the job card staged for him and
    // his team picks go with him, so nothing staged lands on whoever now
    // sits in that row.
    const std::size_t was =
        st.roster_sel >= 0 && static_cast<std::size_t>(st.roster_sel) < st.roster.size()
            ? st.roster[static_cast<std::size_t>(st.roster_sel)]
            : SIZE_MAX;
    st.roster = gang_roster(w);   // world_queries.h
    if (was != SIZE_MAX) {
        const auto it = std::find(st.roster.begin(), st.roster.end(), was);
        if (it != st.roster.end()) {
            st.roster_sel = static_cast<int>(it - st.roster.begin());
        } else {
            drop_job_card(st);
            st.target_victim = SIZE_MAX;
            st.target_place = 0;   // econ2: an entity row or none
            st.team_sel = SIZE_MAX;
            st.map_dirty = true;
        }
    }
    if (st.roster_sel >= static_cast<int>(st.roster.size())) st.roster_sel = 0;
}

void drop_job_card(BookState& st) {
    st.order_pending = -1;
    // The accountant's Audit card is the same job card page (+5336 = 24);
    // 0x5B1B60(0) / 0x403E45(0) take it down with its pick (+12644).
    st.acct_card = false;
    st.acct_card_target = SIZE_MAX;
    st.target_staged = false;
    st.order_pref = SIZE_MAX;
    setup_close(st.setup);   // U9.1: 0x5424B0(0) goes with the card
}

void arm_job_card(BookState& st, int kind) {
    st.order_pending = kind;
    // U9: the card open's per-page defaults (0x5B1D70 case 5 L258: +12604 = 2).
    // An Edit re-open restores the booked value after this (0x5B3440 reads it
    // back from the record's +28).
    st.prot_level = 2;
    st.recruit_class = 29;   // U9.3: 0x5B1D70 case 0xB L371
    st.recruit_plain_prompt = false;   // The open reads "/ hood"
    setup_close(st.setup);   // U9.1: 0x5B1D70 L125 0x402DBF(0) at every open
    st.map_layers &= ~8u;      // 0x759DA0 / 0x4F03E0: {0x800000, 8} first
    st.lt_area_on = false;
    st.area_band_dead = false;   // The pick-mode message sets +432 again
    st.map_dirty = true;
}

void new_map_window(BookState& st) {
    st.map_cx = st.map_cy = 0.0f;   // 0 / 0: the next build goes to the headquarters
    ++st.map_window;
    st.map_dirty = true;
}

void reset_diplomacy(BookState& st) {
    st.dip_gang = 0;            // +17076: the local gang (0x403463), set by diplomacy_begin
    st.dip_unattached = false;
    st.dip_snitch = -1;         // +17756
    st.dip_tab_spy = {};
    st.dip_tab_state = {2, 2, 2};
    st.dip_card_shown = true;   // +17080
    st.dip_toggle = {};         // +17736..17740
    st.second_gangs = false;
    st.dip_price = 0;
    st.dip_clip = false;
    st.dip_accept = 2;          // the Reject state +17761 is always 2
    st.dip_latch = 0;
    st.dip_text.clear();
    st.dip_list = st.left_mode == BookLeft::Diplomacy && st.right_mode == BookRight::Map;   // +17664
    st.dip_card = -1;
    st.dip_scroll = 0;          // +17652
    st.dip_sort = 0;            // +17656
    st.dip_tray = 0;            // +17665: People
    st.dip_list_scroll = 0;
    st.dip_row = SIZE_MAX;
    st.dip_place.clear();
}

void reset_session(BookState& st) {
    st.cb = {};                 // The Clipboard does not outlive its session
    st.dip_previous.clear();
    st.dip_changes.clear();
    st.faces.clear();           // G11: keyed by entity id
    st.roster.clear();
    st.news_sub = {};           // S8: 0x5FC8F0 -> 0x594EA0 resets the sub pages
    st.roster_sel = 0;
    st.team_sel = SIZE_MAX;
    drop_job_card(st);          // order_pending / target_staged / order_pref
    st.target_victim = SIZE_MAX;
    st.target_place = 0;   // econ2: an entity row or none
    st.area_sel.clear();
    st.area_sel_kind = -1;
    st.map_label = {};          // The map press label and its request
    st.plain_held = false;
    st.press_edge = true;
    st.biz_open_fc = st.biz_open_fr = -1;
    st.area_band = false;
    st.area_click_pending = false;
    st.law_pick = -1;
    st.law_pick_ent = SIZE_MAX;
    // The Legal Proceedings list is the old game's (0x6C9640 builds it anew with the window; the
    // shell takes the next snapshot, legal_book_was_open).
    st.law_nodes.clear();
    st.law_node = 0;
    st.law_hl.clear();
    st.law_map_node = -1;
    reset_diplomacy(st);        // 0x74E8D0
    new_map_window(st);
    st.pay_card = SIZE_MAX;
    st.hood_sel = -1;
    st.pers_sel = -1;
    st.pers_tab = 0;            // 0x5FC8F0 L67
    st.pers_card_tab = -1;      // GU27: +14084 := 1 (L75), the next 0x602230 fills
    st.pers_dirty = true;       // GU27 snapshot: +14084 := 1 (L75): the next 0x602230 rebuilds the lists
    for (auto& l : st.pers_lists) l.clear();
    st.hp_clip = false;
    st.strip_cover = {};        // U12: the next session builds its own HUD
    st.map_dirty = true;
}

void options_reset(BookState& st) {
    OptionsState& o = st.opt;
    o.panel = OptPanel::None;   // +16928 / +16968 / +16973 / +16997 = 0
    o.slot_mode = 0;            // +16952
    o.objectives = false;       // +17037 (the popup window destroyed)
    o.objectives_enter = false;
    o.quit_lit = 0;
    o.drag = 0;
    o.test = false;             // +17030 (the shell stops the live stream)
    o.busy = false;             // +16929 / the deferred step (0x703A20)
    o.step = 0;
    o.run = nullptr;
    st.slot_sel = -1;           // +16820
}

void set_pages(BookState& st, BookConfirm& confirm, BookLeft l, BookRight r,
               bool keep_right) {
    // 0x414BA0 runs the Game Options reset 0x703A20 on the way
    // into and out of view 13 (both sites reset).
    if (l == BookLeft::SaveLoad || st.saveload) options_reset(st);
    if (l == BookLeft::SaveLoad) st.close_building_windows = true;   // GAPBOOK: 0x753110
    // The 0x414BA0 degrade guard, on the LITERAL request, before the
    // restore tokens resolve: setMode(7, x) without an accountant
    // (+14108 == 0) forces right 7, setMode(8, x) without a lawyer (+14596 == 0)
    // right 8. GU22: a (1, 2) / (1, 4) return that restores left 7 / 8 keeps the
    // asked right page. `keep_right` = the asked page's specialist is retained.
    if (l == BookLeft::Accountant && !keep_right && r != BookRight::Ledger)
        r = BookRight::Ledger;
    if (l == BookLeft::Lawyer && !keep_right && r != BookRight::Court)
        r = BookRight::Court;
    if (l == BookLeft::Keep) l = st.left_mode;   // setMode(0, x)
    if (l == BookLeft::Restore) l = st.prev_left;
    // 0x414BA0 @0x4152EE: leaving the lawyer's page closes his report first (0x6C7A90), and closing the Election
    // Campaign gives right page 8 back to the map (case 3: setMode(0, 2)). So the way back does not find the page
    // without its report.
    if (st.left_mode == BookLeft::Lawyer && l != BookLeft::Lawyer && st.law_report == kLawRepElection) {
        if (st.right_mode != BookRight::Map) {
            st.prev_right = st.right_mode;
            st.right_mode = BookRight::Map;
        }
        st.law_report = kLawRepNone;
    }
    if (r == BookRight::Restore) r = st.prev_right;
    // Graphs own the SPREAD (retail 705 -> setMode(12,12)). A switch
    // to a left page that would strand a stale graphs right half degrades
    // that half to the map (save&load keeps it so the fold-return restores
    // the spread).
    if (l == BookLeft::Graphs)
        r = BookRight::Graphs;
    else if (r == BookRight::Graphs && l != BookLeft::SaveLoad)
        r = BookRight::Map;
    // 0x414BA0: resolve first. Only a changed left page writes
    // +284 and only old 2 / 4 are exempt. A right-only switch keeps it.
    if (l != st.left_mode && st.left_mode != BookLeft::Map &&
        st.left_mode != BookLeft::TargetMap)
        st.prev_left = st.left_mode;
    // 0x414BA0 (@0x416219): the right page's stash is unconditional -- when the
    // (resolved) right page differs from the current one, +288 := +280 for EVERY page
    // (Map / TargetMap / News / SaveLoad / Blank included); the same page leaves it alone.
    if (r != st.right_mode) st.prev_right = st.right_mode;
    const BookLeft was_left = st.left_mode;
    // 0x414BA0 right-page tear-down, case 6 (@0x4159D5-@0x415A78): leaving right page 6 for
    // another page clears the report selection +5324 (@0x415A6E).
    if (st.right_mode == BookRight::Personnel && r != BookRight::Personnel)
        st.report_tab = -1;
    // GU27: entering right 6 runs 0x602230 + 0x601760 (0x414BA0, only when the
    // right page changes): the cards are filled for the tab byte.
    if (r == BookRight::Personnel && st.right_mode != BookRight::Personnel)
        st.pers_card_tab = -1;
    st.left_mode = l;
    st.right_mode = r;
    st.hp_latch = 0;   // A page switch drops the hire pages latch
    st.news = (l == BookLeft::News);
    st.saveload = (l == BookLeft::SaveLoad);
    if (l != BookLeft::Gang) st.book_open = false;   // leave-side hook
    if (l != BookLeft::Gang) st.report_tab = -1;     // reports column
    // GU28: entering left 3 (0x414BA0 L740 -> 0x600EF0 when +276 changes): with the Reports
    // column (no +11724) the sheet follows the mode, +17913 ? (+5203 := 1, rec +50 := 1)
    // : (+5203 := 0, 0x417780(1), rec +50 := 0) (0x600EF0).
    if (l == BookLeft::Gang && was_left != BookLeft::Gang && !st.book_open) {
        st.show_skills = st.skills_mode;
        if (!st.skills_mode) st.team_sel = SIZE_MAX;
    }
    // 0x6011B0, the lawyer page's entry: the Reports column, no order picked and no report
    // open; the Most Wanted report with the page that shows it (no lawyer; a restore).
    if (l == BookLeft::Lawyer && was_left != BookLeft::Lawyer) {
        st.law_orders = false;
        st.law_order = -1;
        st.law_pick = -1;
        st.law_report = r == BookRight::Court ? 0 : -1;
    }
    // Leaving the accountant page closes its report panels and
    // drops the selection (0x5207F0 + the +5324=-1 reset); the Finances
    // flag dies with the right-page ledger (0x5207F0 case 0).
    // The officer card goes with the report that showed it (0x5207F0
    // case 2 / 0x6C7A90 case 5 clear +14559).
    if (l != was_left) st.pay_card = SIZE_MAX;
    if (l != BookLeft::Accountant) {
        st.acct_report = -1;
        st.acct_tax = false;
        st.acct_audit = false;
    }
    if (r != BookRight::Ledger) st.acct_fin = false;
    // The Resources section latch dies with the page (the
    // +15068..70 restore / leave hooks).
    if (r != BookRight::Resources) st.res_section = BookState::kResSectionNone;
    // Every page switch clears the pending order-target first — 0x5B1B60(0)
    // in the retail shared tab map.
    drop_job_card(st);
    // The targeting status line dies with the arm — a page switch
    // left "City Plan - pick the target." on the card while nothing was
    // armed (stale-coach audit note).
    st.order_status.clear();
    st.map_dirty = true;
    // A page switch tears down the pending confirm verb (the retail dialog
    // is owned by the spread that opened it). NO's callback still runs.
    confirm_decline(confirm);
}

void tip_post(BookState& st, int id, int x, int y, std::string text, int style) {
    if (!st.tip_post_set || st.tip_post_ms != st.clock_ms) {
        st.tip_posted = BookState::TipPost{};
        st.tip_post_ms = st.clock_ms;
        st.tip_post_set = true;
    }
    if (id != 0 && st.tip_posted.id == 0)
        st.tip_posted = BookState::TipPost{id, x, y, std::move(text), style};
}

int tip_step(BookState& st, int verb_id, int vx, int vy) {
    if (st.tip_step_set && st.tip_step_ms == st.clock_ms) return st.verb_tip.shown;
    const bool posted = st.tip_post_set && st.tip_post_ms == st.clock_ms &&
                        st.tip_posted.id != 0;
    int id = verb_id, x = vx, y = vy;
    if (id == 0 && posted) {
        id = st.tip_posted.id;
        x = st.tip_posted.x;
        y = st.tip_posted.y;
    }
    const int shown = st.verb_tip.update(st.clock_ms, id, x, y);
    // The shown hint's text follows the hovered control while it is the one
    // posted (a toggle's caption can change under the cursor).
    if (posted && shown == st.tip_posted.id) st.tip_shown = st.tip_posted;
    st.tip_step_ms = st.clock_ms;
    st.tip_step_set = true;
    return shown;
}

}  // namespace goc::game::ui::book
