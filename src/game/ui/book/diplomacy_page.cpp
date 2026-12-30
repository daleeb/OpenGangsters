#include "game/ui/book/clipboard_panel.h"
#include "core/sim/person_identity.h"
#include "game/playing_tables.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/gang_tabs.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/strip_hit.h"
#include "game/ui/retail_text_break.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

using assets::Rgba;

namespace {
using ui::B;
// 0x4785D0 / 0x478C90, table +5140 = 0x7A9ED8 / 0x7AEBC8. Tooltip row = id - 1.
constexpr B kBGangTabs{11, 41, 11, 50};       // +22 Diplomacy fr0, ids 709-713
constexpr B kBSnitchTabs{11, 302, 11, 379};   // +880 fr35, ids 714-716 "Snitch"
constexpr short kTabY6[5] = {6, 58, 110, 162, 214};
constexpr short kTabY8[5] = {4, 68, 134, 199, 264};
constexpr short kTabX6 = 5, kTabX8 = 2;
constexpr B kBColumn{243, 44, 307, 51};       // +864 fr32, id 708 Map / Gangsters
// offsTab 2 item 0 under the 708 record (0x5FC220: 640
// 0x7A6650 / 0x7A6668 (17, 38), 800 0x7AB340 / 0x7AB358 (20, 51)).
constexpr B kBColumnItem0{260, 82, 327, 102};
constexpr B kBPanelSnitch{46, 142, 70, 183};  // +554 Diplomacy1 fr2
constexpr B kBPanelBack{46, 142, 56, 176};    // +204 Diplomacy1 fr0
constexpr B kBPanelFront{46, 142, 70, 183};   // +198 Diplomacy1 fr1
constexpr B kBBtn[5] = {{58, 202, 73, 250},   // +210.. fr17-21, ids 100-104
                        {97, 202, 122, 250},
                        {137, 202, 171, 250},
                        {176, 202, 220, 250},
                        {215, 202, 269, 250}};
constexpr B kBOwnMark[5] = {{53, 192, 66, 237},   // +350.. fr16: my setting
                            {92, 192, 115, 237},
                            {132, 192, 164, 237},
                            {171, 192, 213, 237},
                            {210, 192, 262, 237}};
constexpr B kBTheirMark[5] = {{53, 215, 66, 269},  // +380.. fr11+row: theirs
                              {92, 215, 115, 269},
                              {132, 215, 164, 269},
                              {171, 215, 213, 269},
                              {210, 215, 262, 269}};
constexpr B kBPort{47, 62, 59, 73};           // +44
constexpr B kBPin{44, 60, 56, 77};            // +54 LL1 fr23
constexpr B kBName[3] = {{120, 63, 146, 78}, {120, 78, 146, 96}, {120, 93, 146, 114}};
constexpr B kBBanner{62, 46, 95, 50};         // +120
constexpr B kBList{46, 287, 55, 348};         // +944 Diplomacy1 fr3
constexpr B kBRow0{60, 304, 74, 351};         // +950 + 20i
constexpr int kRows = 7, kRowPitch6 = 13, kRowPitch8 = 16, kRowW6 = 194, kRowW8 = 237;
// The snitch's money clip on the right page (+1090 ...).
constexpr B kBClip{425, 344, 535, 430};       // LL fr97
constexpr B kBClipBills{444, 379, 552, 473};  // LawyerRight1 fr0
constexpr B kBClipTop{436, 328, 543, 407};    // LL1 fr27
constexpr B kBClipAccept{436, 333, 557, 415};  // id 116 LL fr101-103
constexpr B kBClipReject{513, 333, 644, 415};  // id 117 LL fr104-106
constexpr B kBClipOffer{448, 404, 563, 506};
constexpr B kBClipCash{448, 434, 564, 540};

WidgetRect tab_rect(const PageSpace& ps, const B& base, int i) {
    const int x = ps.hi ? base.x8 + kTabX8 : base.x6 + kTabX6;
    const int y = (ps.hi ? base.y8 + kTabY8[i] : base.y6 + kTabY6[i]);
    return {ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
            ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), ps.W(33), ps.W(52)};
}
WidgetRect btn_rect(const PageSpace& ps, const B& b, int w6, int h6) {
    return {ps.BX(b), ps.BY(b), ps.W(w6), ps.W(h6)};
}

// Four gang colours, Unattached, the page arrow, then three informants.
// Round shared edges once so there are no dead strips between hit targets.
constexpr int kPageTab = 5;
WidgetRect compact_tab(const PageSpace& ps, int slot) {
    const int top = ps.BY(kBGangTabs), bottom = ps.BY({0, 457, 0, 584});
    const auto edge = [&](int i) { return top + (bottom - top) * i / 9; };
    return {ps.X(12), edge(slot), ps.X(44) - ps.X(12), edge(slot + 1) - edge(slot)};
}

// A strip of the same colour as the map marker stays visible even when
// the portrait is dark or selected. Leave the red selection outline clear.
void draw_gang_band(const BookPaint& p, int tab, int row) {
    const PageSpace& ps = p.ps;
    const auto r = compact_tab(ps, tab);
    const int x = ps.X(17), y = r.y + r.h / 4;
    const int rim = std::max(1, ps.W(1)), w = std::max(2, ps.W(4)), h = r.h / 2;
    fill_rect_alpha(p.out, x - rim, y - rim, w + 2 * rim, h + 2 * rim, {57, 39, 26, 255}, 255);
    fill_rect_alpha(p.out, x, y, w, h, present::gang_map_colour_row(row), 255);
    fill_rect_alpha(p.out, x, y, rim, h, {255, 255, 255, 255}, 80);
}
[[maybe_unused]] B row_b(int i) {
    return {kBRow0.x6, static_cast<short>(kBRow0.y6 + kRowPitch6 * i), kBRow0.x8,
            static_cast<short>(kBRow0.y8 + kRowPitch8 * i)};
}
// Tab k's art is colour k's (the hat bands red / green / blue /
// orange, fr 1 + k / 6 + k), so it names the live gang of colour row k, city+0x214[g] == k
// (the clipboard's strips and list 13 + k key the same way); -1 = none. Was: gang slot k, so
// in an Orange game the red tab opened the player. 0x74EDA0 writes the
// per-tab leader table +17084 and disables state 2 only (falling is state 1).
// The writer is 0x74EDA0 (run by 0x5FD8A0 at every planning entry / session start):
// +17084[k] = 0x666B10(city, k) = the command (slot 0x1FC + 4v) of the first slot v whose colour
// byte (+0x214) is k, and +17104 + k = 2 (a grey, unswitchable tab) when that command's life
// state is "dead" (1.1; a burning man is state 4 and stays live). The Organizer exists
// only between weeks, so the snapshot is the live value. A slot with no command (the recode
// zeroes an eliminated gang's, CHOICE: retail keeps the old command in its slot) keeps
// the old rule: live while the gang is active.
struct TabCmd {
    int gang = -1;            // the slot v, -1 = no gang of that colour
    std::uint32_t cmd1 = 0;   // the command's entity index + 1 (0 = none)
    bool dead = false;        // +17104 + k == 2
};
TabCmd tab_cmd(const core::World& w, int tab) {
    TabCmd t;
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        if (w.gangs()[g].colour_index != tab) continue;
        t.gang = static_cast<int>(g);
        t.cmd1 = w.gang_slot_command_index1(g);
        if (t.cmd1 != 0 && t.cmd1 <= w.entities().all().size()) {
            const core::Entity& e = w.entities().all()[t.cmd1 - 1];
            t.dead = !e.alive && !e.burning && !e.falling;
        } else {
            t.dead = !w.gangs()[g].active;
        }
        break;
    }
    return t;
}
// Tab k names the gang of colour row k when its command
// lives; -1 = grey.
int gang_of_tab(const core::World& w, int tab) {
    const TabCmd t = tab_cmd(w, tab);
    return t.gang >= 0 && !t.dead ? t.gang : -1;
}
}  // namespace

