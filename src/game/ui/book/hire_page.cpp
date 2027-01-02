#include "game/ui/book/hire_page.h"
#include "game/ui/book/piece_hit.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/strip_hit.h"
#include "game/ui/drag_payload.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

// The +35 / +36 slot overlays (0x601390 over person +0x84): bit 0x80 jail
// (LieutLeft fr28 over the portrait), bit 0x80000 kidnapped (fr29 instead
// of it) — the recode's captivity pair, as the accountant page reads it.
bool hp_jailed(const core::Entity& e) {
    return e.arrested || e.custody;
}
bool hp_slot_draggable(const core::World& w, std::size_t ei) {
    const auto& all = w.entities().all();
    return ei < all.size() && !hp_jailed(all[ei]) && !hp_kidnapped(w, ei);
}
bool hp_kidnapped(const core::World& w, std::size_t ei) {
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == static_cast<std::uint32_t>(ei) + 1)
            return true;
    return false;
}

// (0x601390): the HOODS nick widget is "%c`%s'" with glyph 0x8D
// when person +0x84 has bit 0x40 (wanted) and not bit 0x80 (held), else "`%s'". The
// PERSONNEL fill 0x601760 never carries it.
std::string hp_nick_text(const core::Entity& e, bool personnel, const std::string& nick) {
    const bool badge = !personnel && e.wanted && !hp_jailed(e);
    return std::string(badge ? "\x8D" : "") + "`" + nick + "'";
}

namespace {

// The card's name triple (first / `nick' / surname).
struct NameTriple {
    std::string first, nick, last;
};
}  // namespace

// The PERSONNEL card's value 0x4607B0(person):
// base 100 (types 0x1A / 0x1B / 0x1F) or 50 (0x1C / 0x1D) + (vt+268 - fear(g) +
// hostility(g) + vt+272 + Intelligence) / 4 + 10 * vt+316, g = his faction bits,
// which a listed man carries as the recruiter's (0x4CF0A0 L862): 0x460A20's quote
// toward the human gang (core::wage_quote).
int hp_hire_cost(const core::World& w, const core::Entity& e) {
    core::Entity as_listed = e;
    as_listed.gang = human_gang_idx(w);
    return core::wage_quote(as_listed, w.wage_percent());
}

namespace {

int human_lieutenants(const core::World& w) {
    const int hg = human_gang_idx(w);
    return hg < 0 ? 0 : lieutenant_count(w.entities().all(), hg);
}

}  // namespace

std::vector<std::size_t> pool_hoods(const core::World& w) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    // GH#2 (player report, 2026-12-03; 1a / 1c): a man running a business is a posted
    // class-28 head on the command's +0x1BC (0x48E140 @0x48F0DB-@0x48F0FF; a posted lieutenant too,),
    // never on the pool +0x13C the HOODS page walks. That man is raw 28 (A
    // promotes the human's row men; 0x525710 posts a class 28 / 31 occupier only), so the
    // class-29 test alone drops him; a class-29 occupier is not posted and stays in the pool.
    // Lane simrest round 4: the +0x114 man of the +0x1BC re-make's retired head (GW10) keeps
    // crew link 0 but is on that record's list, not on +0x13C (0x6CFB30 frees no man):
    // core::on_retired_record drops him, as the planner's +0x13C walk does (World::ai_field_units).
    // The men of this PC's player. human_member_live is true for every player's men, so in a match
    // the page mixed in the other players' hoods, and a press on one of them did nothing.
    const int mine = human_gang_idx(w);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].raw_tag == 29 && all[i].crew_leader_index1 == 0 && all[i].gang == mine && w.human_member_live(i) &&
            !core::on_retired_record(all[i], all))
            out.push_back(i);
    return out;
}

std::vector<std::size_t> hoods_sorted(const core::World& w, int key) {
    std::vector<std::size_t> out = pool_hoods(w);
    const auto& all = w.entities().all();
    std::stable_sort(out.begin(), out.end(),
                     [&](std::size_t a, std::size_t b) {
                         return hp_skill(all[a], key) > hp_skill(all[b], key);
                     });
    if (out.size() > 96) out.resize(96);
    return out;
}

// The list build 0x602230 walks playerGang+636, the human's
// +0x27C (World::human_listed), and splits it by the type byte +10.
bool pick_personnel_tab(BookState& st, const core::World& w) {
    for (int t = 0; t < 3; ++t)
        if (!personnel_rows(st, w, t).empty()) {
            st.pers_tab = t;
            return true;
        }
    return false;
}