std::vector<std::size_t> DiplomacyPage::rival_rows() const {
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    std::vector<std::size_t> rows;
    // Every gang slot is walked; the page's capacity is its three
    // Snitch tabs.
    for (std::size_t g = 0; g < world.gangs().size(); ++g) {
        if (g == human || !world.gangs()[g].active) continue;
        if (rows.size() >= kDiploRivalRows) break;
        rows.push_back(g);
    }
    return rows;
}

std::vector<std::size_t> DiplomacyPage::prisoner_rows() const {
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const auto& abs = world.orders().abductions();
    const auto& all_p = world.entities().all();
    std::vector<std::size_t> rows;
    for (std::size_t ai = 0; ai < abs.size() && rows.size() < 4; ++ai) {
        const auto& ab = abs[ai];
        if (ab.captor_index1 == 0 || ab.captor_index1 > all_p.size())
            continue;
        if (all_p[ab.captor_index1 - 1].gang != static_cast<int>(human))
            continue;
        if (ab.captive_index1 == 0 || ab.captive_index1 > all_p.size())
            continue;
        if (!all_p[ab.captive_index1 - 1].alive) continue;
        rows.push_back(ai);
    }
    return rows;
}

// The rows of Map / Gangsters: the gang's people the player can name (the
// target gate's identity-known test).
std::vector<std::size_t> DiplomacyPage::known_people(std::size_t g) const {
    const core::World& world = bx_.app.world;
    const int human = human_gang_idx(world);
    std::vector<std::size_t> out;
    const auto& all = world.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < kRows; ++i) {
        if (all[i].kind != core::EntityKind::Person || !all[i].alive) continue;
        if (all[i].gang != static_cast<int>(g)) continue;
        if (static_cast<int>(g) == human || game::stage_person_ok(all[i], human))
            out.push_back(i);
    }
    return out;
}

void DiplomacyPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const bool compact = more_gangs(bx_);
    const auto gang_rect = [&](int i) { return compact ? compact_tab(ps, i) : tab_rect(ps, kBGangTabs, i); };
    const auto snitch_rect = [&](int i) {
        return compact ? compact_tab(ps, kPageTab + 1 + i) : tab_rect(ps, kBSnitchTabs, i);
    };
    // 709-713: the gang tabs (Red, Green, Blue, Orange; 713 Unattached has no
    // recode list). 0x5ECBA0: picks the gang, leaves the snitch (book+17756 = -1) and
    // shows the card again (book+17080 = 1).
    for (int i = 0; i < 4; ++i) {
        const int g = gang_of_tab(world, gang_tab_row(bx_, i));
        if (g < 0) continue;
        wl.add(kDiploTabId0 + i, gang_rect(i), [this, g] { pick_tab(g, false); });
    }
    if (more_gangs(bx_))
        wl.add(kGangSwitchId, compact_tab(ps, kPageTab), [this] {
            bx_.st.second_gangs = !bx_.st.second_gangs;
            bx_.cues.play(UiCue::Click);
        });
    // 713 Unattached (0x5ECBA0; +17108 = 2 on the buildings tray, 0x5ECBA0):
    // the people tray's list 17 (0x751140: cat 3, sub 6), no card.
    if (st.dip_tray == 0)
        wl.add(kDiploTabId0 + 4, gang_rect(4), [this] { pick_tab(bx_.st.dip_gang, true); });
    // 714-716: the Snitch tabs. The strip hit 0x62ACA0 answers 714 + k for a live tab and
    // 11 (a swallowed click, no action) for a state-2 one. 0x5ECBA0: only a tab other
    // than the selected one acts: the click cue, the card hidden (the gang tab index kept), the
    // snitch chosen, his offer text (0x751370), the left clipboard list off.
    for (int k = 0; k < 3; ++k) {
        if (st.dip_tab_state[static_cast<std::size_t>(k)] == 2) {
            wl.add(kDiploSnitchTabId0 + k, snitch_rect(k));
            continue;
        }
        wl.add(kDiploSnitchTabId0 + k, snitch_rect(k), [this, k] {
            BookState& s = bx_.st;
            if (s.dip_snitch == k) return;
            bx_.cues.play(UiCue::Click);
            s.dip_card_shown = false;
            s.dip_snitch = k;
            snitch_text(s, bx_.app.world, bx_.app.assets);
        });
    }
    // 708: Map / Gangsters.
    // / 0x62ACA0: the fr32 plate, then the inclusive box of fr33's size at
    // offsTab 2 item 0 (640 260..296 x 82..118, 800 327..371 x 102..146).
    const StripHit col_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_dp), kBColumn,
                           32, 33};
    wl.add(kDiploListId, col_hit.item(kBColumnItem0),
           [this] {
               // 0x5ECBA0: 708 (and the corner 165) swap the right page, and
               // coming back from the map opens card +17660.
               BookState& ls = bx_.st;
               ls.dip_list = !ls.dip_list;
               ls.right_mode = ls.dip_list ? BookRight::Map : BookRight::Diplomacy;
               ls.map_dirty = true;
               if (!ls.dip_list && ls.dip_card < 0 && !card_rows().empty()) ls.dip_card = 0;
               bx_.cues.play(UiCue::Click);
           });
    if (!st.dip_unattached && st.dip_gang >= 0 && st.dip_card_shown && st.dip_snitch < 0 &&
        static_cast<std::size_t>(st.dip_gang) != human) {
        const auto g = static_cast<std::size_t>(st.dip_gang);
        // 100-104: Alliance / Peace / Cease Fire / Aggression / War
        // (0x750D70; cmd 45, World::set_player_stance).
        for (int s5 = 0; s5 < 5; ++s5)
            add_piece(wl, kDiploStanceId0 + s5,
                      piece_box(ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_dp),
                                kBBtn[s5], 17 + static_cast<std::size_t>(s5),
                                btn_rect(ps, kBBtn[s5], 38, 35)),
                      [this, g, s5] {
                const core::World& w = bx_.app.world;
                bx_.app.cmd.set_stance({static_cast<std::uint32_t>(human_gang_slot(w)),
                                        static_cast<std::uint32_t>(g), s5});
                bx_.cues.play(s5 == 4 ? UiCue::Message : UiCue::Click);
            });
    }
    if (st.dip_snitch >= 0) {
        // 100-104 with a snitch selected (0x5ECBA0 -> 0x750D70): the click cue plays at
        // once, then the toggle flips (0x750D70) unless k is the buyer's own colour row
        // (L27: 0x403463 = city+0x214[human]), and the offer is re-quoted (0x751370).
        // RESIDUAL: a colour row with no gang (a game without all four colours) would read a null
        // table entry in retail; here it is refused like the own colour.
        for (int k = 0; k < 5; ++k)
            add_piece(wl, kDiploStanceId0 + k,
                      piece_box(ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_dp), kBBtn[k],
                                17 + static_cast<std::size_t>(k), btn_rect(ps, kBBtn[k], 38, 35)),
                      [this, k, human] {
                BookState& s = bx_.st;
                bx_.cues.play(UiCue::Click);
                std::size_t t = BookState::kHoodsToggle;
                if (k < 4) {
                    const int row = gang_tab_row(bx_, k);
                    const int gid = bx_.app.world.gang_of_colour_row(row);
                    if (gid < 0 || static_cast<std::size_t>(gid) == human) return;
                    t = BookState::dip_toggle_of(row);
                }
                s.dip_toggle[t] = !s.dip_toggle[t];
                snitch_text(s, bx_.app.world, bx_.app.assets);
            });
        // The money clip (0x4785D0): Accept 116 only while the offer is shown and its
        // cash test passed (state 2 draws fr 103 and has no hit). The press latches (0x5ECBA0
        // cue, state 1); the purchase runs at the release over the same id (track()).
        // 117 Reject has no widget (+17761 is 2 from 0x74E8D0 and never written: it draws fr 106,
        // dead). The clip plate itself swallows a click (0x592C60 answers 10).
        // (merge 55): the pieces are hit on their fr0 faces (0x592C60 L53 / L59 -> 0x62A6C0):
        // Accept LL fr101, the plate LL fr97 answering 10.
        if (st.dip_clip) {
            const auto& llb = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
            if (st.dip_accept != 2)
                add_piece(wl, kDiploAcceptId,
                          piece_box(ps, llb, kBClipAccept, 101, btn_rect(ps, kBClipAccept, 26, 25)), [this] {
                    bx_.cues.play(UiCue::Click);
                    bx_.st.dip_latch = kDiploAcceptId;
                    bx_.st.dip_accept = 1;
                });
            add_piece(wl, 10, piece_box(ps, llb, kBClip, 97, btn_rect(ps, kBClip, 110, 86)));
        }
    }
    // The left list (the +5088 panel in its page-14 branch); tabs 714-716 close it.
    if (st.dip_snitch < 0 && (st.dip_unattached || st.dip_gang >= 0)) {
        st.dip_list_target = [this](std::size_t ent) {
            BookState& c = bx_.st;
            const std::vector<std::size_t> rows = card_rows();
            const auto it = std::find(rows.begin(), rows.end(), ent);
            if (it != rows.end()) {
                c.dip_scroll = static_cast<int>(it - rows.begin());
                c.dip_card = 0;
            }
        };
        clipboard_diplomacy_layout(bx_, ps, wl);
    }
    layout_cards(ps, wl);
}

// 0x5ECBA0, the tabs 709-713: the tab that is up already does nothing; another one
// leaves the snitch, shows the card, deselects (0x417100) and starts both lists at the top.
void DiplomacyPage::pick_tab(int gang, bool unattached) const {
    BookState& st = bx_.st;
    if (st.dip_snitch < 0 && st.dip_unattached == unattached && (unattached || st.dip_gang == gang)) return;
    st.dip_gang = gang;
    st.dip_unattached = unattached;
    st.dip_snitch = -1;
    st.dip_card_shown = true;
    st.dip_card = -1;
    st.dip_scroll = 0;
    st.dip_list_scroll = 0;
    st.dip_row = SIZE_MAX;
    st.dip_place.clear();
    st.cb.highlight.clear();
    st.map_dirty = true;
    bx_.cues.play(UiCue::Click);
}

// 0x74FE30 / 0x74EFA0: the shown gang's hoods the player can name, the boss
// object apart, sorted best first on key +17656. For the fifth tab (a1 == 4) the
// hoods (class 29) of the city's two free lists +0x124 / +0x64, as list 17 of the Clipboard.
std::vector<std::size_t> DiplomacyPage::card_rows() const {
    const BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    const int h = human_gang_idx(w);
    const auto& all = w.entities().all();
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const core::Entity& e = all[i];
        if (e.kind != core::EntityKind::Person || !e.alive) continue;
        if (st.dip_unattached) {
            if (e.gang >= 0 || e.detached || e.raw_tag != 29) continue;
        } else if (e.gang != st.dip_gang || e.raw_tag < 26 || e.raw_tag > 30) {
            continue;
        }
        if (e.identity_known_to(h)) out.push_back(i);
    }
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
        return hp_skill(all[a], st.dip_sort) > hp_skill(all[b], st.dip_sort);
    });
    return out;
}

namespace {
constexpr B kCardUp{584, 188, 723, 163};     // +2354 id 231, SP_Res fr7 / 8
constexpr B kCardDown{584, 244, 723, 232};   // +2368 id 232, fr10 / 11
constexpr B kCardDesel{401, 436, 401, 436};  // +2128 id 164, 23x21 on both rungs
constexpr int kCardUpId = 231, kCardDownId = 232, kCardDeselId = 164;
B card_sort_item(int i) { return ui::verb_slot_b(kBHpStrip, i); }   // GL1
}  // namespace