// Carry r16 (GU27): 0x602230 (05F/00602230), the type split of the +0x27C list into the three snapshot
// lists, only while the rebuild flag +14084 is set. The recode's list is World::human_listed (the men on the live
// list); the split reads no more of the man than his type byte +10, as retail's does.
void personnel_snapshot(const BookState& st, const core::World& w) {
    if (!st.pers_dirty) return;
    st.pers_dirty = false;
    for (auto& l : st.pers_lists) l.clear();
    const auto& all = w.entities().all();
    for (const std::size_t i : w.human_listed(w.local_gang()))
        for (int t = 0; t < 3; ++t)
            if (all[i].raw_tag == kHpTabType[t]) st.pers_lists[static_cast<std::size_t>(t)].push_back(i);
}

std::vector<std::size_t> personnel_rows(const BookState& st, const core::World& w, int tab) {
    personnel_snapshot(st, w);
    return st.pers_lists[static_cast<std::size_t>(std::clamp(tab, 0, 2))];
}

int personnel_sort_key(int tab, int key) {
    if (key < 0 || key > 10) return -1;
    if (tab == 2) return key;
    return key == 0 ? 0 : -1;   // a specialist's card shows Intelligence only
}

std::vector<std::size_t> personnel_sorted(const BookState& st, const core::World& w, int tab, int key) {
    std::vector<std::size_t> out = personnel_rows(st, w, tab);
    const int k = personnel_sort_key(tab, key);
    if (k < 0) return out;
    const auto& all = w.entities().all();
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
        return hp_skill(all[a], k) > hp_skill(all[b], k);
    });
    return out;
}

std::vector<std::size_t> hire_page_rows(const BookState& st,
                                        const core::World& w) {
    // GU27: the cards are the last fill's (pers_card_tab), not the tab byte's.
    return st.right_mode == BookRight::Personnel
               ? personnel_sorted(st, w, pers_cards_tab(st), st.pers_sort_key)
               : hoods_sorted(w, st.hood_key);
}

void HirePage::deselect() const {
    BookState& st = bx_.st;
    close_clip();
    if (st.right_mode == BookRight::Personnel)
        st.pers_sel = -1;
    else
        st.hood_sel = -1;
    st.hood_pick = SIZE_MAX;
}

void HirePage::close_clip() const { hp_clip_close(bx_); }

void hp_clip_close(const BookContext& bx_) {
    BookState& st = bx_.st;
    if (!st.hp_clip) return;
    st.hp_clip = false;
    // 0x416BF0 (HOODS): a changed pay commits through 0x680090 (cmd 12).
    // 0x416C50 (PERSONNEL) closes without a commit.
    if (st.right_mode != BookRight::Hoods || st.hood_sel < 0) return;
    const std::vector<std::size_t> rows = hire_page_rows(st, bx_.app.world);
    const std::size_t r =
        static_cast<std::size_t>(st.pers_scroll + st.hood_sel);
    if (r >= rows.size()) return;
    const core::Entity& e = bx_.app.world.entities().all()[rows[r]];
    if (st.hp_clip_val != e.paid_wage())
        bx_.app.cmd.set_pay({static_cast<std::uint32_t>(rows[r]),
                             st.hp_clip_val});
}

bool HirePage::assign_selected() const {
    BookState& st = bx_.st;
    if (st.left_mode != BookLeft::Gang || st.right_mode != BookRight::Hoods ||
        st.roster_sel < 0 || static_cast<std::size_t>(st.roster_sel) >= st.roster.size() ||
        st.hood_sel < 0 || st.hood_sel >= 4 || st.hp_clip || !hooks_.assign) return false;
    const auto rows = hire_page_rows(st, bx_.app.world);
    if (st.pers_scroll < 0) return false;
    const auto row = static_cast<std::size_t>(st.pers_scroll) + static_cast<std::size_t>(st.hood_sel);
    if (row >= rows.size() || rows[row] != st.hood_pick) return false;
    const auto who = rows[row];
    if (button_state(kHpTeamId) != 0 || !hp_slot_draggable(bx_.app.world, who)) {
        bx_.cues.play(UiCue::Invalid);
        return true;
    }
    deselect();
    hooks_.assign(who);
    return true;
}

int HirePage::button_state(int id) const {
    const BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    // 159: the gang page's selected lieutenant has a full team (9) or no
    // unit list; 157: the gang holds 8 lieutenants.
    if (id == kHpTeamId) {
        if (st.roster.empty()) return 2;
        const std::size_t leader = st.roster[static_cast<std::size_t>(
            std::clamp(st.roster_sel, 0,
                       static_cast<int>(st.roster.size()) - 1))];
        if (team_size(w.entities().all(), leader) >= 9) return 2;
    }
    if (id == kHpPromoteId && human_lieutenants(w) >= 8) return 2;
    // A jailed / kidnapped selected HOODS slot forces 156 / 157 / 159.
    if (st.right_mode == BookRight::Hoods && st.hood_sel >= 0 &&
        (id == kHpKillId || id == kHpPromoteId || id == kHpTeamId)) {
        const std::vector<std::size_t> rows = hire_page_rows(st, w);
        const std::size_t r =
            static_cast<std::size_t>(st.pers_scroll + st.hood_sel);
        if (r < rows.size() &&
            (hp_jailed(w.entities().all()[rows[r]]) ||
             hp_kidnapped(w, rows[r])))
            return 2;
    }
    return 0;
}

namespace {

// The selected slot's button column: {id, row, normal frame}. HOODS:
// 155 sack (6), 156 kill (9), 157 promote (25), 158 pay (18), 159 team
// (79). PERSONNEL hood: 157 lieutenant (25), 158 pay demand (18), 159 team
// (79), 155 pool (22); specialists: 158 (18) row 1, 155 "Recruit" (79)
// row 4. Pressed = +1, disabled = +2 (800: fr111).
struct HpButton {
    int id, row;
    std::size_t fr;
};
std::vector<HpButton> hp_buttons(const BookState& st, const core::World& w,
                                 std::size_t row) {
    if (st.right_mode == BookRight::Hoods)
        return {{kHpSackId, 0, 6},
                {kHpKillId, 1, 9},
                {kHpPromoteId, 2, 25},
                {kHpPayId, 3, 18},
                {kHpTeamId, 4, 79}};
    const auto& all = w.entities().all();
    if (row < all.size() && all[row].raw_tag == 29)
        return {{kHpPromoteId, 0, 25},
                {kHpPayId, 1, 18},
                {kHpTeamId, 2, 79},
                {kHpSackId, 3, 22}};
    return {{kHpPayId, 1, 18}, {kHpSackId, 4, 79}};
}

}  // namespace

void HirePage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    // GU27 (OpenGOC lead, verified 2026-12-03): the PERSONNEL list rebuild 0x602230 re-syncs the
    // type tab whenever the selected one is empty: 0x406E1F = 0x418230 takes the first non-empty tab in the
    // order accountant / lawyer / hood and re-enters the page (setMode(0, 6)); with none, setMode(0, 1)
    // closes the page as 165 does. The recode's rows are rebuilt every frame, so the check runs here.
    if (st.right_mode == BookRight::Personnel && personnel_rows(st, world, st.pers_tab).empty()) {
        deselect();
        if (!pick_personnel_tab(st, world)) {
            st.pers_sort_key = -1;
            st.report_tab = -1;   // 0x602230: setMode(0, 1), +15049 = 2, +5324 = -1
            set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Restore);
            return;
        }
        st.pers_card_tab = -1;   // GU27: 0x602230 L189 -> 0x405759 (the fill)
    }
    const bool pers = st.right_mode == BookRight::Personnel;
    const std::vector<std::size_t> rows = hire_page_rows(st, world);
    const int total = static_cast<int>(rows.size());
    const auto scroll_ref = [this, pers]() -> int& {
        return pers ? bx_.st.hire_scroll : bx_.st.pers_scroll;
    };
    const int scroll = hire_fill_clamp(scroll_ref(), total);
    int& sel_ref = pers ? st.pers_sel : st.hood_sel;
    const int sel = sel_ref;
    const std::size_t sel_row =
        sel >= 0 && scroll + sel < total
            ? rows[static_cast<std::size_t>(scroll + sel)]
            : SIZE_MAX;
    const auto& a = bx_.app.assets;
    // B (0x5E7530 / 0x5E7E50 latch sites, 0x5E7990 0x5E8140 fire
    // sites): HOODS 157 / 159 / 231 / 232 and PERSONNEL 155 / 157 / 159 / 231 / 232 / 233 act
    // on the RELEASE over the same id. The press is the click-ack and the latch (+15216);
    // the widget's action moves to on_release, run by HirePage::track.
    const auto add_l = [this, &wl](bool latched, int id, WidgetRect r,
                                   std::function<void()> act) -> Widget& {
        if (!latched) return wl.add(id, r, std::move(act));
        Widget& w = wl.add(id, r, [this, id] {
            bx_.cues.play(UiCue::Click);
            bx_.st.hp_latch = id;
        });
        w.on_release = std::move(act);
        return w;
    };
    const auto add_p = [&add_l](bool latched, int id, const PieceHit& ph,
                                std::function<void()> act) -> Widget& {
        Widget& w = add_l(latched, id, ph.rect, std::move(act));
        w.mask = ph.mask();
        return w;
    };
    // 0x58F810 (right 5 only): the clip spinners 162 / 163 first, then any
    // other point inside the clip piece is swallowed.
    if (!pers && st.hp_clip && sel_row != SIZE_MAX) {
        wl.add(kHpPayUpId,
               {ps.BX(ui::kBMoneyBtnL), ps.BY(ui::kBMoneyBtnL), ps.W(24),
                ps.W(24)},
               [this] {
                   bx_.st.hp_clip_val = std::min(999, bx_.st.hp_clip_val + 1);
                   spin_press(bx_, kHpPayUpId, true);   // Silent, repeats
               });
        wl.add(kHpPayDownId,
               {ps.BX(ui::kBMoneyBtnR), ps.BY(ui::kBMoneyBtnR), ps.W(24),
                ps.W(24)},
               [this] {
                   bx_.st.hp_clip_val = std::max(0, bx_.st.hp_clip_val - 1);
                   spin_press(bx_, kHpPayDownId, true);
               });
        wl.add(kHpClipId,
               {ps.BX(ui::kBMoneyPlate), ps.BY(ui::kBMoneyPlate), ps.W(130),
                ps.W(132)});
    }
    // The strip: HOODS sort keys 743-753 (none disabled), PERSONNEL type
    // tabs 743-745 (2 = no candidates of that type).
    // GL1: retail's strip hit (book/strip_hit.h; 0x5901A0 / 0x592EE0 -> 0x62A940):
    // the fr66 / fr107 plate, the fr67 / fr108 lit face's size.
    const int strip_n = pers ? 3 : 11;
    const StripHit strip_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_lr),
                             kBHpStrip, pers ? 107u : 66u, pers ? 108u : 67u};
    for (int i = 0; i < strip_n; ++i) {
        if (pers && personnel_rows(st, world, i).empty()) continue;
        wl.add(kHpStripId0 + i, strip_hit.item(ui::verb_slot_b(kBHpStrip, i)),
               [this, pers, i] {
                   BookState& s = bx_.st;
                   int& cur = pers ? s.pers_tab : s.hood_key;
                   bx_.cues.play(UiCue::Click);   // f: the ack precedes the unchanged test
                   if (cur == i) return;
                   deselect();
                   (pers ? s.hire_scroll : s.pers_scroll) = 0;
                   cur = i;
                   if (pers) s.pers_card_tab = -1;   // GU27: 0x5E7E50 -> 0x405759
               });
    }
    // 165 "Close Page": setMode(0, 1) — the right page restores.
    wl.add(kHpCloseId,
           {ps.BX(kBHpCorner), ps.BY(kBHpCorner), ps.W(22), ps.W(21)},
           [this] {
               deselect();
               bx_.st.pers_sort_key = -1;   // RECRUIT-SORT: leaving the page clears it
               set_pages(bx_.st, bx_.confirm, BookLeft::Keep,
                         BookRight::Restore);
               bx_.cues.play(UiCue::Click);
           });
    // RECRUIT-SORT (recode extra): on PERSONNEL each skill row of the selected man's card (label and stars,
    // left of the button column) picks the list's sort key; the active row again clears it. The same man
    // stays selected on his new row (the list pages by kHireScrollStep).
    if (pers && sel_row != SIZE_MAX) {
        const bool specialist = world.entities().all()[sel_row].raw_tag != 29;
        const int nrows = specialist ? 1 : 11;
        for (int j = 0; j < nrows; ++j) {
            const int row = specialist ? 10 : j;
            const int key = specialist ? 0 : j;
            const B tl{kHpLabelX6, kHpStarY6[row], kHpLabelX8, kHpStarY8[row]};
            const int x0 = ps.BX(tl), y0 = ps.BY(tl);
            const int x1 = ps.ox + static_cast<int>(
                (ps.hi ? kHpStarX8 + 5 * 19 : kHpStarX6 + 5 * 14) * ps.s);
            const int h = static_cast<int>((ps.hi ? 16 : 13) * ps.s);
            wl.add(kHpSortId0 + key, {x0, y0, x1 - x0, h}, [this, key, sel_row] {
                BookState& s = bx_.st;
                s.pers_sort_key = s.pers_sort_key == key ? -1 : key;
                const std::vector<std::size_t> now = hire_page_rows(s, bx_.app.world);
                const auto it = std::find(now.begin(), now.end(), sel_row);
                if (it != now.end()) {
                    const int idx = static_cast<int>(it - now.begin());
                    s.hire_scroll = idx / kHireScrollStep * kHireScrollStep;
                    s.pers_sel = idx - s.hire_scroll;
                }
                bx_.cues.play(UiCue::Click);
            });
        }
    }
    // The selected slot's buttons (hit-tested for the selected slot only;
    // a state-2 button is dead to 0x62A6C0).
    if (sel_row != SIZE_MAX) {
        for (const HpButton& b : hp_buttons(st, world, sel_row)) {
            if (button_state(b.id) == 2) continue;
            const B bb = hp_button(b.row);
            // (LAY-3): the record's fr0 at record + hotspot (fr6 28x25 / 38x34, the rest
            // 26x25 / 37x34 on the rungs), plus its mask (0x5901A0 / 0x590FD0 -> 0x62A6C0).
            const PieceHit r = ll_btn(a, ps, bb, b.fr);
            const int id = b.id;
            add_p(id == kHpPromoteId || id == kHpTeamId || (pers && id == kHpSackId), id, r,
                  [this, id, sel_row, pers] {
                BookState& s = bx_.st;
                const core::World& w = bx_.app.world;
                if (id == kHpPayId) {   // 158: the money clip toggle
                    if (s.hp_clip) {
                        close_clip();
                    } else {
                        // U13 / 0x5E7530 (HOODS) and 0x5E7E50
                        // (PERSONNEL) close the gang page's clips first (0x416A70(1),
                        // 0x416B20(1): each commits).
                        pay_clip_close(bx_);
                        s.hp_clip = true;
                        s.hp_clip_val =
                            pers ? hp_hire_cost(w, w.entities().all()[sel_row])
                                 : w.entities().all()[sel_row].paid_wage();
                    }
                    bx_.cues.play(UiCue::Click);
                    return;
                }
                if (!pers) {
                    const std::size_t mi = sel_row;
                    if (id == kHpSackId || id == kHpKillId) {
                        // The factory 2-button dialog: "Do you really want
                        // to sack / kill \"%s\" %s?" (nick, surname).
                        char msg[160];
                        std::snprintf(msg, sizeof(msg), "Do you really want to %s %s?",
                                      id == kHpSackId ? "sack" : "kill", bx_.wq.member_label(mi, s.roster).c_str());
                        bx_.confirm.active = true;
                        bx_.confirm.text = msg;
                        const bool kill = id == kHpKillId;
                        bx_.confirm.on_yes = [this, mi, kill]() {
                            if (kill)
                                bx_.app.cmd.kill_member(
                                    {static_cast<std::uint32_t>(mi)});
                            else
                                bx_.app.cmd.dismiss(
                                    {static_cast<std::uint32_t>(mi)});
                            bx_.st.hood_sel = -1;
                            bx_.cues.play(UiCue::Click);
                        };
                        bx_.cues.play(UiCue::Click);
                        return;
                    }
                    deselect();
                    if (id == kHpPromoteId && hooks_.promote) hooks_.promote(mi);
                    if (id == kHpTeamId && hooks_.assign) hooks_.assign(mi);
                    return;
                }
                const int row = static_cast<int>(sel_row);
                // 0x5E8140 flush both gang clips before the
                // 157 / 155 verbs (159's drag-verb twin flushes too: CHOICE, 0x5E8140
                // does not).
                pay_clip_close(bx_);
                if (id == kHpPromoteId) {
                    // c: 0x5E8140 run 0x5EDC40 first, then the deselect 0x4171A0.
                    if (hooks_.hire_as_lieutenant) hooks_.hire_as_lieutenant(row);
                    deselect();
                    return;
                }
                deselect();
                if (id == kHpTeamId) {
                    if (hooks_.hire_as_member) hooks_.hire_as_member(row);
                    return;
                }
                // 155: recruit to the pool, cmd 26 (0x5EE040: a tag 26 / 27
                // with the gang's slot filled raises the replace-confirm first).
                const std::uint8_t cand_tag = w.entities().all()[sel_row].raw_tag;
                const int hgi2 = human_gang_idx(w);
                const bool replacing =
                    hgi2 >= 0 &&
                    ((cand_tag == 26 &&
                      w.gangs()[static_cast<std::size_t>(hgi2)]
                              .accountant_index1 != 0) ||
                     (cand_tag == 27 &&
                      w.gangs()[static_cast<std::size_t>(hgi2)]
                              .attorney_index1 != 0));
                const auto commit_hire = [this, row]() {
                    const CmdResult r = bx_.app.cmd.hire_to_pool({row});
                    if (r.ok) {
                        bx_.cues.play(UiCue::Message);
                    } else {
                        bx_.cues.play(UiCue::Invalid);
                        // Order-refused voice, -7 (0x5BBEE0).
                        if (bx_.refusal_voice) bx_.refusal_voice(r.refusal);
                    }
                };
                if (replacing) {
                    bx_.confirm.active = true;
                    bx_.confirm.text =
                        cand_tag == 26
                            ? "Do you really want to replace your current "
                              "accountant?"
                            : "Do you really want to replace your current "
                              "lawyer?";
                    bx_.confirm.on_yes = commit_hire;
                    bx_.cues.play(UiCue::Click);
                } else {
                    commit_hire();
                }
            });
        }
    }
    // 233 (the hood tab only): "Move all hoods to pool", net cmd 47.
    if (pers && st.pers_tab == 2 && a.mg_lr && a.mg_lr->size() > 125) {
        const assets::Sprite& f = (*a.mg_lr)[125];
        add_l(true, kHpAllPoolId,
               {ps.BX(kBHpAllPool), ps.BY(kBHpAllPool), ps.W(f.w),
                ps.W(f.h)},
               [this] {
                   pay_clip_close(bx_);   // 0x5E8140
                   deselect();
                   const CmdResult r = bx_.app.cmd.hire_all_to_pool();
                   if (r.ok) {
                       bx_.cues.play(UiCue::Message);
                   } else {
                       bx_.cues.play(UiCue::Invalid);
                       if (bx_.refusal_voice) bx_.refusal_voice(r.refusal);
                   }
               });
    }
    // The 231 / 232 arrows, present only while enabled
    // (a state-2 arrow is dead to 0x62A6C0); one click = four cards.
    if (hire_up_enabled(scroll))
        add_p(true, kHireUpId,
               // (LAY-7): fr7 at record + hotspot (640 hot (-5,0): x 579..605; 800 24x57 /
               // 24x59), half-open, plus its mask (0x5901A0 L39 / L42 -> 0x62A6C0).
               piece_hit(ps, book_bank(a, ps.hi, a.mg_spres), kBHireUp, kHireUpFr,
                         PageRect{kBHireUp.x6, kBHireUp.y6, kHireArrowW, kHireArrowH}),
               [this, scroll_ref, pers] {
                   deselect();
                   int& s = scroll_ref();
                   s = hire_scroll_up(s);
                   if (pers) bx_.st.pers_card_tab = -1;   // GU27: 0x5E8140 231 -> 0x405759
                   bx_.cues.play(UiCue::Click);
               });
    if (hire_down_enabled(scroll, total))
        add_p(true, kHireDownId,
               piece_hit(ps, book_bank(a, ps.hi, a.mg_spres), kBHireDown, kHireDownFr,
                         PageRect{kBHireDown.x6, kBHireDown.y6, kHireArrowW, kHireArrowH}),
               [this, scroll_ref, total, pers] {
                   deselect();
                   int& s = scroll_ref();
                   // 0x5E8140 232 clamps by list[+14072] (the tab's), then fills.
                   s = hire_scroll_down(
                       s,
                       pers ? static_cast<int>(
                                  personnel_rows(bx_.st, bx_.app.world, bx_.st.pers_tab).size())
                            : total,
                       pers);
                   if (pers) bx_.st.pers_card_tab = -1;   // GU27: 0x5E8140 232 -> 0x405759
                   bx_.cues.play(UiCue::Click);
               });
    // 166-169: the portrait rects select the slot.
    for (int k = 0; k < 4; ++k) {
        const auto row = static_cast<std::size_t>(scroll) + static_cast<std::size_t>(k);
        if (row >= rows.size()) break;
        wl.add(kHpSlotId0 + k, hp_portrait_widget(ps, k), [this, k, pers, who = rows[row]] {
            BookState& s = bx_.st;
            if (!pers && s.clock_ms - s.hood_press_ms < 500u && s.hood_sel == k && s.hood_pick == who &&
                assign_selected()) return;
            deselect();
            (pers ? s.pers_sel : s.hood_sel) = k;
            if (!pers) {
                s.hood_pick = who;
                s.hood_press_ms = s.clock_ms;
            }
            bx_.cues.play(UiCue::Click);
        });
    }
    (void)sel_ref;
}