void DiplomacyPage::layout_cards(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    if (st.right_mode != BookRight::Diplomacy) return;
    const std::vector<std::size_t> rows = card_rows();
    const int n = static_cast<int>(rows.size());
    st.dip_scroll = std::clamp(st.dip_scroll, 0, std::max(0, n - 1));
    for (int k = 0; k < 4 && st.dip_scroll + k < n; ++k) {
        const B pb = hp_slot(kBHpPortrait, k);
        wl.add(kHpSlotId0 + k, WidgetRect{ps.BX(pb), ps.BY(pb), ps.W(64), ps.W(64)}, [this, k] {
            bx_.st.dip_card = k;
            bx_.cues.play(UiCue::Click);
        });
    }
    // 0x592EE0 L33 / L36 test the Hoods table's own records (+2354 / +2368: SP_Resources
    // fr7 / fr10, whatever face is drawn): hot spot and frame size, masked.
    const auto& spb = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_spres);
    const auto& llb = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
    if (st.dip_scroll > 0)
        add_piece(wl, kCardUpId, piece_box(ps, spb, kCardUp, 7, WidgetRect{ps.BX(kCardUp), ps.BY(kCardUp), ps.W(20), ps.W(30)}), [this] {
            BookState& c = bx_.st;
            c.dip_card = -1;
            c.dip_scroll = std::max(0, c.dip_scroll - 4);
            bx_.cues.play(UiCue::Click);
        });
    if (n - st.dip_scroll > 4)
        add_piece(wl, kCardDownId, piece_box(ps, spb, kCardDown, 10, WidgetRect{ps.BX(kCardDown), ps.BY(kCardDown), ps.W(20), ps.W(30)}), [this] {
            BookState& c = bx_.st;
            c.dip_card = -1;
            c.dip_scroll += 4;
            bx_.cues.play(UiCue::Click);
        });
    if (st.dip_card >= 0)
        add_piece(wl, kCardDeselId, piece_box(ps, llb, kCardDesel, 21, WidgetRect{ps.BX(kCardDesel), ps.BY(kCardDesel), ps.W(23), ps.W(21)}), [this] {
            bx_.st.dip_card = -1;
            bx_.cues.play(UiCue::Click);
        });
    // GL1: retail's strip hit (book/strip_hit.h): the fr66 plate, fr67's size.
    const StripHit sort_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_lr),
                            kBHpStrip, 66, 67};
    for (int i = 0; i < 11; ++i) {
        wl.add(kHpStripId0 + i, sort_hit.item(card_sort_item(i)), [this, i] {
            BookState& c = bx_.st;
            if (c.dip_sort != i) {
                c.dip_sort = i;
                c.dip_scroll = 0;
                c.dip_card = -1;
            }
            bx_.cues.play(UiCue::Click);
        });
    }
    add_piece(wl, kHpCloseId, piece_box(ps, llb, kBHpCorner, 62, WidgetRect{ps.BX(kBHpCorner), ps.BY(kBHpCorner), ps.W(22), ps.W(21)}), [this] {
        BookState& c = bx_.st;
        c.dip_list = true;
        c.right_mode = BookRight::Map;
        c.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
}

// 0x478C90 (table +5068, the Hoods page's records): up to four cards,
// the notepad with the selected card's skills, the arrows, the corner, the strip.
void DiplomacyPage::draw_cards(const BookPaint& p, float mx, float my) const {
    const BookState& st = bx_.st;
    if (st.right_mode != BookRight::Diplomacy || st.left_mode != BookLeft::Diplomacy) return;
    const core::World& w = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const auto& all = w.entities().all();
    const Rgba ink = (*a.pal)[21];
    const Rgba red = (*a.pal)[176];
    const std::vector<std::size_t> rows = card_rows();
    const int n = static_cast<int>(rows.size());
    const auto stars = [&](int hs, B b0, int step6, int step8) {
        for (int k = 0; k < hs / 2 + (hs & 1); ++k) {
            const B b{static_cast<short>(b0.x6 + step6 * k), b0.y6,
                      static_cast<short>(b0.x8 + step8 * k), b0.y8};
            p.put_hotB(a.mg_ll1, k < hs / 2 ? 3u : 4u, b);
        }
    };
    for (int k = 0; k < 4 && st.dip_scroll + k < n; ++k) {
        const std::size_t r = rows[static_cast<std::size_t>(st.dip_scroll + k)];
        const core::Entity& e = all[r];
        p.put_hotB(a.mg_lr1, 4, hp_slot(kBHpPlate, k));
        const bool jailed = hp_jailed(e), kidnapped = hp_kidnapped(w, r);
        const bool selected = st.dip_card == k;
        const B pb = hp_slot(kBHpPortrait, k);
        const auto portrait = [&] {
            if (portrait_)
                if (const assets::Sprite* pt = portrait_(r))
                    draw_sprite_scaled(p.out, *pt, ps.BX(pb), ps.BY(pb), ps.W(64), ps.W(64));
        };
        if (kidnapped) {
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
            p.put_hotB(a.mg_ll, 29, pb);
        } else if (jailed) {
            portrait();
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
            p.put_hotB(a.mg_ll, 28, pb);
        } else {
            portrait();
            p.put_hotB(a.mg_ll1, 23, hp_slot(kBHpPin, k));
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
        }
        // 0x603030: only the player's own hoods can read red.
        const bool own_red = st.dip_gang == human_gang_idx(w) && e.paid_wage() + 20 < e.wage_demand;
        const Rgba c = own_red ? red : ink;
        std::string first, nick, sur;
        if (wq.person_triple(e, first, nick, sur)) {
            p.textB(hp_slot(kBHpName, k), first, c);
            if (!nick.empty()) p.textB(hp_slot(kBHpNick, k), "\"" + nick + "\"", c);
            p.textB(hp_slot(kBHpSurname, k), sur, c);
        }
        stars(hp_half_stars(st.dip_sort, hp_skill(e, st.dip_sort)), hp_slot(kBHpStar0, k), 16, 19);
    }
    p.put_hotB(a.mg_ll1, 53, kBHpNotepad);
    const auto arrow = [&](const B& b, std::size_t fr) {
        const bool h = st.lmb && piece_box(ps, book_bank(a, ps.hi, a.mg_spres), b, fr,
                                           {ps.BX(b), ps.BY(b), ps.W(20), ps.W(30)})
                                       .over(mx, my);
        p.put_hotB(a.mg_spres, h ? fr + 1 : fr, b);
    };
    if (st.dip_scroll > 0) arrow(kCardUp, 7);
    if (n - st.dip_scroll > 4) arrow(kCardDown, 10);
    if (st.dip_card >= 0 && st.dip_scroll + st.dip_card < n) {
        const core::Entity& e = all[rows[static_cast<std::size_t>(st.dip_scroll + st.dip_card)]];
        for (int i = 0; i < 11; ++i) {
            p.textB(B{kHpLabelX6, kHpLabelY6[i], kHpLabelX8, kHpLabelY8[i]}, kHpSkillNames[i], ink);
            stars(hp_half_stars(i, hp_skill(e, i)), B{kHpStarX6, kHpStarY6[i], kHpStarX8, kHpStarY8[i]}, 14, 19);
        }
        // Five buttons, always state 2 and never hit-tested on this page (0x592EE0).
        static constexpr std::size_t kDisabled6[5] = {8, 11, 27, 20, 81};
        for (int i = 0; i < 5; ++i)
            p.put_hotB(a.mg_ll, ps.hi ? 111 : kDisabled6[i],
                       B{568, static_cast<short>(319 + 27 * i), 711, static_cast<short>(395 + 36 * i)});
    }
    p.put_hotB(a.mg_ll, 62, kBHpCorner);
    p.put_hotB(a.mg_lr, 66, kBHpStrip);
    p.put_hotB(a.mg_lr, 67 + static_cast<std::size_t>(st.dip_sort), card_sort_item(st.dip_sort));
}

namespace {
void draw_tab_strips(const BookContext& bx_, const BookPaint& p) {
    const auto& world = bx_.app.world;
    const auto& a = bx_.app.assets;
    const auto& st = bx_.st;
    const PageSpace& ps = p.ps;
    // ---- the tab strips (0x4785D0 L53, L121): a cover on an empty slot ----
    p.put_hotB(a.mg_dp, 0, kBGangTabs);
    const auto item = [&](const B& base, int i, std::size_t fr) {
        const int x = ps.hi ? base.x8 + kTabX8 : base.x6 + kTabX6;
        const int y = ps.hi ? base.y8 + kTabY8[i] : base.y6 + kTabY6[i];
        p.put_at(a.mg_dp, fr, ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
                 ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), true);
    };
    const bool second = gang_tab_row(bx_, 0) != 0;
    if (second) {
        std::array<WidgetRect, 4> tabs{};
        const WidgetRect strip = picture_rect(p, a.mg_dp, 0, ps.BX(kBGangTabs), ps.BY(kBGangTabs));
        for (int i = 0; i < 4; ++i) {
            const int y = ps.hi ? kBGangTabs.y8 + kTabY8[i] : kBGangTabs.y6 + kTabY6[i] - 5;
            tabs[static_cast<std::size_t>(i)] = {strip.x, ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), strip.w,
                                                 static_cast<int>((ps.hi ? 64.0f : 52.0f) * ps.s)};
        }
        second_gang_tabs(p, tabs);
    }
    for (int i = 0; i < 5; ++i) {
        // 0x4785D0: the state bytes +17104..+17108, the selected tab lit while no
        // snitch is selected. Tab 4's state is 2 on the buildings tray.
        const int g = i < 4 ? gang_of_tab(world, gang_tab_row(bx_, i)) : -1;
        const bool grey = i < 4 ? g < 0 : st.dip_tray == 1;
        const bool lit = st.dip_snitch < 0 && (i < 4 ? (!st.dip_unattached && st.dip_gang == g && g >= 0)
                                                    : st.dip_unattached);
        if (lit && second && i < 4) {
            const int x = ps.hi ? kBGangTabs.x8 + kTabX8 : kBGangTabs.x6 + kTabX6;
            const int y = ps.hi ? kBGangTabs.y8 + kTabY8[i] : kBGangTabs.y6 + kTabY6[i];
            put_gang_picture(p, a.mg_dp, 1, gang_tab_row(bx_, i), ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
                             ps.oy + static_cast<int>(static_cast<float>(y) * ps.s));
        } else if (lit) item(kBGangTabs, i, 1 + static_cast<std::size_t>(i));
        else if (grey) item(kBGangTabs, i, 6 + static_cast<std::size_t>(i));
    }
    // 0x4785D0 fL57-L63 / 0x629B10: the strip states are the tab bytes (+17704..), the selected
    // snitch forced to 1: frame 39 + k lit, 42 + k covered (state 2), nothing for state 0.
    B snitches = kBSnitchTabs;
    if (more_gangs(bx_)) {
        // Reuse the first empty snitch tab for the arrow. Keep just this
        // tab from the three-tab strip before drawing the real strip below.
        p.put_hotB(a.mg_dp, 35, kBSnitchTabs);
        // Frame 42 has its own hotspot. Align its top with the portrait
        // at native row 5 (640) or 7 (800), before the strip is scaled.
        B cover = kBSnitchTabs;
        --cover.y6;
        cover.y8 -= 2;
        item(cover, 0, 42);
        snitches.y6 += 52;
        snitches.y8 += 65;
        std::fill(p.out.px.begin() + ps.BY(snitches) * p.out.w, p.out.px.end(), Rgba{0, 0, 0, 0});
    }
    p.put_hotB(a.mg_dp, 35, snitches);
    for (int i = 0; i < 3; ++i) {
        const int state = st.dip_snitch == i ? 1 : st.dip_tab_state[static_cast<std::size_t>(i)];
        if (state == 1) item(snitches, i, 39 + static_cast<std::size_t>(i));
        else if (state == 2) item(snitches, i, 42 + static_cast<std::size_t>(i));
    }
}

// Compose the nine tabs at the sprite bank's native resolution, including
// highlights and covers. Only this narrow strip is shortened to fit the book.
void draw_diplomacy_tabs(const BookContext& bx, const BookPaint& p, float mx, float my) {
    if (!more_gangs(bx)) {
        draw_tab_strips(bx, p);
        return;
    }
    const PageSpace& ps = p.ps;
    PageSpace native;
    native.hi = ps.hi;
    native.ox = -native.BX(kBGangTabs);
    native.oy = -native.BY(kBGangTabs);
    present::Framebuffer strip;
    strip.w = ps.hi ? 46 : 34;
    strip.h = ps.hi ? 534 + 65 : 416 + 52;
    strip.px.assign(static_cast<std::size_t>(strip.w) * strip.h, Rgba{0, 0, 0, 0});
    draw_tab_strips(bx, BookPaint{strip, native, p.assets});
    assets::Tile art;
    art.w = strip.w;
    art.h = strip.h;
    art.pixels = std::move(strip.px);
    const auto first = compact_tab(ps, 0), last = compact_tab(ps, 8);
    draw_tile_scaled(p.out, art, ps.BX(kBGangTabs), first.y, static_cast<int>(art.w * ps.s),
                     last.y + last.h - first.y);
    for (int i = 0; i < kGangs; ++i) {
        const int row = gang_tab_row(bx, i);
        if (gang_of_tab(bx.app.world, row) >= 0) draw_gang_band(p, i, row);
    }
    // The raised left rim sits outside the tab's recessed face.
    auto face = compact_tab(ps, kPageTab);
    face.x += ps.W(4);
    face.w -= ps.W(4);
    gang_switch_arrow(bx, p, face, mx, my);
}
}  // namespace