// (0x5E7990 0x5E8140): the latched id fires only when the id
// under the pointer at the release is still the pressed one (+9572 == +148); a release
// anywhere else drops the latch silently. The pressed face stays lit wherever the pointer
// goes (+148 is frozen while LMB is down).
void HirePage::track(const PageSpace& ps, float mx, float my, bool lmb) {
    BookState& st = bx_.st;
    if (st.hp_latch == 0) return;
    const int latched = st.hp_latch;
    const bool up = st.open && (st.right_mode == BookRight::Hoods ||
                                st.right_mode == BookRight::Personnel);
    if (!up) {
        st.hp_latch = 0;
        return;
    }
    WidgetList hit;
    layout(ps, hit);
    const Widget* h = hit.at(mx, my);
    if (!h || h->id != latched) {
        st.hp_latch = 0;
    } else if (!lmb) {
        st.hp_latch = 0;
        if (h->on_release) h->on_release();
    }
}

void HirePage::draw(const BookPaint& p, float mx, float my) const {
    const core::World& world = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    BookState& st = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const Rgba kInk = bx_.inks.ink;
    const Rgba kInkRed = bx_.inks.red;
    const auto& a = bx_.app.assets;
    const bool pers = st.right_mode == BookRight::Personnel;
    const std::vector<std::size_t> rows = hire_page_rows(st, world);
    const int total = static_cast<int>(rows.size());
    int& scroll = pers ? st.hire_scroll : st.pers_scroll;
    scroll = hire_fill_clamp(scroll, total);
    int& sel = pers ? st.pers_sel : st.hood_sel;
    if (sel >= 0 && scroll + sel >= total) {
        sel = -1;
        st.hp_clip = false;
    }
    // The strip: base plate + the lit key / tab, PERSONNEL's empty types
    // covered (0x471AD0 / 0x473B40 strip records +2318 / +2368).
    {
        const std::size_t base = pers ? 107 : 66, lit = pers ? 108 : 67,
                          dis = pers ? 111 : 78;
        // GL1: the rung's own record + offsTab-3 table (ui::verb_slot_b).
        p.put_hotB(a.mg_lr, base, kBHpStrip);
        const int n = pers ? 3 : 11;
        const int cur = pers ? st.pers_tab : st.hood_key;
        for (int i = 0; i < n; ++i) {
            const ui::B sb = ui::verb_slot_b(kBHpStrip, i);
            const auto ui_ = static_cast<std::size_t>(i);
            if (pers && personnel_rows(st, world, i).empty())
                p.put_hotB(a.mg_lr, dis + ui_, sb);
            else if (i == cur)
                p.put_hotB(a.mg_lr, lit + ui_, sb);
        }
    }
    const auto stars = [&](int hs, B b0, int step6, int step8) {
        for (int n = 0; n < hs / 2 + (hs & 1); ++n) {
            const B b{static_cast<short>(b0.x6 + step6 * n), b0.y6,
                      static_cast<short>(b0.x8 + step8 * n), b0.y8};
            p.putB(a.mg_ll1, n < hs / 2 ? 3u : 4u, b);
        }
    };
    const auto money = [](int v) { return "$" + std::to_string(v); };
    const int pers_key = pers ? personnel_sort_key(pers_cards_tab(st), st.pers_sort_key) : -1;
    for (int k = 0; k < 4; ++k) {
        if (scroll + k >= total) break;
        const std::size_t r = rows[static_cast<std::size_t>(scroll + k)];
        p.putB(a.mg_lr1, 4, hp_slot(kBHpPlate, k));
        NameTriple nm;
        bool jailed = false, kidnapped = false, red = false;
        int key_byte_hs = 0;
        {
            const core::Entity& e = world.entities().all()[r];
            std::string first, nick, sur;
            if (wq.person_triple(e, first, nick, sur)) {
                nm.first = first;
                nm.nick = nick;
                nm.last = sur;
            } else {   // No joined-name split; the non-personnel arm's label
                nm.last = wq.member_label(r, st.roster);
            }
        }
        if (!pers) {
            const core::Entity& e = world.entities().all()[r];
            jailed = hp_jailed(e);
            kidnapped = hp_kidnapped(world, r);
            red = e.paid_wage() + 20 < e.wage_demand;
            key_byte_hs = hp_half_stars(st.hood_key, hp_skill(e, st.hood_key));
        } else if (pers_key >= 0) {   // RECRUIT-SORT: the active key's stars (retail draws none here)
            const core::Entity& e = world.entities().all()[r];
            key_byte_hs = hp_half_stars(pers_key, hp_skill(e, pers_key));
        }
        const B pb = hp_slot(kBHpPortrait, k);
        if (kidnapped) {
            p.putB(a.mg_ll, 29, pb);
        } else {
            // The row's face is the person's own 0x53D690
            // composition (his +0x24 parts, his kind's outfit class), the
            // one the gang page and the Resources card draw - not the
            // id-hashed stand-in, which showed a different face per page.
            if (const assets::Sprite* pt = person_portrait(
                    bx_.st, bx_.app.assets, world.entities().all()[r],
                    face_seed_bias(world), &world))
                draw_sprite_scaled(out, *pt, ps.BX(pb), ps.BY(pb), ps.W(64),
                                   ps.W(64));
            if (jailed) p.putB(a.mg_ll, 28, pb);
        }
        // The pin rides normal portraits (HOODS); PERSONNEL always.
        if (pers || (!jailed && !kidnapped))
            p.putB(a.mg_ll1, 23, hp_slot(kBHpPin, k));
        if (sel == k) p.putB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
        const Rgba ink = red ? kInkRed : kInk;
        if (!nm.first.empty()) p.textB(hp_slot(kBHpName, k), nm.first, ink);
        // g: the nick line is drawn whatever the nick (an empty one prints `').
        p.textB(hp_slot(kBHpNick, k), hp_nick_text(world.entities().all()[r], pers, nm.nick), ink);
        p.textB(hp_slot(kBHpSurname, k), nm.last, ink);
        // The sort-key stars on the card top. B23: Hoods only: 0x473B40 draws none.
        if (!pers || pers_key >= 0) stars(key_byte_hs, hp_slot(kBHpStar0, k), 16, 19);
        p.putB(a.mg_ll1, 63, hp_slot(kBHpPayBox, k));
        if (pers) {
            p.textB(hp_slot(kBHpPay, k),
                    money(hp_hire_cost(world, world.entities().all()[r])), kInk);
        } else {
            const core::Entity& e = world.entities().all()[r];
            p.textB(hp_slot(kBHpDemand, k), money(e.wage_demand), ink);
            p.textB(hp_slot(kBHpPay, k), money(e.paid_wage()), ink);
        }
    }
    p.putB(a.mg_ll, 62, kBHpCorner);
    // 233 on the hood tab (LieutRight fr125, pressed 126).
    if (pers && st.pers_tab == 2 && a.mg_lr && a.mg_lr->size() > 126) {
        p.putB(a.mg_lr,
               st.hp_latch == kHpAllPoolId   // The latched id's face
                   ? 126u
                   : 125u,
               kBHpAllPool);
    }
    // The SP_Res arrows (fr7 / fr10, pressed fr8 / fr11 while
    // LMB is held over them); a disabled arrow is not drawn.
    const auto arrow = [&](const B& b, std::size_t fr) {
        const bool h = st.hp_latch == (fr == kHireUpFr ? kHireUpId : kHireDownId);
        p.put_hotB(a.mg_spres, h ? fr + 1 : fr, b);   // B23: retail adds the hot spot
    };
    if (hire_up_enabled(scroll)) arrow(kBHireUp, kHireUpFr);
    if (hire_down_enabled(scroll, total)) arrow(kBHireDown, kHireDownFr);
    // B23: the notepad is drawn whatever is selected: Hoods always (0x7A6C1E, L329),
    // Personnel while its first slot is filled (0x7A75A6).
    if (!pers || total > scroll) p.putB(a.mg_ll1, 53, kBHpNotepad);
    // The detail panel for the selected slot.
    if (sel < 0) return;
    const std::size_t r = rows[static_cast<std::size_t>(scroll + sel)];
    const bool specialist = pers && world.entities().all()[r].raw_tag != 29;
    const auto skill_row = [&](int row, int i, std::uint8_t b) {
        const B lb{kHpLabelX6, kHpLabelY6[row], kHpLabelX8, kHpLabelY8[row]};
        p.textB(lb, kHpSkillNames[i], i == pers_key ? kInkRed : kInk);   // RECRUIT-SORT
        stars(hp_half_stars(i, b),
              B{kHpStarX6, kHpStarY6[row], kHpStarX8, kHpStarY8[row]}, 14,
              19);
    };
    if (specialist) {
        // Types 26 / 27: one row — Intelligence at the +1444 berth.
        skill_row(10, 0, world.entities().all()[r].intelligence);
    } else {
        for (int i = 0; i < 11; ++i)
            skill_row(i, i, hp_skill(world.entities().all()[r], i));
    }
    for (const HpButton& b : hp_buttons(st, world, r)) {
        const B bb = hp_button(b.row);
        std::size_t fr = b.fr;
        if (button_state(b.id) == 2)
            fr = ps.hi ? kHpDisabled8 : b.fr + 2;
        else if (st.hp_latch == b.id ||
                 (!(b.id == kHpPromoteId || b.id == kHpTeamId || (pers && b.id == kHpSackId)) &&
                  (st.lmb && ll_btn(a, ps, bb, b.fr).over(mx, my))) ||
                 (b.id == kHpPayId && st.hp_clip))
            fr = b.fr + 1;
        p.putB(a.mg_ll, fr, bb);
    }
    // The money clip (slot +48): HOODS = the pay being edited, PERSONNEL =
    // the hire value (read-only: 0x58F810 hit-tests 162 / 163 on right 5
    // only); the gang cash under it.
    if (!st.hp_clip) return;
    // B23: the order is plate, L, R, tally, bills, cash (0x471AD0).
    p.putB(a.mg_ll, 97, ui::kBMoneyPlate);
    // The pressed face is the latched id's (0x471AD0: 32 / 34).
    p.putB(a.mg_ll, st.lmb && st.spin_hp && st.spin_id == kHpPayUpId ? 32 : 31,
           ui::kBMoneyBtnL);
    p.putB(a.mg_ll, st.lmb && st.spin_hp && st.spin_id == kHpPayDownId ? 34 : 33,
           ui::kBMoneyBtnR);
    if (a.mg_ll1)
        draw_digits(out, *p.bk(a.mg_ll1), 5, ps.BX(ui::kBMoneyTally),
                    ps.BY(ui::kBMoneyTally), ps.W(84), ps.W(19),
                    st.hp_clip_val, true, ps.s);
    p.putB(a.mg_lwr1, 0, ui::kBMoneyBills);
    const int hgi = human_gang_idx(world);
    if (a.mg_lwr1 && hgi >= 0)
        draw_digits(out, *p.bk(a.mg_lwr1), 1, ps.BX(ui::kBMoneyCash),
                    ps.BY(ui::kBMoneyCash), ps.W(85), ps.W(21),
                    world.gangs()[static_cast<std::size_t>(hgi)].cash, true,
                    ps.s);
}

}  // namespace goc::game::ui::book