void DiplomacyPage::draw(const BookPaint& p, float mx_, float my_) const {
    const core::World& world = bx_.app.world;
    BookState& st = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const AppAssets& a = bx_.app.assets;
    const std::size_t human = human_gang_slot(world);
    const Rgba ink = bx_.inks.ink;
    draw_diplomacy_tabs(bx_, p, mx_, my_);
    p.put_hotB(a.mg_dp, 32, kBColumn);
    if (st.dip_list) {
        const int x = ps.hi ? kBColumnItem0.x8 : kBColumnItem0.x6;
        const int y = ps.hi ? kBColumnItem0.y8 : kBColumnItem0.y6;
        p.put_at(a.mg_dp, 33, ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
                 ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), true);
    }
    p.put_hotB(a.mg_ll1, 29, ui::kBCardPlate);
    // ---- the hoods without a gang (0x4785D0, tab 4): the panel, the five settings and the list;
    // the boss's card and the marks are a gang's (its `!= 4` block) ----
    if (st.dip_unattached && st.dip_card_shown) {
        p.put_hotB(a.mg_dp1, 0, kBPanelBack);
        p.put_hotB(a.mg_dp1, 1, kBPanelFront);
        for (int s5 = 0; s5 < 5; ++s5)
            p.put_hotB(a.mg_dp, 17 + static_cast<std::size_t>(s5), kBBtn[s5]);
        clipboard_diplomacy_draw(bx_, p, mx_, my_);
    }
    // ---- the gang: the boss's card, the five settings, both sides' marks ----
    if (!st.dip_unattached && st.dip_gang >= 0 && st.dip_card_shown &&
        static_cast<std::size_t>(st.dip_gang) < world.gangs().size()) {
        const auto g = static_cast<std::size_t>(st.dip_gang);
        const core::GangDef& gd = world.gangs()[g];
        p.textB(kBBanner, gd.name, ink);
        const auto& all = world.entities().all();
        // (0x750E00): the person is the tab's command (+17084[tab]), alive or
        // not, printed by his own getters (forename, "\"nick\"" ALWAYS, surname); without a
        // command (the CHOICE above) the first living tag-31 as before.
        std::size_t who = SIZE_MAX;
        const std::uint32_t cmd1 = world.gang_slot_command_index1(g);
        if (cmd1 != 0 && cmd1 <= all.size() && all[cmd1 - 1].gang == static_cast<int>(g)) {
            who = cmd1 - 1;
        } else {
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].gang == static_cast<int>(g) && all[i].raw_tag == 31 && all[i].alive) {
                    who = i;
                    break;
                }
        }
        if (who != SIZE_MAX) {
            if (const assets::Sprite* pt = portrait_ ? portrait_(who) : nullptr)
                draw_sprite_scaled(out, *pt, ps.BX(kBPort), ps.BY(kBPort), ps.W(64), ps.W(64));
            // 0x4785D0: the arrested piece (bank 0 fr 28) before the paperclip.
            if (all[who].arrested) p.put_hotB(a.mg_ll, 28, kBPort);
            p.put_hotB(a.mg_ll1, 23, kBPin);
            std::string fore, nick, sur;
            if (cmd1 != 0 && who == cmd1 - 1) {
                (void)world.command_name_triple(g, cmd1, fore, nick, sur);
            } else if (const data::NamesDat* pools = playing_names(world, a)) {
                core::PersonName pn;   // T1: retail's getters (person_identity.h)
                (void)core::person_name_parts(pools, all[who], pn);
                fore = pn.first;
                nick = pn.nick;
                sur = pn.sur;
            }
            p.textB(kBName[0], fore, ink);
            p.textB(kBName[1], "\"" + nick + "\"", ink);
            p.textB(kBName[2], sur, ink);
        }
        p.put_hotB(a.mg_dp1, 0, kBPanelBack);
        p.put_hotB(a.mg_dp1, 1, kBPanelFront);
        for (int s5 = 0; s5 < 5; ++s5)
            p.put_hotB(a.mg_dp, 17 + static_cast<std::size_t>(s5), kBBtn[s5]);
        if (g != human) {
            // (0x4785D0): the own mark reads the local gang's PENDING row
            // toward the shown gang (0x74EF10: byte[city+0x210 + 0x4BF + code]; the byte
            // 0x74EF40 / cmd 45 writes), the rival mark the rival's CURRENT row toward the local
            // gang (0x74EF70: byte[tabGang + 0x4BB + code]) - a live read, no lagged snapshot.
            // The rival frame is 11 + the TAB (the colour row, gang_of_tab's inverse), not the slot.
            const int mine =
                is_gang(human) && is_gang(g) ? std::clamp<int>(world.gangs()[human].pending_stance[g], 0, 4) : 2;
            p.put_hotB(a.mg_dp, 16, kBOwnMark[mine]);
            const int theirs =
                is_gang(human) && is_gang(g) ? std::clamp<int>(world.gangs()[g].stance[human], 0, 4) : 2;
            put_gang_picture(p, a.mg_dp, 11, world.gangs()[g].colour_index, ps.BX(kBTheirMark[theirs]),
                             ps.BY(kBTheirMark[theirs]));
        }
        clipboard_diplomacy_draw(bx_, p, mx_, my_);
    }
    // ---- a snitch (0x4785D0 fL64-L100): the card, the five buttons, the toggled marks, the
    // snitch's portrait / name, the speech plate ----
    if (st.dip_snitch >= 0 && st.dip_snitch < 3 &&
        st.dip_tab_spy[static_cast<std::size_t>(st.dip_snitch)] != 0) {
        const std::size_t spy = st.dip_tab_spy[static_cast<std::size_t>(st.dip_snitch)] - 1;
        p.put_hotB(a.mg_dp1, 0, kBPanelBack);
        p.put_hotB(a.mg_dp1, 2, kBPanelSnitch);
        // Buttons +566..: bank 24 fr 22 + 2k + state; the states book+17769.. are never written
        // (0x74E8D0 zeroes them), so the frames are always 22 / 24 / 26 / 28 / 30.
        for (int k = 0; k < 5; ++k) {
            if (k == 4) {   // the hoods without a gang
                p.put_hotB(a.mg_dp, 30, kBBtn[k]);
                if (st.dip_toggle[BookState::kHoodsToggle]) p.put_hotB(a.mg_dp, 15, kBTheirMark[k]);
                continue;
            }
            const int row = gang_tab_row(bx_, k);
            put_gang_picture(p, a.mg_dp, 22, row, ps.BX(kBBtn[k]), ps.BY(kBBtn[k]), 2);
            if (st.dip_toggle[BookState::dip_toggle_of(row)])
                put_gang_picture(p, a.mg_dp, 11, row, ps.BX(kBTheirMark[k]), ps.BY(kBTheirMark[k]));
        }
        const auto& all = world.entities().all();
        if (spy < all.size()) {
            if (const assets::Sprite* pt = portrait_ ? portrait_(spy) : nullptr)
                draw_sprite_scaled(out, *pt, ps.BX(kBPort), ps.BY(kBPort), ps.W(64), ps.W(64));
            p.put_hotB(a.mg_ll1, 23, kBPin);
            const Rgba c21 = a.pal ? (*a.pal)[21] : ink;   // the text records' byte 8 = 21
            if (const data::NamesDat* pools = playing_names(world, a)) {
                core::PersonName pn;
                (void)core::person_name_parts(pools, all[spy], pn);
                p.textB(kBName[0], pn.first, c21);   // +60 forename, +80 surname
                p.textB(kBName[1], pn.sur, c21);
            }
        }
        p.put_hotB(a.mg_dp1, 3, kBList);   // the plate +944
        // The seven speech rows (0x751370): 0x6A3910 at the record width over the
        // page font; rows at 640 y 304 / 317 / 330 / 343 / 356 / 369 / 381 (the last pitch is 12),
        // at 800 y 351 + 16 i.
        if (a.ui_font) {
            const Rgba c21 = a.pal ? (*a.pal)[21] : ink;
            const auto lines = snitch_lines(ui::PageMeasure{*a.ui_font, ps.hi, ps.s, ps.ts}, st.dip_text,
                                            ps.hi ? kRowW8 : kRowW6);
            static constexpr short kY6[7] = {304, 317, 330, 343, 356, 369, 381};
            for (int i = 0; i < kRows; ++i)
                if (!lines[static_cast<std::size_t>(i)].empty())
                    p.textB(B{kBRow0.x6, kY6[i], kBRow0.x8,
                              static_cast<short>(kBRow0.y8 + kRowPitch8 * i)},
                            lines[static_cast<std::size_t>(i)], c21);
        }
    }
}

void DiplomacyPage::draw_right(const BookPaint& p) const {
    const BookState& st = bx_.st;
    // 0x478C90: the clip draws on the right page while a snitch is selected and the
    // offer is shown (book+17768); the Accept frame is 101 + its state, Reject always fr 106.
    if (st.left_mode != BookLeft::Diplomacy || st.dip_snitch < 0 || !st.dip_clip) return;
    const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const std::size_t human = human_gang_slot(world);
    p.put_hotB(a.mg_ll, 97, kBClip);
    p.put_hotB(a.mg_lwr1, 0, kBClipBills);
    p.put_hotB(a.mg_ll1, 27, kBClipTop);
    p.put_hotB(a.mg_ll, 101u + st.dip_accept, kBClipAccept);
    // Reject: its state byte +17761 is 2 from 0x74E8D0 (fL88) and has no writer
    // (grep), and 0x5ECBA0 has no arm for the id: it always draws the disabled fr 106.
    p.put_hotB(a.mg_ll, 106, kBClipReject);
    if (const auto& d = p.bk(a.mg_ll1))
        draw_digits(p.out, *d, 5, ps.BX(kBClipOffer), ps.BY(kBClipOffer), ps.W(84), ps.W(19),
                    st.dip_price, true, ps.s);
    if (const auto& d = p.bk(a.mg_lwr1))
        draw_digits(p.out, *d, 1, ps.BX(kBClipCash), ps.BY(kBClipCash), ps.W(85), ps.W(21),
                    world.gangs()[human].cash, true, ps.s);
}

// 0x751230 (thunk 0x401F2D), the tab fill: walk the city's snitches in list order; a spent
// one (+0x9A) is skipped; the k-th other gets tab state 0 and table entry k. It never writes a 2 and
// never clears an entry, so a tab not refilled keeps its old state and pointer (a snitch dead
// mid-week keeps his entry: retail then reads a freed object, here his entity stays - the only
// well-defined analogue). A 4th unspent snitch would overrun retail's table into +17707 / +17756;
// the keeper 0x6633F0 tops the city up to three and every stock scenario authors three.
void snitch_fill_tabs(BookState& st, const core::World& w) {
    const auto& all = w.entities().all();
    std::size_t k = 0;
    for (const core::SpyPatrol::Spy& s : w.spy_patrol().spies()) {
        if (s.entity_index >= all.size() || !all[s.entity_index].alive || s.b9a != 0) continue;
        if (k >= st.dip_tab_spy.size()) break;
        st.dip_tab_state[k] = 0;
        st.dip_tab_spy[k] = s.entity_index + 1;
        ++k;
    }
}

void diplomacy_begin(BookState& st, const core::World& w) {
    reset_diplomacy(st);
    const int h = human_gang_idx(w);
    if (h >= 0 && static_cast<std::size_t>(h) < w.gangs().size()) {
        st.dip_gang = h;
        // The four tabs that the player's own colour is one of (a game with more than four gangs).
        st.second_gangs = w.gangs()[static_cast<std::size_t>(h)].colour_index >= kGangs;
    }
    snitch_fill_tabs(st, w);

    // Compare current settings towards this seat, not our outgoing offers.
    // Group simultaneous changes into a single notice after the newspaper.
    std::vector<int> current(w.gangs().size(), -1);
    st.dip_changes.clear();
    if (h >= 0 && static_cast<std::size_t>(h) < w.gangs().size() && w.gangs()[h].active) {
        for (std::size_t i = 0; i < w.gangs().size(); ++i) {
            const auto& rival = w.gangs()[i];
            if (i == static_cast<std::size_t>(h) || !rival.active) continue;
            const int next = rival.stance[h];
            if (next > core::kStanceWar) continue;
            current[i] = next;
            if (i >= st.dip_previous.size()) continue;
            const int prev = st.dip_previous[i];
            if (prev < 0 || prev == next) continue;
            const char* change = nullptr;
            switch (next) {
                case core::kStanceAlliance: change = " offered an alliance!"; break;
                case core::kStancePeace:
                    change = prev == core::kStanceAlliance ? " cancelled the alliance!" : " wants to make peace!";
                    break;
                case core::kStanceCeaseFire: change = " offered you a ceasefire!"; break;
                case core::kStanceAggression:
                    change = prev == core::kStanceWar ? " called off the war!" : " told us to stay away!";
                    break;
                case core::kStanceWar: change = " declared war on you!"; break;
                default: continue;
            }
            st.dip_changes.push_back((rival.name.empty() ? w.command_surname(i) : rival.name) + change);
        }
    }
    st.dip_previous = std::move(current);
}

namespace {
// The command's surname (the table +17084 entry's vt+0x74 = 0x6DE970 = this + 2050). The
// table's writer is the; its reading here is the command of the gang whose colour row is k.
std::string command_surname(const core::World& w, int gid) {
    return gid < 0 ? std::string{} : w.command_surname(static_cast<std::size_t>(gid));
}
}  // namespace

// 0x751370. The text, then (0x40627B / 0x6A3910 at draw) the rows; the price, the clip state.
void snitch_text(BookState& st, const core::World& w, const AppAssets& a) {
    if (st.dip_snitch < 0 || st.dip_snitch > 2) return;
    const std::uint32_t tab = st.dip_tab_spy[static_cast<std::size_t>(st.dip_snitch)];
    if (tab == 0) return;
    const std::uint32_t spy = tab - 1;
    const std::size_t human = human_gang_slot(w);
    // L80: "%s %s" of the snitch's forename (vt+0x70) and surname (vt+0x74).
    std::string name;
    if (const data::NamesDat* pools = playing_names(w, a); pools && spy < w.entities().all().size()) {
        core::PersonName pn;
        (void)core::person_name_parts(pools, w.entities().all()[spy], pn);
        name = pn.first + " " + pn.sur;
    } else {
        name = " ";
    }
    int n = 0;
    for (const bool t : st.dip_toggle) n += t ? 1 : 0;
    std::string src;
    int price = 0;
    if (n == 0) {
        src = name + " asks which gangs you want information on.";
    } else {
        // the count (0x405B00 = Spy::count[gid], the book-build snapshot) and price
        // (0x407F27 = 0x631F40, summed) of each set toggle: gang k = colour row k's gang, 4 = hoods.
        // With more gangs their colours come before the hoods, whose number is always the one after the last gang's.
        const int slots = w.gang_slots().n;
        const auto toggled = [&](int row) {
            return st.dip_toggle[row == slots ? BookState::kHoodsToggle : BookState::dip_toggle_of(row)];
        };
        std::array<int, kMaxGangs + 1> cnt{}, gid{};
        for (int k = 0; k <= slots; ++k) {
            if (!toggled(k)) continue;
            const auto i = static_cast<std::size_t>(k);
            gid[i] = k < slots ? w.gang_of_colour_row(k) : slots;
            if (gid[i] < 0) continue;
            cnt[i] = w.snitch_count(spy, static_cast<std::size_t>(gid[i]), static_cast<int>(human));
            price += w.snitch_price(spy, static_cast<std::size_t>(gid[i]), human);
        }
        src = "I know ";   // L121
        int left = n;
        // More answers than the original's four are shorter, so that they fit into the seven rows.
        const bool brief = n > kGangs;
        const int hoods_too = st.dip_toggle[BookState::kHoodsToggle] ? 1 : 0;
        for (std::size_t k = 0; k < w.gang_slots(); ++k) {   // k order
            if (!toggled(static_cast<int>(k))) continue;
            const std::string gname = command_surname(w, gid[k]);
            if (brief) {
                src += (cnt[k] > 0 ? std::to_string(cnt[k]) : std::string("none")) + " of " + gname + "'s";
                if (left == 1 + hoods_too) src += " hoods";
            } else if (cnt[k] == 1) src += "1 of " + gname + "'s hoods";
            else if (cnt[k] > 1) src += std::to_string(cnt[k]) + " of " + gname + "'s hoods";
            else src += "nothing of " + gname + "'s hoods";
            --left;
            if (left == 0) {   // the last toggle: "." and out of the gang loop (the word 0x7C116C)
                src += ".";
                break;
            }
            src += left == 1 ? " and " : ", ";
        }
        if (st.dip_toggle[BookState::kHoodsToggle]) {
            const int hoods = cnt[static_cast<std::size_t>(slots)];
            if (hoods == 1) src += "1 available hood.";
            else if (hoods > 1) src += std::to_string(hoods) + " available hoods.";
            else src += "no available hoods.";
        }
    }
    st.dip_text = src;
    // a priced offer shows the clip (Accept 0, or 2 when the cash is short); a free one
    // removes it, and nothing can be bought (the "reveal-all" case).
    if (price != 0) {
        st.dip_accept = w.gangs()[human].cash < price ? 2 : 0;
        st.dip_clip = true;
    } else {
        st.dip_clip = false;
    }
    st.dip_price = price;
}

std::array<std::string, 7> snitch_lines(const std::function<int(const std::string&)>& measure,
                                        const std::string& text, int width) {
    std::array<std::string, 7> rows;
    std::size_t start = 0, end = 0, n = 0;
    while (n < rows.size() && ui::retail_break_6a3910(measure, text, width, start, end)) {
        rows[n++] = text.substr(start, end - start);
        start = end;
    }
    return rows;
}

// 0x5E4500 case 0xE: the latched Accept (+17112 = &+17760). Off the id the state byte drops back
// to 0 and the latch clears; the release over 116 clears the state and runs 0x751820 (thunk
// 0x409110): the purchase, then book+17080 = 1 (the card returns, the gang tab kept), +17756 = -1,
// the clip removed, every tab state 2. The toggles and the price word stay.
void DiplomacyPage::track(const PageSpace& ps, float mx, float my, bool lmb) {
    BookState& st = bx_.st;
    if (st.dip_latch == 0) return;
    if (!st.open || st.left_mode != BookLeft::Diplomacy || st.dip_snitch < 0 || !st.dip_clip) {
        st.dip_latch = 0;
        return;
    }
    WidgetList hit;
    layout(ps, hit);
    const Widget* h = hit.at(mx, my);
    if (!h || h->id != st.dip_latch) {
        if (st.dip_accept == 1) st.dip_accept = 0;
        st.dip_latch = 0;
        return;
    }
    if (lmb) return;
    st.dip_latch = 0;
    st.dip_accept = 0;
    const core::World& w = bx_.app.world;
    SnitchBuyCmd c;
    c.gang = static_cast<std::uint32_t>(human_gang_slot(w));
    c.table[0] = st.dip_tab_spy[0];
    c.table[1] = st.dip_tab_spy[1];
    c.table[2] = st.dip_tab_spy[2];
    c.spy_entity = st.dip_tab_spy[static_cast<std::size_t>(st.dip_snitch)] - 1;
    const int slots = w.gang_slots().n;
    for (int k = 0; k <= slots; ++k)   // a bit for each colour, then the hoods'
        if (st.dip_toggle[k < slots ? BookState::dip_toggle_of(k) : BookState::kHoodsToggle])
            c.mask = static_cast<std::uint16_t>(c.mask | (1u << k));
    c.price = st.dip_price;
    (void)bx_.app.cmd.snitch_buy(c);
    st.dip_card_shown = true;
    st.dip_snitch = -1;
    st.dip_clip = false;
    st.dip_tab_state = {2, 2, 2};
}

}  // namespace goc::game::ui::book
