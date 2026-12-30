#include "game/ui/book/gang_page.h"
#include "game/ui/book/gang_tabs.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/lawyer_page.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/strip_hit.h"
#include "game/spr_font.h"
#include "game/ui/area_band.h"
#include "game/ui/book_map.h"
#include "core/orders/order_results.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/hud_style.h"
#include "game/ui/msg_reader.h"
#include "game/ui/retail_text_break.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

// Skill rows (gang page §4.2 label order).
static const char* kSkillNames[11] = {
    "Intelligence", "Organization", "Business", "Firearms", "Fists",
    "Knives", "Arson", "Explosives", "Intimidation", "Driving", "Stealth"};

bool kind_has_public_private(int k) {
    using OK = core::OrderKind;
    return k == static_cast<int>(OK::SmashUpBusiness) ||
           k == static_cast<int>(OK::TorchBusiness) ||
           k == static_cast<int>(OK::BombBusiness);
}
bool kind_has_repeat(int k) {
    using OK = core::OrderKind;
    return k == static_cast<int>(OK::Patrol) ||
           k == static_cast<int>(OK::CollectProtection) ||
           k == static_cast<int>(OK::GuardLocation) ||
           k == static_cast<int>(OK::GuardPosition);
}

// The card button's hit rect = its drawn per-rung berth (the draw's
// (BX, BY) of ui::kBCardBtn at the 26x25 face size).
// (LAY-3): retail tests the button record's fr0 (byte 5: 6 / 9 / 15 / 12 / 18, whatever
// the state) at record + hotspot, half-open, plus the frame's mask (0x62A6C0 -> 0x6A1420): 800 faces
// are 37x34 (fr6 38x34), 640 fr6 28x25, the rest 26x25.
static constexpr int kCardBtnFr0[5] = {6, 9, 15, 12, 18};
static PieceHit card_piece(const AppAssets& a, const PageSpace& ps, int cb) {
    const ui::B& bb = ui::kBCardBtn[cb];
    return piece_hit(ps, book_bank(a, ps.hi, a.mg_ll), bb, static_cast<std::size_t>(kCardBtnFr0[cb]),
                     ui::PageRect{bb.x6, bb.y6, cb == 0 ? 28 : 26, 25});
}

static WidgetRect piece_rect(const AppAssets& a, const PageSpace& ps,
                             const std::optional<assets::SpriteBank>& lo, const ui::B& b,
                             std::size_t fr);   // below
// A job-card button's hit rect = its drawn berth at its frame's size.
// Plus the frame's hot spot, where the draw (put_hotB) puts it and
// retail's hit test 0x62A6C0 -> 0x6A1420 tests it (x + hot_x, y + hot_y). At
// 640 fr47 (Previous) is hot (0,-10) and fr48 (Next) (0,3): without it
// Previous hit 10 px below its art and, laid out first, took Next's top.
static WidgetRect jc_rect(const AppAssets& a, const PageSpace& ps, const ui::B& b,
                          std::size_t fr) {
    return piece_rect(a, ps, a.mg_os, b, fr);
}

// U9: the card table +5092 (0x7A7F58 / 0x7ACC48) records that
// the right-page pass 0x471280 draws while the level (+12600) or a
// cost (+12609) is up: the plate +506 (LieutLeft fr97), the level buttons +638
// / +652 (LieutLeft piece3 111-113 / 114-116, on the 800 rung 117-119 /
// 120-122), the level face +624 (LieutLeft1 pieceN 79 + level, 800: 80 +
// level), the cost box +540 / +544 (LieutLeft1 $-digits from fr5) and the
// treasury box +568 / +572 (LawyerRight1 $-digits from fr1).
static constexpr ui::B kJcPlate{475, 344, 595, 430};
static constexpr ui::B kJcLvlDown{475, 403, 595, 504};
static constexpr ui::B kJcLvlUp{583, 403, 732, 504};
static constexpr ui::B kJcLvlFace{496, 403, 620, 504};
static constexpr ui::B kJcCostBox{498, 404, 623, 506};
static constexpr ui::B kJcCashBox{498, 432, 624, 540};
// (U11.3): the money clip, right-page-common table +5064 (0x7A6310 /
// 0x7AB000) records drawn by the right-page pass 0x471280 while the
// man's record +373 is set: the plate +16 (LieutLeft fr97), the spinners +22 /
// +36 (LieutLeft piece3 31 / 32 / 113 and 33 / 34 / 116; the 800 rung's third
// frames 119 / 122; states +5213 / +5214), the staged wage +50 / +5060+1814 /
// +58 (LieutLeft1 $-digits from fr5), the treasury plate +72 (LawyerRight1 fr0)
// and its digits +78 / +82 / +86 (LawyerRight1 from fr1).
static constexpr ui::B kClipPlate{342, 344, 428, 430};
static constexpr ui::B kClipUp{342, 403, 428, 504};
static constexpr ui::B kClipDown{450, 403, 565, 504};
static constexpr ui::B kClipWageBox{365, 404, 456, 506};
static constexpr ui::B kClipCashPlate{361, 377, 445, 473};
static constexpr ui::B kClipCashBox{365, 432, 457, 540};
static std::size_t clip_btn_fr(const PageSpace& ps, bool up, int state) {
    if (state >= 2) return static_cast<std::size_t>(up ? (ps.hi ? 119 : 113) : (ps.hi ? 122 : 116));
    return static_cast<std::size_t>((up ? 31 : 33) + state);
}
static std::size_t lvl_btn_fr(const PageSpace& ps, bool up, int state) {
    return static_cast<std::size_t>((ps.hi ? (up ? 120 : 117) : (up ? 114 : 111)) + state);
}
// A piece's hit rect: its frame at the record plus the frame's hot spot
// (retail paints every piece that way, 0x629820 -> 0x6A0820).
static WidgetRect piece_rect(const AppAssets& a, const PageSpace& ps,
                             const std::optional<assets::SpriteBank>& lo, const ui::B& b,
                             std::size_t fr) {
    int w = ps.W(24), h = ps.W(24), hx = 0, hy = 0;
    const auto& bank = book_bank(a, ps.hi, lo);
    if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
        const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
        w = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
        h = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
        hx = static_cast<int>(static_cast<float>((*bank)[fr].hotspot_x) * sc);
        hy = static_cast<int>(static_cast<float>((*bank)[fr].hotspot_y) * sc);
    }
    return {ps.BX(b) + hx, ps.BY(b) + hy, w, h};
}
// The hood sheet's five buttons (rec +1544 .. +1600, frames 22 / 6 / 9 / 25 / 18): same rule.
static PieceHit hood_piece(const AppAssets& a, const PageSpace& ps, int i) {
    const ui::B& bb = ui::kBHoodBtn[i];
    return piece_hit(ps, book_bank(a, ps.hi, a.mg_ll), bb, static_cast<std::size_t>(ui::kHoodBtnFr[i]),
                     ui::PageRect{bb.x6, bb.y6, ui::kHoodBtnFr[i] == 6 ? 28 : 26, 25});
}
static WidgetRect ll_rect(const AppAssets& a, const PageSpace& ps, const ui::B& b,
                          std::size_t fr) {
    return piece_rect(a, ps, a.mg_ll, b, fr);
}

// U9.1: Set Up Business's type picker, the Clipboard table +5088 records
// 0x473A70 draws: plates +0 / +6 (ClipB 244 / 254, the Clipboard's own
// backdrop and list plate), the tab strip +444 (640 (48,258) / 800 (51,323),
// offsTab 5: x +3 / +1, y 4 + 26i / 3 + 32i; ClipB base 229, lit 230+i, cover
// 235+i, ids 792-796), the arrows +474 / +488 (ClipB 240 / 242 and 241 / 243,
// ids 174 / 175) and the rows +514 + 20i ((102,291) 168x16 / (124,364) 196x21,
// inks 87 / 181 hover / 3 selected, ids 176-186).
static constexpr ui::B kSetupStrip{48, 258, 51, 323};
static constexpr ui::B kSetupUp{308, 416, 367, 381};
static constexpr ui::B kSetupDown{308, 446, 367, 430};
static ui::B setup_tab_b(int i) {
    return {static_cast<short>(kSetupStrip.x6 + 3), static_cast<short>(kSetupStrip.y6 + 4 + 26 * i),
            static_cast<short>(kSetupStrip.x8 + 1), static_cast<short>(kSetupStrip.y8 + 3 + 32 * i)};
}
static ui::B setup_row_b(int i) {
    return {102, static_cast<short>(291 + 17 * i), 124, static_cast<short>(364 + 21 * i)};
}
static WidgetRect setup_row_rect(const PageSpace& ps, int i) {
    const ui::B b = setup_row_b(i);
    return {ps.BX(b), ps.BY(b), static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
            static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s)};
}
// GAPUI: the Set Up card's selection plane (0x756A60 / 0x4EE080): the staged type's footprint round
// the staged cell, on the fine grid.
static std::vector<std::uint8_t> setup_selection_plane(const core::CityGrid& g, int size, int c,
                                                       int r) {
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh), 0);
    for (const auto& [x, y] : setup_footprint(size, c, r))
        if (x >= 0 && y >= 0 && x < fw && y < fh)
            sel[static_cast<std::size_t>(y) * static_cast<std::size_t>(fw) +
                static_cast<std::size_t>(x)] = 1;
    return sel;
}

// The Set Up card is ready to confirm: a type and a site it accepts (retail's
// +11705 is 2 while +12621 / +12640 hold, 0x5B82F0).
static bool setup_ready(const BookState& st, const core::World& w) {
    return st.setup.kind >= 0 && st.target_staged &&
           (st.setup.mode != 2 || st.setup.front.picked()) &&
           setup_stage_ok(w, st.setup, st.target_fc, st.target_fr, human_gang_idx(w));
}

// GAPUI: 0x5424B0(1) -> 0x5FBB70: the picker's new box takes the keyboard when no other edit has it.
void setup_opened(BookState& st) {
    setup_claim_focus(st.setup,
                      clipboard_has_keyboard(st) || team_line_has_keyboard(st) ||
                          save_name_has_keyboard(st),
                      st.clock_ms);
}

// 0x5FF120 case 9's tail after 0x541B90 found a row: 0x541FA0 then 0x542540 - the new type's site
// mask; a staged site it does not accept goes (retail keeps it and holds the confirm off, +12640; the
// recode re-picks).
void setup_row_staged(BookState& c, const core::World& w) {
    if (c.target_staged &&
        !setup_stage_ok(w, c.setup, c.target_fc, c.target_fr, human_gang_idx(w)))
        c.target_staged = false;
    c.setup.front = {};
    if (c.setup.mode == 2 && c.target_staged && w.grid())
        c.setup.front = setup_front_choices(*w.grid(), w.entities().all(), human_gang_idx(w),
                                           c.target_fc, c.target_fr, w.econ_state());
    c.map_dirty = true;
}

// 0x471280: right-page table +5064 (0x7A6310 / 0x7AB000).
// +378 plate, +384/+398 buttons, +412..+524 compass, +538 compact names.
// OrderScreen frames 59..92 use zero hotspots on both sets.
static constexpr ui::B kFrontPlate{330,191,413,240};
static constexpr ui::B kFrontCells[] = {
    {377,210,469,261}, {417,205,521,256}, {418,237,522,296},
    {418,278,521,347}, {377,278,470,348}, {345,278,430,346},
    {349,237,435,296}, {345,205,430,256}, {377,237,473,298}
};
static constexpr ui::B kFrontOK{468,307,586,384}, kFrontCancel{543,307,678,383};
static ui::B front_name(int i) {
    static constexpr short y8[] = {246,264,281,299,316,333,351,367};
    return {459, static_cast<short>(198 + 14 * i), 573, y8[i]};
}
static WidgetRect front_button(const PageSpace& ps, int id) {
    const bool ok = id == 199;
    const auto& b = ok ? kFrontOK : kFrontCancel;
    const int width = ps.hi ? (ok ? 36 : 40) : 30;
    const int height = ps.hi ? (ok ? 36 : 37) : 30;
    return {ps.BX(b), ps.BY(b), static_cast<int>(width * ps.s),
            static_cast<int>(height * ps.s)};
}

void setup_front_track(BookState& st, const PageSpace& ps, float x, float y, bool down) {
    auto& f = st.setup.front;
    if (!f.open || f.held < 0) return;
    const auto r = front_button(ps, f.held);
    if (!ui::point_in_rect(x, y, r.x, r.y, r.w, r.h)) f.held = -1;
    else if (!down) {
        // 0x69DF70 and 0x5B8B90: cancel clears the site, not the type.
        if (f.held == 200) {
            st.target_staged = false;
            st.map_dirty = true;
            f = {};
        } else {
            f.open = false;
            f.held = -1;
        }
    }
}

// U9.3: Recruit's type strip, right-page-common record +698 (table +5064):
// 640 (329,233) / 800 (410,290), offsTab 9 (x +20 / +23; y 101, 135, 169 /
// 111, 154, 197), LieutRight base 114, lit 115+i, cover 118+i (0x471280
// draws it while the card is up on page 0xB, the class's item lit).
static constexpr ui::B kRecStrip{329, 233, 410, 290};
static constexpr ui::B kRecItem[3] = {
    {349, 334, 433, 401}, {349, 368, 433, 444}, {349, 402, 433, 487}};
static WidgetRect rec_item_rect(const PageSpace& ps, int i) {
    const ui::B& b = kRecItem[i];
    return {ps.BX(b), ps.BY(b), ps.W(34), ps.W(34)};
}

const char* recruit_class_caption(int cls) {
    switch (cls) {
        case 26: return "Recruit an accountant";
        case 27: return "Recruit a lawyer";
        case 29: return "Recruit a hood";
        default: return "Recruit";
    }
}

const char* prot_level_caption(int level) {
    switch (level) {
        case 0: return "Level: Zero";
        case 1: return "Level: Low";
        case 2: return "Level: Normal";
        case 3: return "Level: High";
        case 4: return "Level: Very high";
        default: return "";
    }
}

// The selected card's team, the rows of 0x5FF5E0 L371 (at most nine).
// B (1e, 0x48FF60): the order is the class-29 men of his +0x1A0 list, then each
// class-28 head of his +0x1C0 list followed by that head's +0x114 squad. A man on the command's
// +0x1BC (class 28 posted, crew link 0) is on no team panel. Any other man whose crew link is the
// team (a squad whose head left, say) keeps his store order after them.
// Lane simrest round 4: the walk is the lieutenant's lists, so a man whose list hangs off a retired
// record (a +0x114 man of the +0x1BC re-make's retired head; the team of a first lieutenant
// killed captive: core::on_retired_record) is on no team panel, whatever his crew link says.
static std::vector<std::size_t> team_members(const core::World& w, std::size_t leader) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    const auto on_team = [&](std::size_t i) {
        return i < all.size() && all[i].kind == core::EntityKind::Person && all[i].alive &&
               i != leader && all[i].crew_leader_index1 == static_cast<std::uint32_t>(leader) + 1 &&
               !core::on_retired_record(all[i], all);
    };
    const auto listed = [&](std::size_t i) {
        return std::find(out.begin(), out.end(), i) != out.end();
    };
    const auto room = [&] { return out.size() < ui::kTeamRows; };
    for (std::size_t i = 0; i < all.size() && room(); ++i)   // the +0x1A0 hoods
        if (on_team(i) && all[i].raw_tag == 29 && all[i].head_index1 == 0) out.push_back(i);
    for (std::size_t i = 0; i < all.size() && room(); ++i) {   // each +0x1C0 head, then his +0x114
        if (!on_team(i) || all[i].raw_tag != 28 || listed(i)) continue;
        out.push_back(i);
        for (const std::uint32_t m1 : all[i].squad) {
            const std::size_t m = m1 > 0 ? m1 - 1 : all.size();
            if (room() && on_team(m) && !listed(m)) out.push_back(m);
        }
    }
    for (std::size_t i = 0; i < all.size() && room(); ++i)
        if (on_team(i) && !listed(i)) out.push_back(i);
    return out;
}
static WidgetRect team_row_rect(const PageSpace& ps, int i) {
    const int pitch = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
    const int x = ps.hi ? ui::kBTeamRow0.x8 : ui::kBTeamRow0.x6;
    const int y = (ps.hi ? ui::kBTeamRow0.y8 : ui::kBTeamRow0.y6) + i * pitch;
    const float sc = ps.s;
    return {ps.ox + static_cast<int>(static_cast<float>(x) * sc),
            ps.oy + static_cast<int>(static_cast<float>(y) * sc),
            static_cast<int>(static_cast<float>(ps.hi ? ui::kTeamRowW8 : ui::kTeamRowW6) * sc),
            static_cast<int>(static_cast<float>(pitch) * sc)};
}
// `who` while he is a live member of `leader`'s team, else SIZE_MAX.
static std::size_t on_team(const core::World& w, std::size_t leader,
                           std::size_t who) {
    if (who == SIZE_MAX) return SIZE_MAX;
    const std::vector<std::size_t> team = team_members(w, leader);
    return std::find(team.begin(), team.end(), who) != team.end() ? who
                                                                  : SIZE_MAX;
}
// 0x5B6900 (card mode 1, the lieutenant's card) sets
// +11824 = the roster record's team count (+356, the rows of his team list,
// at most nine) + 1, then lowers it to 0x5B6AE0's value for the card's kind:
// the Crime.xtx row's max manpower (game+0x16F8 + 32 * row + 8). The
// recode reads that column through World::order_crew_range's hi.
void card_crew_cap(BookState& st, const core::World& w) {
    if (st.roster.empty() || st.order_pending < 0) return;
    const std::size_t lead = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    int cap = static_cast<int>(team_members(w, lead).size()) + 1;
    int lo = 1, hi = 4;
    w.order_crew_range(static_cast<core::OrderKind>(st.order_pending), &lo, &hi);
    if (hi < cap) cap = hi;
    st.opt_crew_cap = cap;
}
// The job card's preferred person (0x5B6900) while he is a
// live member of the card leader's team; SIZE_MAX = the leader takes the card.
static std::size_t card_pref(const BookState& st, const core::World& w,
                             std::size_t leader) {
    return on_team(w, leader, st.order_pref);
}
// The booked cards of a tab: its own and its team's (a preferred hood's card).
static bool plan_entry_is_team(const core::World& w, const core::CapturedOrder& c,
                               std::size_t leader) {
    if (c.unit_index1 == static_cast<std::uint32_t>(leader) + 1) return true;
    const auto& all = w.entities().all();
    const std::size_t u = c.unit_index1 > 0 ? c.unit_index1 - 1 : all.size();
    return u < all.size() &&
           all[u].crew_leader_index1 == static_cast<std::uint32_t>(leader) + 1;
}

// ORDER-09 (1.6): the selection of an order for one building: the pressed cell and its footprint
// (0x7564E0). 0x5B9C00 takes it off the page's map when the card is booked (cases 1 / 4 / 5 / 6 / 8 /
// 10 / 14 / 15), so a second crew is not sent to buy, guard or empty the same place.
static std::vector<std::uint8_t> one_building(const core::World& w, int c, int r) {
    std::vector<std::uint8_t> sel;
    const core::CityGrid* g = w.grid();
    if (!g || c < 0 || r < 0 || c >= static_cast<int>(g->fine_width()) || r >= static_cast<int>(g->fine_height()))
        return sel;
    game::footprint_paint(*g, w.economy() ? &w.economy()->state() : nullptr, c, r, true, sel);
    if (!sel.empty()) sel[static_cast<std::size_t>(r) * g->fine_width() + static_cast<std::size_t>(c)] = 1;
    return sel;
}

// (item 5): 0x5671B0, the 0x48F860 walk's compare.
bool same_booked_order(const core::Order& a, const core::Order& b) {
    return a.money == b.money &&                                              // +28
           a.dest_col == b.dest_col && a.dest_row == b.dest_row &&            // +16
           a.dest_sub_x == b.dest_sub_x && a.dest_sub_y == b.dest_sub_y &&    // (0x6090F0)
           a.target_index1 == b.target_index1 && a.target_id == b.target_id &&  // +24
           a.recruit_class == b.recruit_class &&                              // +32 (PT11)
           a.kind == b.kind &&                                                // +12
           a.area.w == b.area.w && a.area.h == b.area.h &&                    // +36
           a.area.bits == b.area.bits;                                        // (0x412280)
}

bool card_order_is_duplicate(const core::World& w, std::size_t gang, std::size_t leader,
                             const core::Order& o) {
    if (!w.planning()) return false;
    for (const core::CapturedOrder& c : w.week_plan(gang).entries)
        if (plan_entry_is_team(w, c, leader) && same_booked_order(c.order, o)) return true;
    return false;
}

// (0x5B3440 case 0xF L675: +12649 = record +32, whatever the byte holds;
// 0x5BB570: class 26 / 27 / 29 captions, any other byte -> no line, and it
// never reads the order's target man). So the class a booked Recruit is for is its
// record's byte when that is 26 / 27 / 29, else 0 = none ("Recruit" / "Select type").
// The PT9 recode-only fallback to the target man's class is retired.
static int booked_recruit_class(const core::Order& o) {
    if (o.recruit_class == 26 || o.recruit_class == 27 || o.recruit_class == 29)
        return o.recruit_class;
    return 0;
}

std::string booked_card_order_line(const core::World& /*w*/, const core::Order& o) {
    if (o.kind == core::OrderKind::Recruit) return recruit_class_caption(booked_recruit_class(o));
    return ui::order_ui_name(o.kind);   // 0x5B3440 L1131 -> 0x5AA9B0
}

std::string booked_card_target_line(const WorldQueries& wq, const core::Order& o) {
    if (o.target_index1 > 0)
        return wq.person_line(static_cast<std::size_t>(o.target_index1) - 1);
    // An area order booked without a picked area (the planners, a scripted
    // plan) carries its destination point as its area (OrderSystem::seed_area,
    // the 0x5B8DC0 record of that one point), so it is selected too.
    if (ui::area_pick_mode(static_cast<int>(o.kind)) != 0)
        return o.area.count() > 0 || o.dest_col != 0xFFFF ? "Territory selected"
               : o.kind == core::OrderKind::Recruit      ? "Select territory / hood"
               : o.kind == core::OrderKind::IntimidatePerson ? "Select territory / person"
                                                         : "Select territory";
    if (o.dest_col != 0xFFFF) return wq.place_label(o.dest_col, o.dest_row);
    return {};
}

// The gang block of the click chain, in its precedence order: the five card
// buttons, the orders-mode
// category tabs / verb slots / job-card chips / issue-cancel tray, the
// ORDERS / REPORTS toggles, the reports column tabs + the prisoners chips.
// ---- the Reports card, the retail "rolodex" (0x46FD00, rec
// +426 of the lawyer table: LawyerLeft1 fr0). Every report but Recruit shows ONE
// record on it, paged by 223 / 224; the notepad and the team rows are hidden
// (0x417FB0). 0x473A70 (ClipB fr244 + fr254 + strip fr229) is Set Up Business's
// type picker, not a report plate, and rows at (102,291) were its rows.
namespace {

// A booked order's area back as a selection. The order holds one cell per building
// (World::reduce_booked_area), so 0x688BA0 (thunk 0x4083D2) paints the whole buildings again: the
// Edit 0x5B3440 (cases 0xF / 0x12 / 0x13), "Only this much" 0x5B9C00 and a report's map 0x6C8EA0.
std::vector<std::uint8_t> selection_of_order(const core::World& w, int kind,
                                             const core::OrderArea& area) {
    const core::CityGrid* g = w.grid();
    if (!g) return {};
    std::vector<std::uint8_t> sel =
        ui::selection_from_area(kind, area, static_cast<int>(g->fine_width()),
                                static_cast<int>(g->fine_height()));
    if (!sel.empty() && ui::area_pick_mode(kind) == 3 && kind != 0x26)
        game::footprint_paint_all(*g, w.economy() ? &w.economy()->state() : nullptr, sel);
    return sel;
}
constexpr ui::B kRepPlate{36, 255, 43, 322};
constexpr ui::B kRepPrev{258, 320, 312, 392};      // 223, LawyerLeft 26/27/44
constexpr ui::B kRepNext{258, 358, 312, 451};      // 224, 24/25/43
constexpr ui::B kRepEdit{52, 325, 63, 405};        // 225, 28/29/30
constexpr ui::B kRepRetry{51, 255, 64, 323};       // 228, 37/38/39
constexpr ui::B kRepClose{229, 323, 282, 405};     // 229, 40/41/42
constexpr ui::B kRepPortrait{54, 258, 65, 325};    // +1236
constexpr ui::B kRepFrame{52, 256, 61, 321};       // +1240, LieutLeft1 fr23
constexpr ui::B kRepRowA[5] = {{64, 272, 84, 339}, {64, 286, 84, 357}, {64, 300, 84, 374},
                               {64, 314, 84, 391}, {64, 328, 84, 409}};
constexpr ui::B kRepRowB[4] = {{121, 272, 148, 337}, {121, 286, 148, 355},
                               {121, 300, 148, 372}, {121, 314, 148, 389}};
// The card over the Prisoners rolodex and the 743 reveal (0x46FD00
// 0x4AF170; records 0x7A81F8 / 0x7ACEE8).
constexpr ui::B kRepTold{45, 169, 56, 217};          // +1102 LawyerLeft1 fr17
constexpr ui::B kRepToldPrev{234, 169, 294, 217};    // +1108, 226, 31/32/33
constexpr ui::B kRepToldNext{234, 214, 294, 274};    // +1122, 227, 34/35/36
constexpr ui::B kRepToldPortrait{48, 179, 58, 217};  // +1246
constexpr ui::B kRepToldName[3] = {{114, 187, 148, 234}, {114, 200, 148, 250},
                                   {114, 213, 148, 266}};   // +1256 ..
constexpr ui::B kRepToldPlace{59, 187, 76, 236};     // +1136
// REPORT-02: the name plate's three lines (+1136 / +1156 / +1176, 173 / 216 wide, colour 101).
constexpr ui::B kRepNameRow[3] = {{59, 187, 76, 236}, {59, 200, 76, 252}, {59, 213, 76, 268}};
// The right-page strips: t+5064+238 (deaths, gang tabs) and +270 (the prisoner's
// actions), both at (324,43) / (410,51), tab-3 offsets, ids 743-746.
constexpr ui::B kRepStrip{324, 43, 410, 51};
constexpr ui::B kRepSwitch{356, 190, 444, 236};   // the switch to the other gangs, under the four
constexpr ui::B kRepStripItem[4] = {{350, 49, 437, 60}, {350, 83, 437, 103},
                                    {350, 117, 437, 146}, {350, 151, 437, 189}};

struct ReportCard {
    int count = 0;
    int idx = 0;
    std::size_t person = SIZE_MAX;   // rows B with a portrait, else rows A
    std::array<std::string, 5> rows;
    int fc = -1, fr = -1;            // the map location
    std::size_t plan_entry = SIZE_MAX;
    std::size_t abduction = SIZE_MAX;
    std::size_t result = SIZE_MAX;   // result_log index (Last Week's Orders)
    bool deserted = false;
    // The Interrogate card, when read (+17989): one person, or one place's name.
    bool told = false;
    std::size_t told_person = SIZE_MAX;
    std::array<std::string, 3> told_rows;
    int told_cursor = 0, told_count = 0;
    // REPORT-02: Last Week's Orders with a list of people or shops (0x43A6D0 != 0): the same plate
    // shows one name's sentence, paged by 226 / 227 (0x4AEF30), and the card's own line stays empty.
    int name_cursor = 0, name_count = 0;
    bool name_cells = false;   // the list is shops (Collect, Intimidate, Extort): list_cells
    std::string name_line;
};

std::string first_last(const WorldQueries& wq, const core::World& w, std::uint32_t idx1) {
    std::string a, b;
    const auto& all = w.entities().all();
    if (idx1 == 0 || idx1 > all.size() || !wq.person_ident(all[idx1 - 1], a, b)) return {};
    return b.empty() ? a : a + " " + b;
}

}  // namespace

// The order sheet 0x6C8710 (this week's orders, last week's, a rival's order you were told of): what stands under
// "Order: ...", by the order's card page (0x5AAB40). An order over an area names no place there: the area is on the map.
void order_sheet_lines(const WorldQueries& wq, const core::World& w, const core::Order& o, std::string& third,
                       std::string& fourth) {
    const std::string who = first_last(wq, w, o.target_index1);
    const std::string cost = "Cost $" + std::to_string(o.money);
    switch (ui::job_page_of(o.kind)) {
        case 1: third = cost; break;
        case 2:
            third = wq.setup_type_name(o.setup_mode, o.bkind);
            fourth = cost;
            break;
        case 5: third = prot_level_caption(o.money); break;
        case 7: case 13: case 25:   // Donate, the two bribes: whom, and how much
            third = !who.empty() || o.dest_col == 0xFFFF ? who : wq.place_label(o.dest_col, o.dest_row);
            fourth = "With $" + std::to_string(o.money);
            break;
        case 11: third = o.recruit_class == 26 || o.recruit_class == 27 || o.recruit_class == 29
                             ? recruit_class_caption(o.recruit_class) : ""; break;
        case 16: case 18: case 20: case 21:
            if (o.dest_col == 0xFFFF) break;
            third = w.razed_name(o.dest_col, o.dest_row);   // a place torn down since keeps its name (0x6689F0)
            if (third.empty()) third = wq.place_label(o.dest_col, o.dest_row);
            break;
        case 14: case 17: case 19: case 22: case 24: third = who; break;
        default: break;
    }
}

namespace {
std::vector<std::size_t> report_deaths(const core::World& w, int gang_tab) {
    // 0x4AD030 walks the type-1 nodes of the event log (OrderSystem::dead_log, the
    // dead and the walk-outs since the last Begin, 0x437D70) through 0x43A8F0's filter for
    // the colour's gang g: the man's faction bits == g, or no faction (15) with his gang link
    // (+0x78 -> +0xF8) == g and alive (the walk-out's deserted_gang). No identity or "known
    // to the human" test; log order; a man may appear twice. Returns the log's node indices.
    // CHOICE: the counts and greys are live, not the book-entry snapshot of 0x4ACDB0 (the log
    // only grows while the week runs).
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    const auto& log = w.orders().dead_log();
    int g = -1;
    for (std::size_t k = 0; k < w.gangs().size(); ++k)
        if (w.gangs()[k].colour_index == gang_tab) g = static_cast<int>(k);
    if (g < 0) return out;
    for (std::size_t n = 0; n < log.size(); ++n) {
        const std::uint32_t i1 = log[n].index1;
        if (i1 == 0 || i1 > all.size()) continue;
        const core::Entity& e = all[i1 - 1];
        if (e.gang == g || (e.gang < 0 && e.alive && e.deserted_gang == g)) out.push_back(n);
    }
    return out;
}

// The type-2 event nodes of one gang's colour (0x4AD0C0's +18056, the strip's tabs).
std::vector<std::size_t> report_seen(const core::World& w, int gang_tab) {
    std::vector<std::size_t> out;
    const auto& log = w.orders().seen_rival_log();
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < log.size(); ++i) {
        const std::uint32_t s1 = log[i].seen_index1;
        if (s1 == 0 || s1 > all.size() || all[s1 - 1].gang < 0) continue;
        // The log holds every player's sightings; his own men's are his report.
        const std::uint32_t l1 = log[i].looker_index1;
        if (w.multiplayer() &&
            (l1 == 0 || l1 > all.size() || all[l1 - 1].gang != w.local_gang())) continue;
        if (w.gangs()[static_cast<std::size_t>(all[s1 - 1].gang)].colour_index == gang_tab)
            out.push_back(i);
    }
    return out;
}

// The man of the gang who takes an order of this kind off the lieutenants' book (0x4AF560: 0x24 the
// accountant, 0x26 / 0x29 the lawyer), index + 1; 0 for a lieutenant's.
std::uint32_t retry_specialist(const core::World& w, std::size_t g, core::OrderKind k) {
    if (g >= w.gangs().size()) return 0;
    if (k == core::OrderKind::Audit) return w.gangs()[g].accountant_index1;
    if (k == core::OrderKind::EmployPolice || k == core::OrderKind::BribeOfficial)
        return w.gangs()[g].attorney_index1;
    return 0;
}

// The retry gate (0x4AF490): not a completed order, a target that still stands (+24,
// +0x24 & 0x38000000), a selected tab, an order the book can issue. Kinds 7, 18, and 19
// with no target need the node's person list (+18004 = 0x403242, set by 0x4ADB50): retail
// marks Retry from the node's stored homes (0x439E30). 0x4AF560
// clears the done bit on the copy, so another retry is possible. ORDER-12 (1.6): a Recruit has no
// Retry (kind 15, L13): ours came back as a search for a hood, whoever had been looked for.
bool retry_allowed(const BookState& st, const core::World& w, const core::OrderResult& r) {
    if (r.code == core::kResultCompleted || r.kind == core::OrderKind::Recruit || st.roster_sel < 0 ||
        static_cast<std::size_t>(st.roster_sel) >= st.roster.size())
        return false;
    const auto& all = w.entities().all();
    if (r.target_index1 != 0 && (r.target_index1 > all.size() || !all[r.target_index1 - 1].alive))
        return false;
    const auto rk = static_cast<std::uint8_t>(r.kind);
    if ((rk == 7 || rk == 18 || (rk == 19 && r.target_index1 == 0)) && r.names_index1.empty() &&
        r.list_cells.empty())
        return false;
    // A save from before v308 did not keep what the card had set: the type of a business and the level
    // of protection can't be guessed.
    if (r.terms.crew == 0 && (r.kind == core::OrderKind::SetUpBusiness || r.kind == core::OrderKind::AdjustProtection))
        return false;
    if (retry_specialist(w, static_cast<std::size_t>(human_gang_idx(w)), r.kind) != 0) return true;
    for (const auto& cat : ui::kVerbCats)
        for (int i = 0; i < cat.count; ++i)
            if (cat.verbs[i].kind == rk) return true;
    return false;
}

// The order a result is about, as the node's copy has it.
core::Order order_of_result(const core::World& w, const core::OrderResult& r) {
    core::Order o;
    o.kind = r.kind;
    o.dest_col = r.dest_col;
    o.dest_row = r.dest_row;
    o.target_index1 = r.target_index1;
    const auto& all = w.entities().all();
    if (r.target_index1 > 0 && r.target_index1 <= all.size()) o.target_id = all[r.target_index1 - 1].id;
    const core::OrderTerms& t = r.terms;
    o.flags = t.flags;
    o.money = t.money;
    o.crew = std::max<std::uint8_t>(1, t.crew);
    o.setup_mode = t.setup_mode;
    o.bkind = t.bkind;
    o.recruit_class = t.recruit_class;
    o.target_place = t.target_place;
    o.target_org = t.target_org;
    o.front_col = t.front_col;
    o.front_row = t.front_row;
    return o;
}
core::Order order_of_sighting(const core::SeenRival& sr) {
    core::Order o;
    o.kind = sr.kind;
    o.dest_col = sr.dest_col;
    o.dest_row = sr.dest_row;
    o.target_index1 = sr.target_index1;
    o.money = sr.money;
    return o;
}

// The order Retry issues: the node's copy with its phase cleared (0x4AF560). A Collect, an Extort and
// an Intimidate over an area take the area anew from the listed men's cells (cases 7 / 0x12 / 0x13);
// a Kill drops its money (case 0x1A).
core::Order retry_copy(const WorldQueries& wq, const core::World& w, const core::OrderResult& r) {
    core::Order o = order_of_result(w, r);
    const core::OrderTerms& t = r.terms;
    if (t.crew == 0) {   // a save from before v308: the price of today
        if (o.kind == core::OrderKind::BuyPremises) o.money = wq.buy_quote_at(o.dest_col, o.dest_row);
        if (o.kind == core::OrderKind::DeliverMoney) o.money = wq.donate_quote_at(o.dest_col, o.dest_row);
        if (o.kind == core::OrderKind::BribePerson && o.target_index1 != 0)
            o.money = wq.bribe_quote_for(o.target_index1 - 1);
    }
    if (o.kind == core::OrderKind::KillPerson) o.money = 0;
    if (o.kind == core::OrderKind::Patrol || o.kind == core::OrderKind::GuardPosition) o.patrol_radius = 6;
    o.area = r.area;
    const core::CityGrid* g = w.grid();
    if (g && !r.list_cells.empty()) {
        if (o.kind == core::OrderKind::CollectProtection) {
            o.area.resize(static_cast<std::uint16_t>(g->width()), static_cast<std::uint16_t>(g->height()));
            for (const auto& [lc, lr] : r.list_cells) o.area.set(lc / 5, lr / 5);
        }
        if ((o.kind == core::OrderKind::ExtortBusiness || o.kind == core::OrderKind::IntimidatePerson) &&
            r.target_index1 == 0) {
            o.area.resize(static_cast<std::uint16_t>(g->fine_width()), static_cast<std::uint16_t>(g->fine_height()));
            for (const auto& [lc, lr] : r.list_cells) o.area.set(lc, lr);
        }
    }
    return o;
}

std::vector<std::size_t> report_prisoners(const core::World& w) {
    std::vector<std::size_t> out;
    const int h = human_gang_idx(w);
    const auto& all = w.entities().all();
    const auto& abs = w.orders().abductions();
    for (std::size_t i = 0; i < abs.size(); ++i) {
        const auto& ab = abs[i];
        if (ab.captor_index1 == 0 || ab.captor_index1 > all.size()) continue;
        if (h < 0 || all[ab.captor_index1 - 1].gang != h) continue;
        if (ab.captive_index1 == 0 || ab.captive_index1 > all.size()) continue;
        out.push_back(i);
    }
    return out;
}

// 0x4AE3A0: all four up; a record that has talked greys Assault, an open card
// greys Interrogate, a closed record greys the lot.
std::array<bool, 4> prisoner_buttons(const core::Abduction& ab) {
    std::array<bool, 4> on{true, true, true, true};
    if (ab.talked) on[1] = false;
    if (ab.read) on[0] = false;
    if (ab.status != 0) on.fill(false);
    return on;
}

ReportCard report_card(const BookContext& bx) {
    const BookState& st = bx.st;
    const core::World& w = bx.app.world;
    const WorldQueries& wq = bx.wq;
    ReportCard c;
    const int h = human_gang_idx(w);
    if (h < 0) return c;
    const auto clamp_idx = [&] {
        c.idx = std::clamp(st.report_idx, 0, std::max(0, c.count - 1));
    };
    const auto person_rows = [&](std::size_t i, const char* status) {
        std::string first, nick, sur;
        c.person = i;
        const core::Entity& e = w.entities().all()[i];
        wq.person_triple(e, first, nick, sur);
        c.rows[0] = first;
        if (!nick.empty()) c.rows[1] = "\"" + nick + "\"";
        c.rows[2] = sur;
        c.rows[3] = status;
        if (e.on_map()) {
            c.fc = e.fine_col;
            c.fr = e.fine_row;
        }
    };
    if (st.report_tab == 0) {    // 0x4AD920 / 0x6C8710
        if (!w.planning()) return c;
        const auto& es = w.week_plan(static_cast<std::size_t>(h)).entries;
        c.count = static_cast<int>(es.size());
        clamp_idx();
        if (c.count == 0) return c;
        // GU12: an accountant card shows his first order (this_week_card_entry).
        const core::CapturedOrder& ce = es[this_week_card_entry(
            w, static_cast<std::size_t>(h), static_cast<std::size_t>(c.idx))];
        c.plan_entry = static_cast<std::size_t>(c.idx);
        c.rows[0] = first_last(wq, w, ce.unit_index1);
        c.rows[1] = std::string("Order: ") + ui::order_ui_name(ce.order.kind);
        order_sheet_lines(wq, w, ce.order, c.rows[2], c.rows[3]);
        if (ce.order.dest_col != 0xFFFF) {
            c.fc = ce.order.dest_col;
            c.fr = ce.order.dest_row;
        }
    } else if (st.report_tab == 1) {   // 0x4ACFF0 / 0x4ADB50
        std::vector<std::size_t> rs;
        const auto& rlog = w.orders().result_log();
        for (std::size_t i = 0; i < rlog.size(); ++i)
            if (rlog[i].gang == h) rs.push_back(i);
        c.count = static_cast<int>(rs.size());
        clamp_idx();
        if (c.count == 0) return c;
        c.result = rs[static_cast<std::size_t>(c.idx)];
        const core::OrderResult& r = rlog[c.result];
        c.rows[0] = first_last(wq, w, r.reporter_index1);
        c.rows[1] = std::string("Order: ") + ui::order_ui_name(r.kind);
        order_sheet_lines(wq, w, order_of_result(w, r), c.rows[2], c.rows[3]);
        // The node's order copy centres an area order on its area.
        if (const core::CityGrid* g1 = w.grid()) {
            const auto fcell = core::order_result_focus(r, static_cast<int>(g1->fine_width()));
            c.fc = fcell.first;
            c.fr = fcell.second;
        } else if (r.dest_col != 0xFFFF) {
            c.fc = r.dest_col;
            c.fr = r.dest_row;
        }
        const auto name1 = [&](std::uint32_t i1) { return first_last(wq, w, i1); };
        // 0x4D2060: a listed keeper is named off his shop (0x439B30's
        // vt+0x70 / vt+0x74 on the person; the recode's keeper is the cell's civilian owner);
        // no keeper there any more reads as a person gone ("A DEAD MAN").
        const auto keeper1 = [&](std::uint16_t lc, std::uint16_t lr) -> std::string {
            const core::CityGrid* g = w.grid();
            const core::Cell* kc = g ? g->at(lc, lr) : nullptr;
            if (!kc || !kc->occupied) return {};
            const core::World::OwnerInfo oi = w.owner_at(lc, lr);
            return oi.kind == core::World::OwnerInfo::Kind::Civilian ? oi.name : std::string();
        };
        // REPORT-02: 0x4ADB50: +18004 = the listed names (0x43A6D0). None: the sentence is
        // the card's fifth line. Some: the plate above has it for the name under the cursor +18000.
        c.name_cells = !r.list_cells.empty() &&
                       (r.names_index1.empty() || r.kind == core::OrderKind::ExtortBusiness);
        c.name_count = static_cast<int>(c.name_cells ? r.list_cells.size() : r.names_index1.size());
        c.name_cursor = std::clamp(st.report_name, 0, std::max(0, c.name_count - 1));
        std::string line = core::format_order_result(r, bx.app.assets.last_week_report, name1,
                                                     static_cast<std::size_t>(c.name_cursor), keeper1);
        (c.name_count > 0 ? c.name_line : c.rows[4]) = std::move(line);
    } else if (st.report_tab == 2) {   // 0x4AD030 / 0x4ADD10
        const auto d = report_deaths(w, st.report_gang);
        c.count = static_cast<int>(d.size());
        clamp_idx();
        if (c.count) {
            const core::DeadLogNode& node =
                w.orders().dead_log()[d[static_cast<std::size_t>(c.idx)]];
            const std::size_t di = node.index1 - 1;
            c.deserted = w.entities().all()[di].alive;   // 0x4ADD10 L45: alive at display
            person_rows(di, c.deserted ? "(DESERTED)" : "(DEAD)");   // 0x4ADD10
            // the pin is the node's own cell (none when -1), not his cell now.
            c.fc = c.fr = -1;
            if (node.col >= 0 && node.row >= 0 && (node.hidden & (1u << h)) == 0) {
                c.fc = node.col;
                c.fr = node.row;
            }
        }
    } else if (st.report_tab == 3) {   // 0x4AD0C0 / 0x4ADFD0
        // Who was seen, and where (0x4386E0 from the street look: {looker id, the
        // seen person's cell, his id}; 0x4ADFD0's no-order arm). A sighting with an order
        // copy (0x4C9A60 case 20) takes the other arm: his names and portrait on the
        // upper card (+1256.., +18048) and the order sheet on the rolodex (0x6C8710).
        const auto seen = report_seen(w, st.report_gang);
        c.count = static_cast<int>(seen.size());
        clamp_idx();
        if (c.count) {
            const core::SeenRival& sr =
                w.orders().seen_rival_log()[seen[static_cast<std::size_t>(c.idx)]];
            if (sr.has_order) {
                std::string first, nick, sur;
                wq.person_triple(w.entities().all()[sr.seen_index1 - 1], first, nick, sur);
                c.told = true;
                c.told_person = sr.seen_index1 - 1;
                c.told_rows[0] = first;
                if (!nick.empty()) c.told_rows[1] = "\"" + nick + "\"";
                c.told_rows[2] = sur;
                c.told_count = 1;
                c.rows[0] = first_last(wq, w, sr.seen_index1);
                c.rows[1] = std::string("Order: ") + ui::order_ui_name(sr.kind);
                order_sheet_lines(wq, w, order_of_sighting(sr), c.rows[2], c.rows[3]);
                c.fc = sr.dest_col != 0xFFFF ? sr.dest_col : sr.col;
                c.fr = sr.dest_col != 0xFFFF ? sr.dest_row : sr.row;
            } else {
                person_rows(sr.seen_index1 - 1, "");
                c.fc = sr.col;
                c.fr = sr.row;
            }
        }
    } else if (st.report_tab == 4) {   // 0x4AD150 / 0x4AE3A0
        const auto pr = report_prisoners(w);
        c.count = static_cast<int>(pr.size());
        clamp_idx();
        if (c.count) {
            const std::size_t ai = pr[static_cast<std::size_t>(c.idx)];
            const auto& ab = w.orders().abductions()[ai];
            c.abduction = ai;
            person_rows(ab.captive_index1 - 1,
                        ab.status == 2 ? "(Killed)" : ab.status == 1 ? "(Released)" : "");
            // 743's card (0x4AFAD0, 0x4AF170): persons, then cells.
            // CHOICE (retail UB, OpenGOC GU10, OB-22): a prisoner who
            // talked but told nothing has an empty list; 0x4AE3A0 tests only the list pointer and calls 0x4AF170 on every redraw,
            // which reads entry 0 past the empty array. The recode shows no second card then
            // (told_count 0 leaves c.told false).
            if (ab.read) {
                const int np = static_cast<int>(ab.told_persons.size());
                c.told_count = np + static_cast<int>(ab.told_cells.size());
                if (c.told_count > 0) {
                    c.told = true;
                    c.told_cursor = std::clamp(ab.read_cursor, 0, c.told_count - 1);
                    if (c.told_cursor < np) {
                        const std::uint32_t t1 = ab.told_persons[static_cast<std::size_t>(c.told_cursor)];
                        c.told_person = t1 - 1;
                        std::string first, nick, sur;
                        wq.person_triple(w.entities().all()[c.told_person], first, nick, sur);
                        c.told_rows[0] = first;
                        if (!nick.empty()) c.told_rows[1] = "\"" + nick + "\"";
                        c.told_rows[2] = sur;
                    } else {
                        const auto& cell = ab.told_cells[static_cast<std::size_t>(c.told_cursor - np)];
                        c.told_rows[0] = wq.place_label(cell.first, cell.second);
                        c.fc = cell.first;
                        c.fr = cell.second;
                    }
                }
            }
        }
    }
    return c;
}
}  // namespace

// GU12: 0x4AD920 builds the card for group +17984 / cursor +17980. Groups 0-7 (the
// lieutenants) walk their list by the cursor; group 9 (the lawyer) takes 0x407FF9(cursor);
// group 8 (the accountant) takes orderlist_Begin 0x5691E0 on [+14108]+0x88 (@0x4ADA4C-@0x4ADA5D;
// 0x5691E0 `*out = this[1]`), the head of his list, whatever the cursor.
std::size_t this_week_card_entry(const core::World& w, std::size_t gang, std::size_t idx) {
    const auto& es = w.week_plan(gang).entries;
    if (idx >= es.size() || gang >= w.gangs().size()) return idx;
    const std::uint32_t acc1 = w.gangs()[gang].accountant_index1;
    if (acc1 == 0 || es[idx].unit_index1 != acc1) return idx;
    for (std::size_t k = 0; k < es.size(); ++k)
        if (es[k].unit_index1 == acc1) return k;
    return idx;
}

std::vector<std::size_t> deaths_report_nodes(const core::World& w, int gang_tab) {
    return report_deaths(w, gang_tab);   // (pin seam)
}

// The map part of the reports, once per card change: the card's place is marked in the map's selection plane and the
// map goes there (0x5B79B0, thunk 0x405DDF: the middle of the marked cells, vt+0x74 of the map that is up). The order
// sheet 0x6C8710 marks the area of an area order (0x6C8EA0), the building a person target stands in (0x6C90B0) or the
// order's own building; 0x4ADD10 marks the place of a death, 0x4ADFD0 of a sighting, 0x4AF170 what a prisoner told, and
// 0x4AEF30 the home of the name on Last Week's plate. The marks go with the tab, and while the job card is open.
static std::vector<std::uint8_t> cell_mark(const core::World& w, int col, int row) {
    const core::CityGrid* g = w.grid();
    std::vector<std::uint8_t> hl;
    if (!g || col < 0 || row < 0) return hl;
    const int fw = static_cast<int>(g->fine_width()), fh = static_cast<int>(g->fine_height());
    if (col >= fw || row >= fh) return hl;
    // 0x411E80 sets the cell and 0x5B0FA0 the whole building on it (vt+0x70, types 1..10).
    hl.assign(static_cast<std::size_t>(fw) * fh, 0);
    hl[static_cast<std::size_t>(row) * fw + col] = 1;
    game::footprint_paint_all(*g, w.economy() ? &w.economy()->state() : nullptr, hl);
    return hl;
}

static std::vector<std::uint8_t> order_sheet_mark(const core::World& w, const core::Order& o, const core::OrderArea* area) {
    const auto& all = w.entities().all();
    const auto person = [&]() -> std::vector<std::uint8_t> {
        const core::Entity& e = all[o.target_index1 - 1];
        const core::Cell* c = w.grid() ? w.grid()->at(e.fine_col, e.fine_row) : nullptr;
        if (!e.on_map() || !c) return {};
        if (c->master_col != 0xFFFF && c->master_row != 0xFFFF) c = w.grid()->at(c->master_col, c->master_row);
        const int me = human_gang_idx(w);
        if (c && c->type == 2 && (me < 0 || !c->known_to(me))) return {};   // 0x6C90B0: an illegal place he does not know
        return cell_mark(w, e.fine_col, e.fine_row);
    };
    const bool named = o.target_index1 > 0 && o.target_index1 <= all.size();
    switch (ui::job_page_of(o.kind)) {
        case 0: case 6: case 11: case 27: case 28: case 29: case 30: return {};
        case 7: case 13: case 25: case 17: case 19: case 22: case 24:
            if (named) return person();
            break;
        case 14:
            if (named) return person();
            [[fallthrough]];
        case 4: case 5: case 9: case 10: case 15: case 23: case 26: {
            std::vector<std::uint8_t> hl;
            if (area) hl = selection_of_order(w, static_cast<int>(o.kind), *area);
            if (!hl.empty()) return hl;
            break;   // booked without an area: the one place it carries
        }
        default: break;
    }
    return o.dest_col == 0xFFFF ? std::vector<std::uint8_t>{} : cell_mark(w, o.dest_col, o.dest_row);
}

static std::vector<std::uint8_t> report_mark(const BookContext& bx, const ReportCard& rc) {
    const core::World& w = bx.app.world;
    const auto& all = w.entities().all();
    const int tab = bx.st.report_tab, hg = human_gang_idx(w);
    if (rc.result != SIZE_MAX) {
        const core::OrderResult& r = w.orders().result_log()[rc.result];
        const auto n = static_cast<std::size_t>(rc.name_cursor);
        if (rc.name_cells && n < r.list_cells.size()) return cell_mark(w, r.list_cells[n].first, r.list_cells[n].second);
        if (!rc.name_cells && n < r.names_index1.size() && r.names_index1[n] > 0 && r.names_index1[n] <= all.size() &&
            all[r.names_index1[n] - 1].home_col != 0xFFFF)
            return cell_mark(w, all[r.names_index1[n] - 1].home_col, all[r.names_index1[n] - 1].home_row);
        return order_sheet_mark(w, order_of_result(w, r), &r.area);
    }
    if (rc.plan_entry != SIZE_MAX && hg >= 0) {
        const auto g = static_cast<std::size_t>(hg);
        const core::Order& o = w.week_plan(g).entries[this_week_card_entry(w, g, rc.plan_entry)].order;
        return order_sheet_mark(w, o, &o.area);
    }
    if (rc.count == 0) return {};
    if (tab == 3) {
        const auto seen = report_seen(w, bx.st.report_gang);
        const core::SeenRival& sr = w.orders().seen_rival_log()[seen[static_cast<std::size_t>(rc.idx)]];
        return sr.has_order ? order_sheet_mark(w, order_of_sighting(sr), nullptr) : cell_mark(w, sr.col, sr.row);
    }
    if (tab == 2) {
        auto mark = cell_mark(w, rc.fc, rc.fr);
        // Retain the exact log position inside a highlighted building.
        // A walk-out has a place too, but no grave.
        if (!rc.deserted && !mark.empty())
            mark[static_cast<std::size_t>(rc.fr) * w.grid()->fine_width() + rc.fc] = 2;
        return mark;
    }
    if (tab == 4 && rc.told && rc.told_person == SIZE_MAX) return cell_mark(w, rc.fc, rc.fr);
    return {};
}

void report_map_sync(const BookContext& bx) {
    BookState& st = bx.st;
    const core::World& w = bx.app.world;
    const bool want = st.report_tab >= 0 && st.report_tab <= 4 && !st.book_open && !st.roster.empty();
    if (!want) {
        if (st.rep_map_key != -1) {
            st.rep_map_key = -1;
            st.rep_hl.clear();
            st.map_dirty = true;
        }
        return;
    }
    const ReportCard rc = report_card(bx);
    std::vector<std::uint8_t> hl = report_mark(bx, rc);
    int key = -2;
    if (rc.count > 0) {   // a new card, name or booking builds the plane again
        std::uint64_t h = 1469598103934665603ull;
        const auto mix = [&h](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
        for (const std::uint64_t v : {static_cast<std::uint64_t>(st.report_tab), static_cast<std::uint64_t>(rc.idx),
                                      static_cast<std::uint64_t>(st.report_gang), std::uint64_t{rc.result},
                                      std::uint64_t{rc.plan_entry}, static_cast<std::uint64_t>(rc.name_cursor),
                                      static_cast<std::uint64_t>(rc.told_cursor)})
            mix(v);
        for (std::size_t i = 0; i < hl.size(); ++i)
            if (hl[i]) { mix(i); mix(hl[i]); }
        key = static_cast<int>(h & 0x3FFFFFFF);
    }
    if (key == st.rep_map_key) return;
    st.rep_map_key = key;
    st.rep_hl = std::move(hl);
    st.map_dirty = true;
    if (st.rep_hl.empty() || !w.grid()) return;
    const std::size_t fw = w.grid()->fine_width();
    std::int64_t n = 0, sc = 0, sr = 0;
    for (std::size_t i = 0; i < st.rep_hl.size(); ++i)
        if (st.rep_hl[i]) { ++n; sc += static_cast<std::int64_t>(i % fw); sr += static_cast<std::int64_t>(i / fw); }
    if (n == 0) return;
    const int mc = static_cast<int>(sc / n), mr = static_cast<int>(sr / n);
    const bool roofs = st.map_zoom >= ui::kBookMapRoofLevel;   // 96 * cell there, 480 * block on the plan
    st.map_cx = static_cast<float>(roofs ? 96 * mc : 480 * (mc / 5));
    st.map_cy = static_cast<float>(roofs ? 96 * mr : 480 * (mr / 5));
    if (st.map_cx == 0.0f && st.map_cy == 0.0f) st.map_cx = 1.0f;   // 0, 0 means "not placed yet"
}

// 0x5FD8A0: a report with nothing to show greys its tab (+15045..+15049 := 2).
// (player report on 1.5): the Recruit tab too - +15049 := 2 while the hire list is empty
// (+13836, the count 0x602230 reads off the +0x27C list), and again when the last man on it
// is gone with page 6 up (0x602230). A state-2 tab takes no press (0x40569B). It was
// always live here, and a press with nobody listed hid the team's names.
bool gang_report_enabled(const BookContext& bx, const Inbox* /*inbox*/, int tab) {
    const core::World& w = bx.app.world;
    if (tab == 5) {
        for (int t = 0; t < 3; ++t)
            if (!personnel_rows(bx.st, w, t).empty()) return true;
        return false;
    }
    const int h = human_gang_idx(w);
    if (h < 0) return false;
    if (tab == 0) return w.planning() && !w.week_plan(static_cast<std::size_t>(h)).entries.empty();
    if (tab == 1) {
        for (const core::OrderResult& r : w.orders().result_log())
            if (r.gang == h) return true;
        return false;
    }
    if (tab == 2) {
        for (int k = 0; k < w.gang_slots(); ++k)
            if (!report_deaths(w, k).empty()) return true;
        return false;
    }
    if (tab == 3) {
        for (int k = 0; k < w.gang_slots(); ++k)
            if (!report_seen(w, k).empty()) return true;
        return false;
    }
    return !report_prisoners(w).empty();
}

// BOOK-01: a booked card of the selected leader's team is on show in the Orders column
// (0x4735E0's +11828 == 0 variant; the browse buttons 47 / 48 / 56 stand under the same test).
bool GangPage::booked_card_up() const {
    const BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!clip.book_open || clip.order_pending >= 0 || clip.roster.empty() || !world.planning())
        return false;
    const int hg = human_gang_idx(world);
    if (hg < 0) return false;
    const std::size_t lead = clip.roster[static_cast<std::size_t>(std::clamp(
        clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
    const auto& entries = world.week_plan(static_cast<std::size_t>(hg)).entries;
    return std::any_of(entries.begin(), entries.end(), [&](const core::CapturedOrder& c) {
        return plan_entry_is_team(world, c, lead);
    });
}

// The hood whose sheet is up (0x46FD00), SIZE_MAX = none.
// The sheet shows a picked member of the SELECTED leader's team while the
// notepad's team rows do (no skill sheet, no report card, the orders book
// closed). The layout's five buttons and the right-click pay step both ask
// here, so a button exists exactly where it is drawn.
std::size_t GangPage::hood_sheet() const {
    const BookState& clip = bx_.st;
    if (clip.team_sel == SIZE_MAX || clip.book_open || clip.show_skills ||
        clip.report_tab >= 0 || clip.roster.empty())
        return SIZE_MAX;
    const std::size_t lead = clip.roster[static_cast<std::size_t>(std::clamp(
        clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
    const std::vector<std::size_t> team = team_members(bx_.app.world, lead);
    return std::find(team.begin(), team.end(), clip.team_sel) != team.end()
               ? clip.team_sel
               : SIZE_MAX;
}

bool GangPage::promote_full() const {
    const core::World& w = bx_.app.world;
    const int hg = human_gang_idx(w);
    return hg >= 0 && ui::lieutenant_count(w.entities().all(), hg) >= 8;
}

// ---- the gang card's team-name line ----------
// 0x687170 builds the text-entry control (0x62A1D0 over record gang+132: 640
// (62,46) width 169, count 17; 800 (95,50) width 195, count 19) while the card
// shows a lieutenant and fills it from his +352 ("No name" when unset); 0x687030
// reads up to 50 characters back into +352 on the roster-tab select 0x5EE200, the
// page leave 0x414BA0 and every roster apply (thunk 0x4081FC callers).
std::size_t team_line_max(bool hi_rung) { return hi_rung ? 19u : 17u; }

std::size_t team_line_subject(const BookState& st, const core::World& w) {
    if (!st.open || st.left_mode != BookLeft::Gang || st.roster.empty()) return SIZE_MAX;
    const std::size_t ei = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    const auto& all = w.entities().all();
    if (ei >= all.size() || !all[ei].alive || all[ei].raw_tag != 28 || all[ei].type_index != 31)
        return SIZE_MAX;   // B: a class-31 lieutenant (a class-28 head has no tab)
    return ei;
}

void team_line_sync(const BookContext& bx, bool hi_rung) {
    BookState& st = bx.st;
    const std::size_t cur = team_line_subject(st, bx.app.world);
    if (cur == st.team_ent) return;
    if (st.team_ent != SIZE_MAX)   // 0x687030: the line held goes back to +352
        (void)bx.app.cmd.set_team_name(
            {static_cast<std::uint32_t>(st.team_ent), st.team_text});
    st.team_ent = cur;
    st.team_focus = false;
    st.team_text.clear();
    std::string fill;
    if (cur != SIZE_MAX) {   // 0x687170: "No name" when +352 is unset
        const std::string& nm = bx.app.world.entities().all()[cur].team_name;
        fill = nm.empty() ? std::string("No name") : nm;
    }
    // U15: 0x5FB5F0 (the set text) leaves the caret at the text's end. U17
    // It copies at most the capacity +288 (strncpy, length :=
    // capacity), so a longer name is cut here and the cut line is what 0x687030
    // commits back.
    edit_set(st.team_text, st.team_caret, team_line_max(hi_rung), fill);
}

// U15: a key read by 0x5FAAF0: +312 = now + 500, +316 = 1.
static void team_blink_restart(BookState& st) {
    st.team_blink_ms = st.clock_ms + 500;
    st.team_caret_on = true;
}

// ---- (U11.3): the card Pay button's money clip ----
// 'j' (106) toggles it (0x5E5E70: open -> 0x416A70(1); shut -> the other editors
// close, 0x417E40(1) opens it with +16696 := the man's wage +0x7E). 160 / 161
// step +16696 by one, clamped 0..999 (0x5E6C20; retail repeats while
// held, +9800 - the recode steps once per press, as the hire page's arrows).
// 0x416A70(1) shuts it and commits through 0x67FC90 (0x40355D: the wage).
std::size_t pay_clip_subject(const BookState& st, const core::World& w) {
    if (!st.open || st.left_mode != BookLeft::Gang || st.roster.empty() || st.saveload ||
        st.news)
        return SIZE_MAX;
    const std::size_t ei = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    const auto& all = w.entities().all();
    if (ei >= all.size() || !all[ei].alive) return SIZE_MAX;
    return ei;
}

std::size_t hood_port_person(const BookState& st, const core::World& w) {
    if (w.fix_original_bugs() && st.team_sel == SIZE_MAX) return SIZE_MAX;
    if (st.left_mode != BookLeft::Gang || st.roster.empty() || st.show_skills ||
        st.order_pending >= 0)
        return SIZE_MAX;
    const std::size_t slot = static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1));
    if (slot >= st.team_row.size()) return SIZE_MAX;
    const std::vector<std::size_t> team = team_members(w, st.roster[slot]);
    const int row = st.team_row[slot];
    return row >= 0 && static_cast<std::size_t>(row) < team.size()
               ? team[static_cast<std::size_t>(row)]
               : SIZE_MAX;
}

std::size_t hood_clip_subject(const BookState& st, const core::World& w) {
    if (pay_clip_subject(st, w) == SIZE_MAX) return SIZE_MAX;
    if (st.team_sel == SIZE_MAX || st.book_open || st.show_skills || st.report_tab >= 0)
        return SIZE_MAX;
    const std::size_t lead = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    return on_team(w, lead, st.team_sel);
}

// 0x416A70(1) -> 0x67FC90 (the card clip) and 0x416B20(1) -> 0x67FE60 (the hood
// clip) commit the same way: SP 0x40355D(+16696) on the man, then the "$%i" line.
void pay_clip_close(const BookContext& bx) {
    BookState& st = bx.st;
    if (st.pay_clip_ent == SIZE_MAX) return;
    const std::size_t ent = st.pay_clip_ent;
    st.pay_clip_ent = SIZE_MAX;
    st.pay_clip_hood = false;
    st.pay_clip_spec = 0;
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size() || !all[ent].alive) return;
    const CmdResult pr = bx.app.cmd.set_pay(
        {static_cast<std::uint32_t>(ent), std::clamp(st.pay_clip_value, 0, 999)});
    if (pr.ok) {
        char ws[40];
        std::snprintf(ws, sizeof(ws), "Pay set to $%u/wk.", static_cast<unsigned>(pr.amount));
        st.order_status = ws;
    }
}

// The open of either clip (0x417E40(1) / 0x417EB0(1)): the man, his wage staged.
static void pay_clip_open(const BookContext& bx, std::size_t ent, bool hood) {
    BookState& st = bx.st;
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size()) return;
    st.pay_clip_ent = ent;
    st.pay_clip_hood = hood;
    st.pay_clip_spec = 0;
    // The clip starts from the wage the card shows, +0x7E. (lane PAY1): a man paid
    // $0 shows $0 and starts at 0 (the authored members carry their wage;
    // the $40 placeholder was the recode's).
    st.pay_clip_value = std::clamp(all[ent].paid_wage(), 0, 999);
}

void pay_clip_toggle(const BookContext& bx, std::size_t ent) {
    BookState& st = bx.st;
    const bool own = st.pay_clip_ent != SIZE_MAX && !st.pay_clip_hood && st.pay_clip_spec == 0;
    pay_clip_close(bx);   // its own clip (0x416A70(1)) or the hood clip (0x416B20(1))
    if (own) return;
    hp_clip_close(bx);    // U13: 0x4020C2 = 0x416BF0, the HOODS page's clip
    pay_clip_open(bx, ent, false);
}

void hood_clip_toggle(const BookContext& bx, std::size_t ent) {
    BookState& st = bx.st;
    const bool own = st.pay_clip_ent != SIZE_MAX && st.pay_clip_hood && st.pay_clip_spec == 0;
    pay_clip_close(bx);   // its own clip (0x416B20(1)) or the card clip (0x416A70(1))
    if (own) return;
    hp_clip_close(bx);    // 0x4020C2 = 0x416BF0
    pay_clip_open(bx, ent, true);
}

void spin_press(const BookContext& bx, int id, bool hp_clip) {
    BookState& st = bx.st;
    st.spin_id = id;
    st.spin_hp = hp_clip;
    st.spin_hot = false;
    st.spin_t0 = st.clock_ms;
}

void book_spin_tick(const BookContext& bx, bool lmb_down) {
    BookState& st = bx.st;
    if (st.spin_id == 0) return;
    if (!lmb_down) {   // LMB up: both latches cleared
        st.spin_id = 0;
        st.spin_hot = false;
        return;
    }
    if (!st.spin_hot) {
        if (st.clock_ms - st.spin_t0 < 300u) return;   // GetTickCount() < deadline: flag 0
        st.spin_hot = true;
    }
    const int id = st.spin_id;
    const bool up = id == kPayClipUpId || id == kHoodClipUpId || id == 158;
    // Each family keeps its own gate (0x5E6C20, 0x5E7990,
    // 0x5E8BA0, 0x5E9640): the clip that laid the widget out is
    // still open, else the hold ends.
    int* val = nullptr;
    if (st.spin_hp) {
        if (st.hp_clip && st.right_mode == BookRight::Hoods) val = &st.hp_clip_val;
    } else if (st.pay_clip_ent != SIZE_MAX) {
        const bool spec = id == 158 || id == 159;
        const bool hood = id == kHoodClipUpId || id == kHoodClipDownId;
        if ((st.pay_clip_spec != 0) == spec && (st.pay_clip_spec != 0 || st.pay_clip_hood == hood))
            val = &st.pay_clip_value;
    }
    if (!val) {
        st.spin_id = 0;
        return;
    }
    if (up) *val = std::min(999, *val + 1);
    else *val = std::max(0, *val - 1);
}

void pay_clip_sync(const BookContext& bx) {
    BookState& st = bx.st;
    if (st.pay_clip_ent == SIZE_MAX) return;
    const std::size_t subject =
        st.pay_clip_spec != 0 ? spec_clip_subject(st, bx.app.world, st.pay_clip_spec)
        : st.pay_clip_hood    ? hood_clip_subject(st, bx.app.world)
                              : pay_clip_subject(st, bx.app.world);
    if (subject != st.pay_clip_ent || bx.confirm.active) pay_clip_close(bx);
}

// ---- FU1: the specialists' card clips (the accountant's and the lawyer's 'j') ----
std::size_t spec_clip_subject(const BookState& st, const core::World& w, int spec) {
    if (!st.open || st.saveload || st.news || (spec != 1 && spec != 2)) return SIZE_MAX;
    if (st.left_mode != (spec == 1 ? BookLeft::Accountant : BookLeft::Lawyer))
        return SIZE_MAX;
    const int h = human_gang_idx(w);
    if (h < 0) return SIZE_MAX;
    const core::GangDef& gd = w.gangs()[static_cast<std::size_t>(h)];
    const std::uint32_t i1 = spec == 1 ? gd.accountant_index1 : gd.attorney_index1;
    const auto& all = w.entities().all();
    if (i1 == 0 || i1 > all.size() || !all[i1 - 1].alive) return SIZE_MAX;
    return i1 - 1;
}

void spec_clip_toggle(const BookContext& bx, int spec) {
    BookState& st = bx.st;
    const bool own = st.pay_clip_ent != SIZE_MAX && st.pay_clip_spec == spec;
    pay_clip_close(bx);   // +5206 == 1: the shut, committing the staged wage
    if (own) return;
    const std::size_t ent = spec_clip_subject(st, bx.app.world, spec);
    if (ent == SIZE_MAX) return;
    pay_clip_open(bx, ent, false);   // +16696 := his +0x7E
    st.pay_clip_spec = spec;
}

// The two specialists' records (dumped from the image: the accountant's +5100 =
// 0x7A92C0 / 0x7ADFB0 and the lawyer's +5108 = 0x7A8770 / 0x7AD460) hold the card
// clip's berths (U11.3: the plate fr97, the spinners LieutLeft 31/32 and 33/34 with ids
// 158 / 159, the LieutLeft1 digits box, the LawyerRight1 treasury plate and digits);
// the lawyer's 800 treasury box is 105x23 (the others 105x28). Their third (disabled)
// frames repeat the first (31 / 33), and nothing sets their states to 2.
void spec_clip_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl) {
    const BookState& st = bx.st;
    if (st.pay_clip_ent == SIZE_MAX || st.pay_clip_spec == 0) return;
    const AppAssets& pa = bx.app.assets;
    wl.add(158, ll_rect(pa, ps, kClipUp, clip_btn_fr(ps, true, 0)), [&bx] {
        BookState& c = bx.st;
        if (c.pay_clip_value < 999) ++c.pay_clip_value;
        spin_press(bx, 158, false);   // Silent, repeats while held
    });
    wl.add(159, ll_rect(pa, ps, kClipDown, clip_btn_fr(ps, false, 0)), [&bx] {
        BookState& c = bx.st;
        if (c.pay_clip_value > 0) --c.pay_clip_value;
        spin_press(bx, 159, false);
    });
}

void spec_clip_draw(const BookContext& bx, const BookPaint& p, float /*mx*/, float /*my*/) {
    const BookState& st = bx.st;
    const core::World& world = bx.app.world;
    const int hgi = human_gang_idx(world);
    if (st.pay_clip_ent == SIZE_MAX || st.pay_clip_spec == 0 || hgi < 0) return;
    const AppAssets& a = bx.app.assets;
    const PageSpace& ps = p.ps;
    p.put_hotB(a.mg_ll, 97, kClipPlate);
    // The pressed face is the latched id's (0x5E8BA0), release ends it.
    const auto spin = [&](const ui::B& b, bool up) {
        const int s = st.lmb && !st.spin_hp && st.spin_id == (up ? 158 : 159) ? 1 : 0;
        p.put_hotB(a.mg_ll, clip_btn_fr(ps, up, s), b);
    };
    spin(kClipUp, true);
    spin(kClipDown, false);
    if (const auto& d = p.bk(a.mg_ll1))
        draw_digits(p.out, *d, 5, ps.BX(kClipWageBox), ps.BY(kClipWageBox),
                    ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(84),
                    ps.hi ? static_cast<int>(23.0f * ps.s) : ps.W(19), st.pay_clip_value,
                    true, ps.s);
    p.put_hotB(a.mg_lwr1, 0, kClipCashPlate);
    const float cash_h8 = st.pay_clip_spec == 2 ? 23.0f : 28.0f;
    if (const auto& d = p.bk(a.mg_lwr1))
        draw_digits(p.out, *d, 1, ps.BX(kClipCashBox), ps.BY(kClipCashBox),
                    ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(85),
                    ps.hi ? static_cast<int>(cash_h8 * ps.s) : ps.W(21),
                    world.gangs()[static_cast<std::size_t>(hgi)].cash, true, ps.s);
}

void team_line_type(const BookContext& bx, const std::string& text, bool hi_rung) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    const std::size_t max = team_line_max(hi_rung);
    edit_for_each_cp(text, [&](unsigned cp) {
        // U15: every key restarts the blink; 0x5FB110 inserts at the caret
        // and steps it, refusing a full line. U17: a character outside
        // 0x5FB7A0's charset (off_7A5954) is dropped before the insert.
        team_blink_restart(st);
        if (cp > 0xFFu || cp <= 0x1Fu || !edit_char_ok(cp)) return;
        (void)edit_insert(st.team_text, st.team_caret, max,
                          static_cast<char>(static_cast<unsigned char>(cp)));
    });
}

void team_line_backspace(const BookContext& bx) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    // U15: 0x5FB280 takes the character before the caret (none at column 0).
    team_blink_restart(st);
    edit_backspace(st.team_text, st.team_caret);
}

void team_line_key(const BookContext& bx, TeamKey k, bool hi_rung) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    team_blink_restart(st);
    // 0x5FB400 (Delete): length > 0 and the caret on a character.
    edit_key(st.team_text, st.team_caret, team_line_max(hi_rung), k);
}

void team_line_focus(const BookContext& bx, float rel_x, float scale, bool hi_rung) {
    BookState& st = bx.st;
    st.setup.box.focus = false;   // 0x62EDC0: the other edits lose the keyboard
    st.team_focus = true;
    const std::size_t len = st.team_text.size();
    const SprFont* f = bx.app.assets.ui_font ? &*bx.app.assets.ui_font : nullptr;
    if (rel_x < 0.0f || f == nullptr) {
        st.team_caret = len;
        return;
    }
    // 0x5FAAF0 over the column table +320 (0x5FB5F0: the line padded
    // with spaces to its capacity, each column the sum of the widths before
    // it): the first column at or past the press.
    const std::size_t cap = team_line_max(hi_rung);
    std::string padded = st.team_text;
    if (padded.size() < cap) padded.append(cap - padded.size(), ' ');
    std::size_t k = 0;
    while (k < cap && static_cast<float>(f->text_width(padded.substr(0, k), scale)) < rel_x)
        ++k;
    st.team_caret = std::min(k, len);
}

int team_caret_x(const BookContext& bx, float scale) {
    const BookState& st = bx.st;
    const SprFont* f = bx.app.assets.ui_font ? &*bx.app.assets.ui_font : nullptr;
    const std::size_t c = std::min(st.team_caret, st.team_text.size());
    if (c == 0 || f == nullptr) return 0;
    return f->text_width(st.team_text.substr(0, c), scale) - static_cast<int>(2.0f * scale);
}

void GangPage::layout(const PageSpace& ps, WidgetList& wl) const {
    report_map_sync(bx_);
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    const PageSpace& cps = ps;
    auto& front = clip.setup.front;
    if (front.open) {
        for (int i = 0; i < front.count; ++i) {
            const int dir = front.rows[i].dir;
            const auto pick = [this, i] { bx_.st.setup.front.selected = i; };
            wl.add(201 + dir, piece_rect(bx_.app.assets, ps, bx_.app.assets.mg_os,
                                        kFrontCells[dir], 65u + dir), pick);
            const auto b = front_name(i);
            // Limit name hits to the plate so they never cover adjacent UI.
            wl.add(210 + i, {ps.BX(b), ps.BY(b), static_cast<int>((ps.hi ? 156 : 132) * ps.s),
                             static_cast<int>((ps.hi ? 17 : 14) * ps.s)}, pick);
        }
        if (front.selected >= 0)
            wl.add(199, front_button(ps, 199), [this] { bx_.st.setup.front.held = 199; });
        wl.add(200, front_button(ps, 200), [this] { bx_.st.setup.front.held = 200; });
        return;
    }
    // U12: this week's strip snapshot, before any press reads it.
    clip.strip_cover.refresh(world);
    // (lane PAY1): 0x5FF5E0: with the Hoods register empty (+9796 == 0)
    // the pool bookmark 739 goes to state 2 (SpreadChrome) and an open Hoods page
    // (right 5) closes, setMode(0, 2): the left page kept, the map on the right.
    if (clip.right_mode == BookRight::Hoods && pool_hoods(world).empty())
        set_pages(clip, bx_.confirm, BookLeft::Keep, BookRight::Map);
    if (!clip.roster.empty()) {
        const std::size_t sel_ent =
            clip.roster[static_cast<std::size_t>(std::clamp(
                clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
        const int hgi = human_gang_idx(world);
        const std::size_t hg = hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
        // The five card ACTION buttons: sack / kill /
        // demote / team-attrs / pay. (The old (48,179) 64x64 toggle is gone
        // — that berth is the captivity STATE plate.)
        // settled: the hit rect is the DRAWN per-rung berth
        // (ui::kBCardBtn — 640 (54+31i,132), 800 (62+39i,165)): retail
        // hit-tests the active rung's own layout record; the old 640 rect
        // scaled 1.25 sat 4-5 px off the 800 art.
        // (U11.3): the clip's spinners 160 / 161 (+1 / -1 on the
        // staged wage, 0..999; 0x5E6C20).
        // U13: the hood clip lays the same records out as 162 / 163 (+140 / +154).
        if (clip.pay_clip_ent != SIZE_MAX && clip.pay_clip_spec == 0) {
            const AppAssets& pa = bx_.app.assets;
            const int up_id = clip.pay_clip_hood ? kHoodClipUpId : kPayClipUpId;
            const int down_id = clip.pay_clip_hood ? kHoodClipDownId : kPayClipDownId;
            // One step on the press frame, silent (no 0x407798 in the arms),
            // then the latched id repeats (book_spin_tick).
            wl.add(up_id, ll_rect(pa, ps, kClipUp, clip_btn_fr(ps, true, 0)), [this, up_id] {
                BookState& c = bx_.st;
                if (c.pay_clip_value < 999) ++c.pay_clip_value;
                spin_press(bx_, up_id, false);
            });
            wl.add(down_id, ll_rect(pa, ps, kClipDown, clip_btn_fr(ps, false, 0)),
                   [this, down_id] {
                       BookState& c = bx_.st;
                       if (c.pay_clip_value > 0) --c.pay_clip_value;
                       spin_press(bx_, down_id, false);
                   });
        }
        // A press on the team-name line gives it the keyboard.
        if (clip.team_ent != SIZE_MAX && clip.team_ent == sel_ent)
            wl.add(kTeamNameId,
                   {ps.BX(ui::kBCardBanner), ps.BY(ui::kBCardBanner),
                    ps.hi ? static_cast<int>(195.0f * ps.s) : ps.W(169),
                    ps.hi ? static_cast<int>(16.0f * ps.s) : ps.W(16)},
                   // U15: the keyboard and the caret at the
                   // pressed column (0x5FAAF0; 0x40886E takes it
                   // from the other edits - the recode's line and boxes
                   // are exclusive through `typing`).
                   [this,
                    rel = press_x_ < 0.0f
                              ? -1.0f
                              : std::max(0.0f, press_x_ - static_cast<float>(
                                                              ps.BX(ui::kBCardBanner))),
                    sc = ps.ts, hi = ps.hi] { team_line_focus(bx_, rel, sc, hi); });
        for (int cb = 0; cb < 5; ++cb)
            card_piece(bx_.app.assets, ps, cb).add(wl, kCardBtnId0 + cb,
                   [this, cb, sel_ent] {
                       BookState& clip = bx_.st;
                       const core::World& world = bx_.app.world;
                       BookConfirm& book_confirm = bx_.confirm;
                       const WorldQueries& wq = bx_.wq;
                       const core::Entity& me = world.entities().all()[sel_ent];
                       // Sack / Kill / Demote are drawn disabled
                       // (piece3 frame 2) while a job card is up; a disabled
                       // piece takes the press as dead paper. The plate stays
                       // in the list so the press goes no further.
                       if (cb < 3 && clip.book_open && clip.order_pending >= 0)
                           return;
                       if (cb == 0 || cb == 1) {
                           // Sack / kill confirms (the retail 'e'/'f'
                           // dialog verbs; boss refuses).
                           if (me.raw_tag == 31) {
                               clip.order_status.clear();
                               bx_.cues.play(UiCue::Invalid);
                               return;
                           }
                           char msg[128];
                           std::snprintf(msg, sizeof(msg),
                                         "Do you really want to %s %s?",
                                         cb == 0 ? "sack" : "kill",
                                         wq.member_label(sel_ent,
                                                         clip.roster)
                                             .c_str());
                           book_confirm.active = true;
                           book_confirm.text = msg;
                           if (cb == 0) {
                               book_confirm.on_yes = [this, sel_ent]() {
                                   bx_.app.cmd.dismiss(
                                       {static_cast<std::uint32_t>(sel_ent)});
                                   bx_.cues.play(UiCue::Click);
                                   std::printf("[card] sacked entity %zu\n",
                                               sel_ent);
                               };
                           } else {
                               // SimCommands::kill_member: the execution +
                               // its RE-findings C1 voice-only death mark.
                               book_confirm.on_yes = [this, sel_ent]() {
                                   bx_.app.cmd.kill_member(
                                       {static_cast<std::uint32_t>(sel_ent)});
                                   bx_.cues.play(UiCue::Message);
                                   std::printf("[card] killed entity %zu\n",
                                               sel_ent);
                               };
                           }
                           bx_.cues.play(UiCue::Click);
                       } else if (cb == 2) {
                           // Demote: lieutenant -> hood (team disperses)
                           // or team member -> pool.
                           if (me.raw_tag == 28 && me.type_index == 31) {
                               if (hooks_.demote_lieutenant) hooks_.demote_lieutenant(sel_ent);
                               clip.order_status = "Demoted to the pool.";
                           } else if ((me.raw_tag == 29 || me.raw_tag == 28) &&
                                      me.crew_leader_index1 != 0) {
                               if (hooks_.demote_member) hooks_.demote_member(sel_ent);
                               clip.order_status = "Sent back to the pool.";
                           } else {
                               clip.order_status =
                                   me.raw_tag == 31
                                       ? ""   // Refused without text
                                       : "Already in the pool.";
                               bx_.cues.play(UiCue::Invalid);
                           }
                       } else if (cb == 3) {
                           // Team/attributes toggle. GU28: 0x5E5E70 case 103 reads the
                           // LIGHT (+5203 == 1, the sheet up): on -> +17913 := 0 and 0x417780(1),
                           // the list back; else +17913 := 1 and 0x417390(1), the sheet up. Both
                           // take the row's sheet down.
                           clip.show_skills = !clip.show_skills;
                           clip.skills_mode = clip.show_skills;
                           clip.team_sel = SIZE_MAX;
                           bx_.cues.play(UiCue::Click);
                       } else {
                           // (U11.3): 'j' opens the money clip on
                           // him, or shuts (commits) the open one (0x5E5E70).
                           pay_clip_toggle(bx_, sel_ent);
                           bx_.cues.play(UiCue::Click);
                       }
                   })
                // G2 (the cursor): a greyed Sack / Kill / Demote is
                // dead paper to the pointer too. Retail's button hit test
                // 0x62A6C0 answers 0 for a state-2 button, 0x58F810 hands
                // these three their state bytes (+5201 / +5202 / +5204, set
                // to 2 by 0x5E6C20 while a job card is up) and the cursor
                // pick 0x5FF080 turns hit 0 into the deny cursor 9.
                .live = !(cb < 3 && clip.book_open && clip.order_pending >= 0);
        if (clip.book_open) {
            // Category tabs (retail ids 729-732: the left-page (243,44)
            // column — the +5344 writer: picking a tab selects the
            // right-page strip VARIANT and clears the armed item, 0x5E5E70
            // '+5340=-1').
            // GL1: retail's strip hit (book/strip_hit.h): the LieutLeft fr83
            // plate, the fr53 lit face's size.
            const StripHit cat_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll),
                                   ui::kBCatCol, ui::kCatBaseFr, ui::kCatLitFr};
            for (int i = 0; i < 4; ++i)
                wl.add(kCatTabId0 + i, cat_hit.item(ui::cat_tab_b(i)),
                       [this, i] {
                           BookState& clip = bx_.st;
                           clip.book_cat = i;
                           drop_job_card(clip);
                           clip.map_dirty = true;
                           // The verb strip lives on the map page — keep it
                           // up (the retail right orders page).
                           if (clip.right_mode != BookRight::Map)
                               set_pages(clip, bx_.confirm, BookLeft::Keep,
                                         BookRight::Map);
                           bx_.cues.play(UiCue::Click);
                       });
            // Verb slots (retail ids 743+i: the RIGHT-page strip at
            // (324,43) / (410,51), offsTab-3 column; the map page hosts it).
            const ui::VerbCat& bc = ui::kVerbCats[clip.book_cat];
            // U12: the planning-HUD build's strip state
            // (0x5AB220). A covered item (state 2) is dead paper: retail's hit
            // test 0x62ACA0 answers 11 (a dead hit) for it, so the press does
            // nothing. GL1: the item boxes are retail's (book/strip_hit.h).
            const game::StripCover& cover = clip.strip_cover.refresh(bx_.app.world);
            const StripHit verb_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_lr),
                                    ui::kBVerbStrip, bc.base_fr, bc.lit_fr};
            for (int j = 0; j < bc.count && clip.right_mode == BookRight::Map;
                 ++j) {
                if (game::strip_item_covered(cover, clip.book_cat, j)) {
                    wl.add(kVerbSlotId0 + j, verb_hit.item(ui::verb_slot_b(ui::kBVerbStrip, j)))
                        .live = false;
                    continue;
                }
                wl.add(kVerbSlotId0 + j, verb_hit.item(ui::verb_slot_b(ui::kBVerbStrip, j)),
                       [this, &bc, j, sel_ent] {
                           BookState& clip = bx_.st;
                           const core::World& world = bx_.app.world;
                           const ui::BookVerb& it = bc.verbs[j];
                           // A verb opens a NEW card.
                           // Retail's card open 0x5B1D70 calls 0x5B6900(0),
                           // which sets the preferred person (+11820)
                           // afresh: the team row whose sheet is up (the row
                           // flag +32, set by 0x417AF0) or nobody. A row
                           // picked on the previous card went through
                           // 0x5B6900(1), which never sets that flag, so it
                           // does not carry. The handler then runs
                           // 0x417780(1): the team list back, the flag down.
                           clip.order_pref = on_team(world, sel_ent, clip.team_sel);
                           clip.team_sel = SIZE_MAX;
                           clip.recruit_plain_prompt = false;   // A fresh card
                           // Collect / Adjust / Patrol open through 0x5B7800 +
                           // 0x5B7AD0 (0x5B1D70 L212 / L246 / L321): the lieutenant's
                           // area is already the selection. Adjust / Patrol are not
                           // `needs_target` in verb_picker.h (Retry reads it) but the
                           // card arms an area pick all the same.
                           const bool area_open =
                               it.kind == static_cast<std::uint8_t>(core::OrderKind::CollectProtection) ||
                               it.kind == static_cast<std::uint8_t>(core::OrderKind::AdjustProtection) ||
                               it.kind == static_cast<std::uint8_t>(core::OrderKind::Patrol);
                           if (it.needs_target || area_open) {
                               // Arm the map pick; the right page is
                               // already the order-target surface. The
                               // valid-target overlay bakes on rebuild
                               // (blue highlight).
                               arm_job_card(clip, it.kind);   // The layer off
                               clip.target_staged = false;
                               clip.map_dirty = true;
                               // A fresh job card - options reset.
                               // Crew 1 (0x5B1D70 tail: +11706 =
                               // 0), the cap from 0x5B6900(0).
                               clip.opt_priority = false;
                               clip.opt_private = false;
                               clip.opt_repeat = false;
                               clip.opt_wait = false;
                               clip.opt_crew = 1;
                               card_crew_cap(clip, world);
                               clip.order_status =
                                   "Pick a target on the map.";
                               if (area_open) {
                                   clip.area_sel.clear();
                                   preselect_lieutenant_area(clip, world, sel_ent);
                                   if (clip.target_staged) clip.order_status.clear();
                               }
                               // U9.1: 0x5B1D70 case 2 opens the type picker
                               // (0x5BAE40's sequence: 0x541260 lists,
                               // 0x5424B0(1), 0x5419A0 / 0x5419F0 tabs).
                               if (it.kind == static_cast<std::uint8_t>(
                                                  core::OrderKind::SetUpBusiness) &&
                                   world.econ_state())
                                   if (setup_open(clip.setup, *world.econ_state(),
                                                  bx_.wq.economics(), clip.strip_cover))
                                       setup_opened(clip);
                               bx_.cues.play(UiCue::Click);
                           } else {
                               // Immediate kinds stage the job
                               // card too (the retail card moment — the
                               // options row + the typewriter confirm);
                               // the tray issues at the unit's own cell.
                               const core::Entity& e =
                                   world.entities().all()[sel_ent];
                               arm_job_card(clip, it.kind);   // The layer off
                               clip.target_staged = true;
                               clip.map_dirty = true;
                               clip.target_fc = e.fine_col;
                               clip.target_fr = e.fine_row;
                               clip.target_victim = SIZE_MAX;
                               clip.target_place = 0;   // econ2: an entity row or none
                               clip.opt_priority = false;
                               clip.opt_private = false;
                               clip.opt_repeat = false;
                               clip.opt_wait = false;
                               clip.opt_crew = 1;   // As above
                               card_crew_cap(clip, world);
                               clip.order_status =
                                   "Set the options, then confirm.";
                               bx_.cues.play(UiCue::Click);
                           }
                       });
            }
            // The job card's own buttons (0x4735E0
            // records): Priority, Public/Private or Repeat, Wait, Manpower
            // (left-click up; right-click down rides right_click below),
            // then Confirm 736 and the thumbs-down Cancel 737.
            const AppAssets& jca = bx_.app.assets;
            if (clip.order_pending >= 0) {
                wl.add(kJcPrioId, jc_rect(jca, ps, ui::kBJcPrio, 1), [this] {
                    bx_.st.opt_priority = !bx_.st.opt_priority;
                    bx_.cues.play(UiCue::Click);
                });
                if (kind_has_public_private(clip.order_pending))
                    wl.add(kJcSpecId, jc_rect(jca, ps, ui::kBJcSpec, 2), [this] {
                        bx_.st.opt_private = !bx_.st.opt_private;
                        bx_.cues.play(UiCue::Click);
                    });
                else if (kind_has_repeat(clip.order_pending))
                    wl.add(kJcSpecId, jc_rect(jca, ps, ui::kBJcSpec, 93), [this] {
                        bx_.st.opt_repeat = !bx_.st.opt_repeat;
                        bx_.cues.play(UiCue::Click);
                    });
                wl.add(kJcWaitId, jc_rect(jca, ps, ui::kBJcWait, 3), [this] {
                    bx_.st.opt_wait = !bx_.st.opt_wait;
                    bx_.cues.play(UiCue::Click);
                });
                wl.add(kJcMenId, jc_rect(jca, ps, ui::kBJcMen, 103), [this] {
                    // 0x5B10E0 case 0xC0 - one up while the
                    // spinner is under the cap less one (crew < cap); no wrap.
                    BookState& clip = bx_.st;
                    if (clip.opt_crew < clip.opt_crew_cap) {
                        ++clip.opt_crew;
                        bx_.cues.play(UiCue::Click);
                    }
                });
                // U9: Adjust Protection's level buttons (0x5B1600:
                // 197 one down, 198 one up, +12604 held to 0..4; a button at its
                // end is state 2 and takes no press, 0x590940).
                if (clip.order_pending ==
                        static_cast<int>(core::OrderKind::AdjustProtection) &&
                    clip.right_mode == BookRight::Map) {
                    if (clip.prot_level > 0)
                        wl.add(kJcLevelDownId,
                               ll_rect(jca, ps, kJcLvlDown, lvl_btn_fr(ps, false, 0)),
                               [this] {
                                   BookState& c = bx_.st;
                                   if (c.prot_level > 0) --c.prot_level;
                                   bx_.cues.play(UiCue::Click);
                               });
                    if (clip.prot_level < 4)
                        wl.add(kJcLevelUpId,
                               ll_rect(jca, ps, kJcLvlUp, lvl_btn_fr(ps, true, 0)),
                               [this] {
                                   BookState& c = bx_.st;
                                   if (c.prot_level < 4) ++c.prot_level;
                                   bx_.cues.play(UiCue::Click);
                               });
                }
                // U9.3: Recruit's type strip, 754 / 755 / 756 = classes 26 /
                // 27 / 29 (0x5B10E0). A press that changes the class
                // re-masks the Clipboard (0x5BB160) and drops the pick
                // (0x403DC8(0); 0x5B6DA0 "Select territory").
                if (clip.order_pending == static_cast<int>(core::OrderKind::Recruit) &&
                    clip.right_mode == BookRight::Map)
                    for (int i = 0; i < 3; ++i)
                        wl.add(kRecruitTypeId0 + i, rec_item_rect(ps, i), [this, i] {
                            BookState& c = bx_.st;
                            const int cls = kRecruitClassOf[i];
                            // 0x5B10E0: 754 / 755 -> "Select
                            // territory", 756 -> "Select territory / hood".
                            c.recruit_plain_prompt = cls != 29;
                            if (c.recruit_class != cls) {
                                c.recruit_class = cls;
                                c.target_staged = false;
                                c.target_victim = SIZE_MAX;
                                c.target_place = 0;   // econ2: an entity row or none
                                c.area_sel.clear();
                                c.map_dirty = true;
                                clipboard_refresh(bx_);
                            }
                            bx_.cues.play(UiCue::Click);
                        });
            }
            if (clip.order_pending >= 0)
            wl.add(kTrayIssueId, jc_rect(jca, ps, ui::kBJcConfirm, 4), [this, hg, sel_ent] {
                BookState& clip = bx_.st;
                const core::World& world = bx_.app.world;
                const WorldQueries& wq = bx_.wq;
                // U9.1: the Set Up card confirms only with a type and a site
                // it accepts (+11705 = 2 otherwise, 0x5B82F0).
                const bool card_ready =
                    clip.order_pending != static_cast<int>(core::OrderKind::SetUpBusiness) ||
                    setup_ready(clip, world);
                if (clip.order_pending >= 0 && clip.target_staged && card_ready) {
                    core::Order o;
                    o.kind = static_cast<core::OrderKind>(
                        clip.order_pending);
                    // Adjust Protection is a self-command (the
                    // lieutenant executes it, OTGT dest unset);
                    // Patrol anchors at the staged cell with
                    // the standing radius.
                    if (o.kind !=
                        core::OrderKind::AdjustProtection) {
                        o.dest_col = static_cast<std::uint16_t>(
                            clip.target_fc);
                        o.dest_row = static_cast<std::uint16_t>(
                            clip.target_fr);
                    }
                    // GAPUI: Set Up's order cell is the footprint's mean (0x5B8DC0 case 2 ->
                    // 0x408454 = 0x411FF0), a ring's block centre.
                    if (o.kind == core::OrderKind::SetUpBusiness) {
                        const auto m = setup_mean_cell(
                            setup_footprint(clip.setup.size, clip.target_fc, clip.target_fr));
                        if (m.first >= 0) {
                            o.dest_col = static_cast<std::uint16_t>(m.first);
                            o.dest_row = static_cast<std::uint16_t>(m.second);
                        }
                    }
                    if (o.kind == core::OrderKind::Patrol ||
                        o.kind == core::OrderKind::GuardPosition)
                        o.patrol_radius = 6;
                    // 0x5B8DC0 case 0xB, +32 = +12649 (the type
                    // strip's class); every other kind keeps the ctor's 16.
                    if (o.kind == core::OrderKind::Recruit)
                        o.recruit_class = static_cast<std::uint8_t>(clip.recruit_class);
                    // (8): the area pick, reduced as 0x5B8DC0 does.
                    if (!clip.area_sel.empty() && world.grid() &&
                        clip.area_sel_kind == clip.order_pending)
                        o.area = ui::area_from_selection(
                            clip.order_pending, clip.area_sel,
                            static_cast<int>(world.grid()->fine_width()),
                            static_cast<int>(world.grid()->fine_height()));
                    if (clip.target_victim != SIZE_MAX) {
                        const auto& all = world.entities().all();
                        o.target_id =
                            all[clip.target_victim].id;
                        o.target_index1 = static_cast<std::uint32_t>(
                                              clip.target_victim) +
                                          1;
                    }
                    // The job card's options land on
                    // the order record (0x5B8DC0 packs the
                    // four option bytes into flags bits
                    // 1/2/9/8 + crew byte +13).
                    if (clip.opt_priority)
                        o.flags |= core::kOrderAggressive;
                    if (clip.opt_private &&
                        kind_has_public_private(
                            clip.order_pending))
                        o.flags |= core::kOrderAreaSmall;
                    if (clip.opt_repeat &&
                        kind_has_repeat(clip.order_pending))
                        o.flags |= core::kOrderWeeklyRepeat;
                    if (clip.opt_wait && !(world.fix_original_bugs() && o.kind == core::OrderKind::GoTo))
                        core::card_wait_flag(o);
                    // The crew byte +13 = +11706 + 1, as it
                    // stands (0x5B8DC0 L523; no band).
                    o.crew = static_cast<std::uint8_t>(std::max(1, clip.opt_crew));
                    // The confirm stamps the purchase
                    // price on the record like retail 0x5B8DC0
                    // packs the job-card cost (+12612 quote,
                    // Property_QuoteOrderPrice 0x5271C0) into
                    // order+0x20 — the settle debits exactly
                    // this.
                    if (o.kind == core::OrderKind::BuyPremises)
                        o.money = wq.buy_quote_at(
                            clip.target_fc, clip.target_fr);
                    // U9: 0x5B8DC0 case 5 L227: +28 = +12604, the level the
                    // card's 197 / 198 set (the executor 0x4C9820 stamps it).
                    if (o.kind == core::OrderKind::AdjustProtection)
                        o.money = std::clamp(clip.prot_level, 0, 4);
                    // U9.4: 0x5B8DC0 case 7 L251: +28 = +12612, the amount
                    // 0x5B8920 quoted for the target (0x55EC80).
                    if (o.kind == core::OrderKind::DeliverMoney)
                        o.money = wq.donate_quote_at(clip.target_fc, clip.target_fr);
                    // (lane ORD7): 0x5B8DC0 case 0xD: kind 17, +24 = the
                    // target (+12644), +28 = +12612, the vt+0x64 price 0x5B8920 quoted.
                    if (o.kind == core::OrderKind::BribePerson)
                        o.money = clip.target_victim != SIZE_MAX
                                      ? wq.bribe_quote_for(clip.target_victim)
                                      : 0;
                    // (lane econ2): a keeper / org row is +24's target too;
                    // the order carries it as a place (core::Order::target_place) at its cell,
                    // priced by the class's vt+0x64.
                    // econ2 squealers: Intimidate / Assault / Kill book a keeper row the same.
                    if (clip.target_victim == SIZE_MAX && clip.target_place != 0 &&
                        (o.kind == core::OrderKind::BribePerson ||
                         o.kind == core::OrderKind::IntimidatePerson ||
                         o.kind == core::OrderKind::AssaultPerson ||
                         o.kind == core::OrderKind::KillPerson)) {
                        o.target_place = clip.target_place;
                        o.target_org = clip.target_org;
                        o.dest_col = static_cast<std::uint16_t>(clip.target_fc);
                        o.dest_row = static_cast<std::uint16_t>(clip.target_fr);
                        if (o.kind == core::OrderKind::BribePerson)
                            o.money = wq.bribe_quote_for_place(clip.target_place,
                                                               clip.target_org, clip.target_fc,
                                                               clip.target_fr);
                    }
                    // U9.1: 0x5B8DC0 case 2: +68 = +12628 (mode), +69 = +12624
                    // (kind), +28 = +12612 (the quote 0x5B82F0 showed).
                    if (o.kind == core::OrderKind::SetUpBusiness) {
                        o.setup_mode = static_cast<std::uint8_t>(clip.setup.mode);
                        o.bkind = static_cast<std::uint8_t>(clip.setup.kind);
                        o.money = setup_quote(world, clip.setup, clip.target_fc, clip.target_fr);
                        // (2): +70 / +72 = the front 0x69DAB0 picked
                        // (+12632 / +12636), which 0x4CD2E0 case 2 copies into
                        // the premises cell.
                        if (const auto* front = clip.setup.front.picked()) {
                            o.front_col = static_cast<std::uint16_t>(front->x);
                            o.front_row = static_cast<std::uint16_t>(front->y);
                        }
                    }
                    // / 0x5B6900: a preferred hood takes the card itself
                    // (while he is still on this team).
                    const std::size_t pref = card_pref(clip, world, sel_ent);
                    const std::size_t unit = pref != SIZE_MAX ? pref : sel_ent;
                    // (item 5) / 0x5B9C00 book mode 1 asks before it
                    // keeps an order the team already has this week. The press books the
                    // record first (0x48F860 appends, no gate) and runs 0x4917D0 once
                    // (L139); the box is yes / no and the card stays up under it. YES
                    // (0x5BC030) gates the booked record, NO (0x5BC040 ->
                    // 0x5BA630) takes it off again.
                    if (world.planning() && card_order_is_duplicate(world, hg, sel_ent, o)) {
                        const CmdResult b = bx_.app.cmd.plan_book_dup(
                            {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(unit), o});
                        if (b.ok) {
                            const std::size_t entry = static_cast<std::size_t>(b.amount);
                            clip.dup_entry = entry;
                            BookConfirm& cf = bx_.confirm;
                            cf = BookConfirm{};
                            cf.active = true;
                            cf.text = kDuplicateOrderText;
                            cf.buttons = 4;
                            cf.on_yes = [this, hg, entry, o]() { gate_booked_card(hg, entry, o); };
                            cf.on_no = [this, hg, entry, o]() { unbook_card(hg, entry, o); };
                            bx_.cues.play(UiCue::Click);
                            return;
                        }
                    }
                    book_card(hg, unit, o);
                } else {
                    clip.order_status =
                        clip.order_pending >= 0
                            ? "Pick a target first."
                            : "Pick an order first.";
                    bx_.cues.play(UiCue::Invalid);
                }
            });
            if (clip.order_pending >= 0)
            wl.add(kTrayCancelId, jc_rect(jca, ps, ui::kBJcCancel, 0), [this] {
                BookState& clip = bx_.st;
                drop_job_card(clip);
                clip.target_victim = SIZE_MAX;
                clip.target_place = 0;   // econ2: an entity row or none
                clip.map_dirty = true;
                clip.order_status = "Order cancelled.";
                bx_.cues.play(UiCue::Click);
            });
            // Browsing the booked cards ("scroll through the
            // confirmed job cards... the Edit Order button"; 0x4735E0's
            // +11828 == 0 variant): Previous / Next / Edit. Edit pops the card
            // open again: the row unbooks and the confirm re-books it.
            if (clip.order_pending < 0 && world.planning() && hgi >= 0) {
                std::vector<std::size_t> mine;
                const auto& pes = world.week_plan(hg).entries;
                for (std::size_t k = 0; k < pes.size(); ++k)
                    if (plan_entry_is_team(world, pes[k], sel_ent))
                        mine.push_back(k);
                if (!mine.empty()) {
                    const int n = static_cast<int>(mine.size());
                    clip.card_idx = std::clamp(clip.card_idx, 0, n - 1);
                    const std::size_t mi =
                        mine[static_cast<std::size_t>(clip.card_idx)];
                    wl.add(kJcPrevId, jc_rect(jca, ps, ui::kBJcPrev, 47), [this] {
                        if (bx_.st.card_idx > 0) --bx_.st.card_idx;
                        bx_.cues.play(UiCue::Click);
                    });
                    wl.add(kJcNextId, jc_rect(jca, ps, ui::kBJcNext, 48), [this, n] {
                        if (bx_.st.card_idx + 1 < n) ++bx_.st.card_idx;
                        bx_.cues.play(UiCue::Click);
                    });
                    wl.add(kJcEditId, jc_rect(jca, ps, ui::kBJcEdit, 56),
                           [this, hg, mi, sel_ent] { edit_booked(hg, mi, sel_ent); });
                }
            }
        }
    }
    // U2: the (243,44) "!" button IS the retail ORDERS
    // button (widget 119 — "Click on the Orders button. This changes the
    // Reports Panel to the Orders Panel"): it toggles orders mode
    // (category tabs + verb strip + job card), never a roster list.
    // Opening keeps the map up on the right (the retail target surface).
    // settled: the toggles (118/119, in 0x5FF080's 100-298 arrow
    // band) are live whenever they take the click, roster or not.
    // U9.1: Set Up Business's type picker (hit 0x590D40: the tab strip, the
    // arrows when not state 2, the rows, then the plate's dead 9), over the
    // Clipboard (0x473A70 draws after 0x473150).
    if (bx_.st.setup.open) {
        const AppAssets& sa = bx_.app.assets;
        const SetupPicker& sp = bx_.st.setup;
        for (int i = 0; i < kSetupCats; ++i)
            if (sp.cat_state[static_cast<std::size_t>(i)] != 2)
                wl.add(kSetupCatId0 + i,
                       piece_rect(sa, ps, sa.mg_cb, setup_tab_b(i), 230u + static_cast<unsigned>(i)),
                       [this, i] {
                           setup_tab(bx_.st.setup, i);
                           bx_.cues.play(UiCue::Click);
                       });
        if (setup_can_up(sp))
            wl.add(kSetupUpId, piece_rect(sa, ps, sa.mg_cb, kSetupUp, 240), [this] {
                setup_page(bx_.st.setup, -1);
                bx_.cues.play(UiCue::Click);
            });
        if (setup_can_down(sp))
            wl.add(kSetupDownId, piece_rect(sa, ps, sa.mg_cb, kSetupDown, 241), [this] {
                setup_page(bx_.st.setup, 1);
                bx_.cues.play(UiCue::Click);
            });
        for (int i = 0; i < kSetupRows && sp.scroll + i < static_cast<int>(sp.rows().size()); ++i)
            wl.add(kSetupRowId0 + i, setup_row_rect(ps, i), [this, i] {
                BookState& c = bx_.st;
                if (!setup_pick_row(c.setup, i)) return;
                setup_row_staged(c, bx_.app.world);   // 0x542540
                bx_.cues.play(UiCue::Click);
            });
        // GAPUI: the picker's edit box (0x5424B0(1), the Clipboard's record +502): a press takes
        // the keyboard and places the caret (0x5FAAF0).
        wl.add(kSetupBoxId, clipboard_search_rect(ps),
               [this, ps, rel = press_x_ < 0.0f
                                   ? -1.0f
                                   : std::max(0.0f, press_x_ - static_cast<float>(
                                                                    clipboard_search_rect(ps).x))] {
                   setup_box_press(bx_, bx_.app.assets.ui_font ? &*bx_.app.assets.ui_font : nullptr,
                                   rel, ps.ts, ps.hi);
                   bx_.st.setup.box.held = true;
               });
        wl.add(kSetupBackId, piece_rect(sa, ps, sa.mg_cb, ui::kBOrdBackdrop, 244), [] {})
            .live = false;
    }
    // The Clipboard sits over the notepad and under the job card.
    clipboard_layout(bx_, ps, wl, press_x_);
    // REPORTS is tested first (0x58F810 L103 before L106); with no lieutenant ORDERS is
    // state 2 (0x5E6C20: the track writes +5218 = 2 while +312 == 0), so 0x62A6C0 answers 0
    // and the press falls through - no widget (the draw shows fr40).
    tog_piece(bx_.app.assets, ps, true).add(wl, kTogReportsId, [this] {
        BookState& clip = bx_.st;
        if (clip.book_open) {
            clip.book_open = false;
            drop_job_card(clip);
            clip.report_tab = -1;
            clip.map_dirty = true;
            clip.order_status.clear();
        }
        bx_.cues.play(UiCue::Click);
    });
    if (!clip.roster.empty()) {
    tog_piece(bx_.app.assets, ps, false).add(wl, kTogOrdersId, [this] {
        BookState& clip = bx_.st;
        clip.book_open = !clip.book_open;
        drop_job_card(clip);
        // 0x5E5E70 case 119 runs 0x417780(1) on the way
        // into the Orders column: the team list back, a hood's sheet down.
        // So a sheet left up on the reports side does not address the first
        // card (0x5B6900(0) reads that row flag).
        // GU28: 0x417780(1) also takes the skills sheet down (rec +50 := 0, +5203 := 0 unless
        // 2; 0x417780), the mode (+17913) kept: back on Reports the list shows.
        if (clip.book_open) {
            clip.team_sel = SIZE_MAX;
            clip.show_skills = false;
        }
        clip.map_dirty = true;
        clip.order_status.clear();
        if (clip.book_open && clip.right_mode != BookRight::Map)
            set_pages(clip, bx_.confirm, BookLeft::Keep, BookRight::Map);
        bx_.cues.play(UiCue::Click);
    });
    }
    // REPORTS BOOK: the six column tabs (ids 719-724; book
    // closed). Re-click deselects; Recruit (t5) routes the right page to
    // the hire market like retail's t5 and deselecting routes it back to
    // the map.
    if (!clip.book_open && !clip.roster.empty()) {
        for (int t = 0; t < ui::kRepTabs; ++t)
            wl.add(kRepTabId0 + t,
                   cps.hi ? grid_widget(cps, ui::kBCatCol.x8 + ui::kCatItemX8,
                                        ui::kRepItemY8[t], 34, 34)
                          : page_widget(ps, ui::kCatColX + ui::kCatSlotX,
                                        ui::kRepItemY6[t], 34, 34),
                   [this, t] {
                       BookState& clip = bx_.st;
                       if (!gang_report_enabled(bx_, hooks_.inbox, t)) return;
                       clip.report_idx = 0;
                       clip.report_name = 0;
                       // 0x5E5E70 cases 2, 3: the first colour with a record.
                       if (t == 2 || t == 3)
                           for (int k = 0; k < bx_.app.world.gang_slots(); ++k)
                               if (!(t == 2 ? report_deaths(bx_.app.world, k)
                                            : report_seen(bx_.app.world, k)).empty()) {
                                   clip.report_gang = k;
                                   show_gang_row(bx_, k);
                                   break;
                               }
                       // Re-read (0x5E5E70 = @0x5E6774-@0x5E6930): the
                       // click acts on the old selection +5324 = report_tab.
                       const bool deselect = clip.report_tab == t;
                       if (deselect) {
                           // @0x5E67B9 -> @0x5E6907: tab 5 again = setMode(0, 1) (the previous
                           // right page; leaving page 6 also clears +5324, @0x415A6E); any other
                           // tab = 0x416EB0 only (the card closes, no page change).
                           if (t == 5)
                               set_pages(clip, bx_.confirm, BookLeft::Keep,
                                         BookRight::Restore);
                           clip.report_tab = -1;   // @0x5E6920
                       } else {
                           // A tab other than 5 runs 0x4088FF(1) = 0x417FB0, which ends in
                           // setMode(0, 2) (@0x418151): the right page goes back to the map,
                           // so page 6 does NOT survive a report switch (the teardown of
                           // right 6 clears +5324, which @0x5E6803 writes again).
                           if (t != 5 && clip.right_mode != BookRight::Map)
                               set_pages(clip, bx_.confirm, BookLeft::Keep, BookRight::Map);
                           clip.report_tab = t;    // @0x5E67E3 / @0x5E6803
                       }
                       // The market is right page 6.
                       // 0x5E5E70 case 5 -> 0x418230 picks the first listed type, then
                       // setMode(0, 6); nobody listed -> the page is not opened. +15192 is kept.
                       if (!deselect && t == 5) {
                           // GU27: setMode(0, 6) fills the cards only when right 6 is not
                           // already up (0x414BA0); else the old type's cards stay.
                           // That needs right 6 up with +5324 != 5: leaving page 6 clears +5324
                           // (@0x415A6E), so a restore back into it (Close Page, a book
                           // return) lands there with no selection.
                           const bool was6 = clip.right_mode == BookRight::Personnel;
                           const int shown = pers_cards_tab(clip);
                           if (pick_personnel_tab(clip, bx_.app.world)) {
                               if (!was6) {
                                   // @0x416219: set_pages stashes the old right page (Map
                                   // included) itself.
                                   set_pages(clip, bx_.confirm, BookLeft::Keep,
                                             BookRight::Personnel);
                               }
                               clip.pers_card_tab =
                                   was6 && !bx_.app.world.fix_original_bugs() && shown != clip.pers_tab ? shown : -1;
                           }
                       }
                       bx_.cues.play(UiCue::Click);
                   });
        if (clip.report_tab >= 0 && clip.report_tab < 5) {
            const ReportCard rc = report_card(bx_);
            const auto btn = [&](const ui::B& b, std::size_t fr) -> WidgetRect {
                const auto& bk = book_bank(bx_.app.assets, cps.hi, bx_.app.assets.mg_lwl);
                int w = ps.W(27), h2 = ps.W(27);
                if (bk && fr < bk->size()) {
                    const float sc = cps.hi ? cps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                    w = static_cast<int>(static_cast<float>((*bk)[fr].w) * sc);
                    h2 = static_cast<int>(static_cast<float>((*bk)[fr].h) * sc);
                }
                return {ps.BX(b), ps.BY(b), w, h2};
            };
            if (rc.idx > 0)
                wl.add(kRepPrevId, btn(kRepPrev, 26), [this, idx = rc.idx] {
                    bx_.st.report_idx = idx - 1;
                    bx_.st.report_name = 0;   // 0x4ADB50: +18000 := 0
                    bx_.cues.play(UiCue::Click);
                });
            if (rc.idx + 1 < rc.count)
                wl.add(kRepNextId, btn(kRepNext, 24), [this, idx = rc.idx] {
                    bx_.st.report_idx = idx + 1;
                    bx_.st.report_name = 0;
                    bx_.cues.play(UiCue::Click);
                });
            if (rc.person != SIZE_MAX)
                wl.add(kRepCloseId, btn(kRepClose, 40), [this] {   // 0x416EB0
                    bx_.st.report_tab = -1;
                    bx_.cues.play(UiCue::Click);
                });
            // 225 Edit Order: the booked card comes back up in the orders panel.
            if (clip.report_tab == 0 && rc.plan_entry != SIZE_MAX) {
                const std::size_t entry = this_week_card_entry(
                    world, static_cast<std::size_t>(human_gang_idx(world)), rc.plan_entry);
                wl.add(kRepEditId, btn(kRepEdit, 28), [this, entry] { edit_report_order(entry); });
            }
            // 228 Retry Order (0x5E6C20 L315, 0x4AF560).
            if (clip.report_tab == 1 && rc.result != SIZE_MAX &&
                retry_allowed(clip, world, world.orders().result_log()[rc.result]))
                wl.add(kRepRetryId, btn(kRepRetry, 37), [this, ri = rc.result] { retry_order(ri); });
            // 226 / 227 page the Interrogate card (0x4AEBE0, 0x4AE8D0).
            if (rc.told) {
                const std::size_t ai = rc.abduction;
                if (rc.told_cursor > 0)
                    wl.add(kRepToldPrevId, btn(kRepToldPrev, 31), [this, ai] {
                        bx_.app.cmd.set_prisoner_read_cursor({static_cast<std::uint32_t>(ai), -1});
                        bx_.cues.play(UiCue::Click);
                    });
                if (rc.told_cursor + 1 < rc.told_count)
                    wl.add(kRepToldNextId, btn(kRepToldNext, 34), [this, ai] {
                        bx_.app.cmd.set_prisoner_read_cursor({static_cast<std::uint32_t>(ai), 1});
                        bx_.cues.play(UiCue::Click);
                    });
            }
            // REPORT-02: on Last Week's Orders 226 / 227 page the names (0x4AEBE0 / 0x4AE8D0, the
            // +5324 == 1 arm).
            if (rc.name_count > 0) {
                if (rc.name_cursor > 0)
                    wl.add(kRepToldPrevId, btn(kRepToldPrev, 31), [this, n = rc.name_cursor] {
                        bx_.st.report_name = n - 1;
                        bx_.cues.play(UiCue::Click);
                    });
                if (rc.name_cursor + 1 < rc.name_count)
                    wl.add(kRepToldNextId, btn(kRepToldNext, 34), [this, n = rc.name_cursor] {
                        bx_.st.report_name = n + 1;
                        bx_.cues.play(UiCue::Click);
                    });
            }
            // The right-page strips (0x471280, hit 0x58FE00).
            if (clip.report_tab == 2 || clip.report_tab == 3) {
                gang_switch_layout(bx_, ps, wl, kRepSwitch);
                for (int g = 0; g < 4; ++g)
                    wl.add(kRepStripId0 + g, WidgetRect{ps.BX(kRepStripItem[g]), ps.BY(kRepStripItem[g]),
                                                        ps.W(36), ps.W(36)},
                           [this, g] {
                               const int row = gang_tab_row(bx_, g);
                               if (bx_.st.report_tab == 2 ? report_deaths(bx_.app.world, row).empty()
                                                          : report_seen(bx_.app.world, row).empty())
                                   return;
                               bx_.st.report_gang = row;
                               bx_.st.report_idx = 0;
                               bx_.st.report_name = 0;
                               bx_.cues.play(UiCue::Click);
                           });
            }
            if (clip.report_tab == 4 && rc.abduction != SIZE_MAX) {
                const std::size_t ai = rc.abduction;
                const int hgi4 = human_gang_idx(world);
                const auto bstate = prisoner_buttons(world.orders().abductions()[ai]);
                for (int a2 = 0; a2 < 4; ++a2)
                    if (bstate[static_cast<std::size_t>(a2)])
                    wl.add(kRepStripId0 + a2,
                           WidgetRect{ps.BX(kRepStripItem[a2]), ps.BY(kRepStripItem[a2]), ps.W(36), ps.W(36)},
                           [this, ai, a2, hgi4] {
                               const bool ok = bx_.app.cmd.set_prisoner_action(
                                   {static_cast<std::uint32_t>(ai), a2 + 1,
                                    static_cast<std::uint32_t>(hgi4)}).ok;
                               bx_.cues.play(ok ? UiCue::Click : UiCue::Invalid);
                           });
            }
        }
    }
    // The team rows 121-129 (0x5E5E70 L628: L[+40] = id - 121, then with
    // a job card up 0x5B6900 the preferred person, else 0x417AF0 the hood's
    // sheet) and that sheet's five buttons 108-112.
    if (!clip.roster.empty() && !clip.show_skills &&
        (clip.report_tab < 0 || clip.book_open)) {
        const std::size_t lead = clip.roster[static_cast<std::size_t>(std::clamp(
            clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
        const std::vector<std::size_t> team = team_members(world, lead);
        // The hit pre-pass 0x58F810 tests the
        // rows only while the list is shown and the selected row's sheet flag
        // (+32) is down - `if (!rec[62] || row[32] || rec[32] <= 0)` skips
        // them - so with a hood's sheet up no row takes a press, the same row
        // or another. (The draw 0x46FD00 still paints the rows,
        // the sheet over them.)
        const std::size_t sheet = hood_sheet();
        for (std::size_t r = 0; sheet == SIZE_MAX && r < team.size(); ++r) {
            const std::size_t m = team[r];
            wl.add(kTeamRowId0 + static_cast<int>(r),
                   team_row_rect(ps, static_cast<int>(r)), [this, m, r] {
                       BookState& c = bx_.st;
                       // GU24: L[+40] := id - 121 first, card or not (0x5E5E70 L630).
                       if (c.roster_sel >= 0 &&
                           static_cast<std::size_t>(c.roster_sel) < c.team_row.size())
                           c.team_row[static_cast<std::size_t>(c.roster_sel)] =
                               static_cast<int>(r);
                       // With a job card up the row SETS the
                       // card's person - 0x5B6900(1) writes +11820 = the
                       // row's person every time. With no card it opens the
                       // row's sheet: 0x417AF0(1) sets the row flag (+32),
                       // never clears it (the sheet goes through
                       // 107 below; 0x5E5E70).
                       if (c.order_pending >= 0) {
                           c.order_pref = m;
                           card_crew_cap(c, bx_.app.world);   // 0x5B6900(1)
                       } else if (booked_card_up()) {
                           // BOOK-01: a booked card on show (+11724 with +11828 clear) takes no
                           // person (0x5E5E70).
                           return;
                       } else {
                           // BOOK-01 (GitHub #1): no card: 0x417AF0(1) shows the sheet and puts
                           // the Orders column away (rec +49 := 0, +5206 := 0), so the sheet is
                           // seen whichever column was open.
                           c.team_sel = m;
                           if (c.book_open) {
                               c.book_open = false;
                               c.map_dirty = true;
                           }
                       }
                       bx_.cues.play(UiCue::Click);
                   });
        }
        // With no sheet up the list is shown (rec+62), so
        // 0x58F810 hit-tests 107 too, and 0x5E5E70 case 107 (@0x5E6198)
        // runs 0x417390(1): the list flag and the row's sheet flag go down
        // and, the lieutenant (rec+20) being there, the skills sheet comes up
        // (rec+50 = 1, +5203 = 1: the 103 toggle lit). The recode's list-shown
        // state is this block's; the skills sheet is show_skills.
        if (sheet == SIZE_MAX) {
            const auto& ll = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
            int w = ps.W(24), h = ps.W(24);
            if (ll && 21 < ll->size() && (*ll)[21].w > 0) {
                const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                w = static_cast<int>(static_cast<float>((*ll)[21].w) * sc);
                h = static_cast<int>(static_cast<float>((*ll)[21].h) * sc);
            }
            wl.add(kSheetBackId, WidgetRect{ps.BX(ui::kBWatermark), ps.BY(ui::kBWatermark), w, h},
                   [this] {
                       bx_.st.team_sel = SIZE_MAX;
                       bx_.st.show_skills = true;
                       bx_.cues.play(UiCue::Click);
                   });
        }
        if (const std::size_t m = sheet; m != SIZE_MAX) {
            // Widget 107 'k' (record +5060+1228 = 0x7A5F8C: (49,412),
            // LieutLeft fr21, hit while the list or a sheet is up, 0x58F810):
            // with the row's sheet flag up 0x5E5E70 calls 0x417780(1), which
            // takes the flag down and shows the team list again. Its arm with
            // no sheet up is above.
            {
                const auto& ll = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
                int w = ps.W(24), h = ps.W(24);
                if (ll && 21 < ll->size() && (*ll)[21].w > 0) {
                    const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                    w = static_cast<int>(static_cast<float>((*ll)[21].w) * sc);
                    h = static_cast<int>(static_cast<float>((*ll)[21].h) * sc);
                }
                wl.add(kSheetBackId, WidgetRect{ps.BX(ui::kBWatermark), ps.BY(ui::kBWatermark), w, h},
                       [this] {
                           bx_.st.team_sel = SIZE_MAX;
                           bx_.cues.play(UiCue::Click);
                       });
            }
            const auto hb = [&](int i) { return hood_piece(bx_.app.assets, ps, i); };
            hb(0).add(wl, kHoodBtnId0, [this, m] {
                if (hooks_.demote_member) hooks_.demote_member(m);
                bx_.st.team_sel = SIZE_MAX;
                bx_.cues.play(UiCue::Click);
            });
            hb(1).add(wl, kHoodBtnId0 + 1, [this, m] { confirm_fire(m, false); });
            hb(2).add(wl, kHoodBtnId0 + 2, [this, m] { confirm_fire(m, true); });
            // (lane PAY1): Promote (rec +1586, state +5210) is state 2 while the
            // roster count +312 is 8 (0x5FF5E0): no press.
            if (!promote_full())
                hb(3).add(wl, kHoodBtnId0 + 3, [this, m] {
                    if (hooks_.promote_member) hooks_.promote_member(m);
                    bx_.st.team_sel = SIZE_MAX;
                    bx_.cues.play(UiCue::Click);
                });
            // U13: 'p' (112) toggles the hood clip (0x5E5E70); the old
            // +$5 / -$5 steps (left / right click, the pay_step) are gone.
            hb(4).add(wl, kHoodBtnId0 + 4, [this, m] {
                hood_clip_toggle(bx_, m);
                bx_.cues.play(UiCue::Click);
            });
        }
    }
}

// The book's right-click verbs (the page consumes pointer input while
// open): the card's PAY slot decrements (pay editor; -$5), then the
// MEN spinner decrements ("right click to decrease").
// The part of the map a booked record covers: its area, a Set Up's footprint, or its one building.
std::vector<std::uint8_t> GangPage::booked_selection(const core::Order& o) const {
    const core::World& w = bx_.app.world;
    std::vector<std::uint8_t> sel = selection_of_order(w, static_cast<int>(o.kind), o.area);
    // GAPUI: a booked Set Up's selection is its footprint round the order's mean cell (the row's
    // size from a scratch picker).
    if (o.kind == core::OrderKind::SetUpBusiness && w.grid() && w.econ_state()) {
        SetupPicker scratch;
        if (setup_open(scratch, *w.econ_state(), bx_.wq.economics(), bx_.st.strip_cover) &&
            setup_restore(scratch, o.setup_mode, o.bkind))
            sel = setup_selection_plane(*w.grid(), scratch.size, o.dest_col, o.dest_row);
    }
    if (sel.empty()) sel = one_building(w, o.dest_col, o.dest_row);
    return sel;
}

// The card's Edit (194) and the report's Edit Order (225): 0x5B5340 on booked record `mi` of gang
// `hg`'s week. The record leaves the plan and its card opens with everything it was booked with.
void GangPage::edit_booked(std::size_t hg, std::size_t mi, std::size_t sel_ent) const {
    BookState& clip = bx_.st;
    SimCommands& cmd = bx_.app.cmd;
    const core::World& ew = bx_.app.world;
    const core::CapturedOrder ce = ew.week_plan(hg).entries[mi];
    const core::Order& bo = ce.order;
    // / 0x5B5340: the browse loaded the record's selection
    // (0x5B3440) before Edit's 0x5BA550 -> 0x5BA630 (L63) ran: erase,
    // the 0x4917D0 re-run, the Bomb hand-back, the plane put-back with
    // that selection, the MALE refusal voice (1e).
    const std::vector<std::uint8_t> back_sel = booked_selection(bo);
    const CmdResult rm = cmd.plan_remove(
        {static_cast<std::uint32_t>(hg),
         static_cast<std::uint32_t>(mi)});
    if (rm.ok && ew.grid())
        clip.strip_cover.note_unbooked(
            static_cast<int>(bo.kind), back_sel,
            static_cast<int>(ew.grid()->fine_width()),
            bo.dest_col == 0xFFFF ? clip.target_fc : bo.dest_col,
            bo.dest_row == 0xFFFF ? clip.target_fr : bo.dest_row);
    if (rm.refusal != core::kRefusalNone && bx_.refusal_voice_g)
        bx_.refusal_voice_g(rm.refusal, false);
    arm_job_card(clip, static_cast<int>(bo.kind));
    // 0x5B3440 0x5B6900: the record's assignee
    // (a preferred man still on the team) is the card's preferred
    // man, the team list back up (0x417780(1)); else the row whose
    // sheet is up, as at a verb press.
    {
        const std::size_t u =
            ce.unit_index1 > 0 ? ce.unit_index1 - 1 : SIZE_MAX;
        if (u != SIZE_MAX && u != sel_ent &&
            on_team(ew, sel_ent, u) != SIZE_MAX) {
            clip.order_pref = u;
            clip.team_sel = SIZE_MAX;
        } else {
            clip.order_pref = on_team(ew, sel_ent, clip.team_sel);
            clip.team_sel = SIZE_MAX;
        }
    }
    // 0x5B5340: +5336 / +5344 = the verb's category tab.
    for (int ci = 0; ci < 4; ++ci)
        for (int vi = 0; vi < ui::kVerbCats[ci].count; ++vi)
            if (ui::kVerbCats[ci].verbs[vi].kind ==
                static_cast<std::uint8_t>(bo.kind))
                clip.book_cat = ci;
    clip.target_staged = true;
    clip.map_dirty = true;
    clip.target_fc = bo.dest_col == 0xFFFF
                         ? clip.target_fc
                         : bo.dest_col;
    clip.target_fr = bo.dest_row == 0xFFFF
                         ? clip.target_fr
                         : bo.dest_row;
    clip.target_victim =
        bo.target_index1 > 0
            ? static_cast<std::size_t>(
                  bo.target_index1) -
                  1
            : SIZE_MAX;
    // ORDER-13 (1.6): a keeper or a newspaper is the record's +24 too
    // (0x5B3440): without him the card came back with nobody on it.
    clip.target_place = bo.target_place;
    clip.target_org = bo.target_org;
    clip.opt_priority =
        (bo.flags & core::kOrderAggressive) != 0;
    clip.opt_private =
        (bo.flags & core::kOrderAreaSmall) != 0;
    clip.opt_repeat =
        (bo.flags & core::kOrderWeeklyRepeat) != 0;
    clip.opt_wait =
        (bo.flags & core::kOrderNoDistract) != 0;
    // The card's crew back (0x5B3440 L1118:
    // +11706 = crew - 1), its cap re-derived (0x5B6900), then
    // 0x5B5340 holds it to the cap: crew <= cap + 1.
    clip.opt_crew = std::max<int>(1, bo.crew);
    card_crew_cap(clip, bx_.app.world);
    clamp_staged_crew(clip);
    // U9: the booked level back (0x5B3440's type-5
    // arm prints the record's level caption).
    if (bo.kind == core::OrderKind::AdjustProtection)
        clip.prot_level = std::clamp<int>(bo.money, 0, 4);
    // The Recruit's class back (0x5B3440
    // case 0xF: +12649 = record +32).
    // Unconditionally, the ctor's 16 included
    // (L675); no class is lit in the type strip then.
    // CHOICE: the Clipboard mask for 16 stays the hood
    // one (retail's 0x5BB160 has no arm and leaves the
    // table it had).
    // 0x5AB030 (Edit's map mask by the
    // restored class: 0x1D hood / 0x1A / 0x1B page lists and
    // planes to 0x5AB150) is this restore plus the lit set read
    // through pick_recruit_site_ok(recruit_class).
    if (bo.kind == core::OrderKind::Recruit)
        clip.recruit_class = bo.recruit_class;
    // U9.1: the type picker back on the booked type.
    if (bo.kind == core::OrderKind::SetUpBusiness &&
        bx_.app.world.econ_state() &&
        setup_open(clip.setup, *bx_.app.world.econ_state(),
                   bx_.wq.economics(), clip.strip_cover)) {
        setup_opened(clip);
        setup_restore(clip.setup, bo.setup_mode, bo.bkind);
        if (bo.setup_mode == 2) {
            setup_row_staged(clip, bx_.app.world);
            auto& choices = clip.setup.front;
            for (int i = 0; i < choices.count; ++i)
                if (choices.rows[i].x == bo.front_col &&
                    choices.rows[i].y == bo.front_row) {
                    choices.selected = i;
                    choices.open = false;
                }
        }
    }
    // The card comes back with its
    // territory (0x5B8DC0's bitmap), as it does
    // with its place and options: an edit that
    // changes nothing re-books the same order.
    clip.area_sel_kind = clip.order_pending;
    clip.area_sel = selection_of_order(bx_.app.world,
                                       clip.order_pending, bo.area);
    clip.order_status = "Editing the booked order.";
    bx_.cues.play(UiCue::Click);
}

// (item 1): 0x5B9C00 book mode 1 from the GroupTime check on. A
// refusal (0x4917D0 < 0) removes the record (0x48FAE0), voices the reason
// (0x406875 -> 0x5BBEE0) and returns before the card-close block (+1335 = -1,
// 0x4066E0 -> 0x5B3440), so the card, its target and its options stay up. An
// area kind (7, 12, 15, 18, 19) refused -1 / -2 is trimmed by 0x492E80 first
// and the trimmed area goes into the card's selection +11768 (0x5B0E10 /
// 0x4121D0 for a 40-wide block bitmap, 0x4121D0 for a 200-wide cell one, then
// 0x688BA0), so the next Confirm offers what the team can do.
void GangPage::book_card(std::size_t hg, std::size_t unit, const core::Order& o) const {
    // PLANNING: staged-target orders book into the week plan too (SimCommands'
    // one planning-vs-live routing).
    const bool planned = bx_.app.world.planning();
    const CmdResult booked = bx_.app.cmd.issue_order(
        {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(unit), o});
    if (!booked.ok) {
        card_refused(o, booked);
        return;
    }
    card_booked(hg, o, planned);
}

void GangPage::card_refused(const core::Order& o, const CmdResult& booked) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    // A GroupTime refusal keeps nothing and voices the reason.
    if (booked.refusal != core::kRefusalNone && bx_.refusal_voice)
        bx_.refusal_voice(booked.refusal);
    const int k = static_cast<int>(o.kind);
    if (booked.refusal == core::kRefusalOnlyThisMuch && !booked.area.empty() && world.grid()) {
        clip.area_sel = selection_of_order(world, k, booked.area);
        clip.area_sel_kind = k;
        clip.map_dirty = true;
    }
    clip.order_status = std::string("Refused: ") + core::order_name(o.kind);
    bx_.cues.play(UiCue::Click);
}

std::vector<std::uint8_t> GangPage::card_selection(const core::Order& o) const {
    const BookState& clip = bx_.st;
    const core::World& w = bx_.app.world;
    if (o.kind == core::OrderKind::SetUpBusiness)
        return setup_selection_plane(*w.grid(), clip.setup.size, clip.target_fc, clip.target_fr);
    return clip.area_sel.empty() ? one_building(w, clip.target_fc, clip.target_fr) : clip.area_sel;
}

void GangPage::card_booked(std::size_t hg, const core::Order& o, bool planned) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    // U12 / D5: 0x5B9C00: the booked card's selection leaves its page
    // plane (a Set Up centre leaves +0x10C, 0x5BA250).
    if (world.grid())
        clip.strip_cover.note_booked(
            static_cast<int>(o.kind), card_selection(o),
            static_cast<int>(world.grid()->fine_width()), clip.target_fc, clip.target_fr);
    clip.order_status =
        std::string(planned ? "Planned: " : "Order issued: ") + core::order_name(o.kind);
    // D6: 0x5B9C00 @0x5BA471 = 0x5B3440(R, 0): the browse goes to the new record,
    // the last on the tab's team list (R is appended last).
    if (planned) browse_to_last(hg);
    drop_job_card(clip);
    clip.target_victim = SIZE_MAX;
    clip.target_place = 0;   // econ2: an entity row or none
    clip.map_dirty = true;
    bx_.cues.play(UiCue::Click);
}

void GangPage::browse_to_last(std::size_t hg) const {
    BookState& clip = bx_.st;
    if (clip.roster.empty()) return;
    const std::size_t lt = clip.roster[static_cast<std::size_t>(
        std::clamp(clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
    int n = 0;
    for (const core::CapturedOrder& c : bx_.app.world.week_plan(hg).entries)
        if (plan_entry_is_team(bx_.app.world, c, lt)) ++n;
    if (n > 0) clip.card_idx = n - 1;
}

// 228 Retry Order (0x4AF560 -> 0x5B9A00 -> 0x5B9C00): no card opens. The node's order copy goes into
// the selected lieutenant's book as it is, an accountant's or a lawyer's onto that man's list; an
// order the team already has asks first, a refused one is voiced and leaves the book. The report
// stays up.
void GangPage::retry_order(std::size_t result) const {
    BookState& clip = bx_.st;
    const core::World& w = bx_.app.world;
    const auto& log = w.orders().result_log();
    if (result >= log.size() || !retry_allowed(clip, w, log[result])) return;
    const std::size_t hg = static_cast<std::size_t>(human_gang_idx(w));
    const auto g32 = static_cast<std::uint32_t>(hg);
    const core::Order o = retry_copy(bx_.wq, w, log[result]);
    const bool planned = w.planning();
    const auto refused = [&](const CmdResult& r, bool female_from_unit, std::uint32_t unit1) {
        if (r.refusal != core::kRefusalNone) {
            if (female_from_unit) {
                const auto& all = w.entities().all();
                if (bx_.refusal_voice_g)
                    bx_.refusal_voice_g(r.refusal,
                                        unit1 > 0 && unit1 <= all.size() && person_female(all[unit1 - 1]));
            } else if (bx_.refusal_voice) {
                bx_.refusal_voice(r.refusal);
            }
        }
        clip.order_status = std::string("Refused: ") + core::order_name(o.kind);
        bx_.cues.play(UiCue::Click);
    };
    if (const std::uint32_t s1 = retry_specialist(w, hg, o.kind)) {
        const int cls = law_official_index(o.bkind);
        const CmdResult r =
            o.kind == core::OrderKind::BribeOfficial && cls >= 0
                ? bx_.app.cmd.bribe_official(
                      {g32, static_cast<core::World::BribeTarget>(cls), o.target_index1})
                : bx_.app.cmd.issue_order({g32, s1 - 1, o});
        if (!r.ok) {
            refused(r, true, s1);
            return;
        }
        clip.order_status = std::string(planned ? "Planned: " : "Order issued: ") + core::order_name(o.kind);
        bx_.cues.play(UiCue::Click);
        return;
    }
    const std::size_t lt = clip.roster[static_cast<std::size_t>(clip.roster_sel)];
    const auto kept = [this, hg, o, planned] {
        BookState& c = bx_.st;
        if (const core::CityGrid* g = bx_.app.world.grid())
            c.strip_cover.note_booked(static_cast<int>(o.kind), booked_selection(o),
                                      static_cast<int>(g->fine_width()), o.dest_col, o.dest_row);
        if (planned) browse_to_last(hg);
        c.order_status = std::string(planned ? "Planned: " : "Order issued: ") + core::order_name(o.kind);
        c.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    };
    if (planned && card_order_is_duplicate(w, hg, lt, o)) {
        const CmdResult b = bx_.app.cmd.plan_book_dup({g32, static_cast<std::uint32_t>(lt), o});
        if (b.ok) {
            const std::size_t entry = static_cast<std::size_t>(b.amount);
            clip.dup_entry = entry;
            BookConfirm& cf = bx_.confirm;
            cf = BookConfirm{};
            cf.active = true;
            cf.text = kDuplicateOrderText;
            cf.buttons = 4;
            cf.on_yes = [this, hg, entry, refused, kept] {
                bx_.st.dup_entry = SIZE_MAX;
                const CmdResult r = bx_.app.cmd.plan_gate_booked(
                    {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(entry)});
                if (r.ok) kept();
                else refused(r, false, 0);
            };
            cf.on_no = [this, hg, entry] {
                bx_.st.dup_entry = SIZE_MAX;
                const CmdResult r = bx_.app.cmd.plan_remove(
                    {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(entry)});
                if (r.refusal != core::kRefusalNone && bx_.refusal_voice_g)
                    bx_.refusal_voice_g(r.refusal, false);
                bx_.st.map_dirty = true;
            };
            bx_.cues.play(UiCue::Click);
            return;
        }
    }
    const CmdResult r = bx_.app.cmd.issue_order({g32, static_cast<std::uint32_t>(lt), o});
    if (r.ok) kept();
    else refused(r, false, 0);
}

// 225 Edit Order (0x4AEC50): the lieutenant of that very order comes up and the order itself opens for
// editing (0x4030F8 -> 0x5B5340); the accountant's and the lawyer's open on their own pages.
void GangPage::edit_report_order(std::size_t entry) const {
    BookState& c = bx_.st;
    const core::World& w = bx_.app.world;
    const std::size_t hg = static_cast<std::size_t>(human_gang_idx(w));
    const auto& es = w.week_plan(hg).entries;
    if (entry >= es.size() || hg >= w.gangs().size()) return;
    const std::uint32_t unit1 = es[entry].unit_index1;
    if (unit1 == 0) return;
    const core::GangDef& gd = w.gangs()[hg];
    if (unit1 == gd.accountant_index1 || unit1 == gd.attorney_index1) {
        const core::Order o = es[entry].order;
        // A held man's page has no order card to hold it: the order stays booked.
        if (page_specialist_free(w, unit1 == gd.accountant_index1 ? BookLeft::Accountant : BookLeft::Lawyer))
            bx_.app.cmd.plan_remove({static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(entry)});
        if (unit1 == gd.accountant_index1) accountant_card_restore(bx_, o);
        else lawyer_card_restore(bx_, o);
        bx_.cues.play(UiCue::Click);
        return;
    }
    for (std::size_t i = 0; i < c.roster.size(); ++i) {
        const std::size_t lead = c.roster[i];
        if (!plan_entry_is_team(w, es[entry], lead)) continue;
        c.roster_sel = static_cast<int>(i);
        c.team_sel = SIZE_MAX;
        c.report_tab = -1;
        c.book_open = true;
        int n = 0;
        for (std::size_t k = 0; k < entry; ++k)
            if (plan_entry_is_team(w, es[k], lead)) ++n;
        c.card_idx = n;
        edit_booked(hg, entry, lead);
        return;
    }
    bx_.cues.play(UiCue::Invalid);
}

// 0x5BC030 -> 0x5B9A00 -> 0x5B9C00 with the latch set (skip the walk and the
// append): the gate runs over the entry the press booked.
void GangPage::gate_booked_card(std::size_t hg, std::size_t entry,
                                const core::Order& o) const {
    bx_.st.dup_entry = SIZE_MAX;
    const CmdResult r = bx_.app.cmd.plan_gate_booked(
        {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(entry)});
    if (!r.ok) {
        card_refused(o, r);
        return;
    }
    card_booked(hg, o, true);
}

// 0x5BC040 -> 0x5BA550 -> 0x5BA630 mode 1: erase the record, re-run 0x4917D0,
// hand a surplus Bomb stick back, put the selection back in its plane, voice a refusal
// MALE (`push 0` @0x5BA8A5). Nothing closes: the card, its target and its options stay.
void GangPage::unbook_card(std::size_t hg, std::size_t entry, const core::Order& o) const {
    BookState& clip = bx_.st;
    clip.dup_entry = SIZE_MAX;
    const CmdResult r = bx_.app.cmd.plan_remove(
        {static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(entry)});
    if (r.ok && bx_.app.world.grid())
        clip.strip_cover.note_unbooked(
            static_cast<int>(o.kind), card_selection(o),
            static_cast<int>(bx_.app.world.grid()->fine_width()), clip.target_fc, clip.target_fr);
    if (r.refusal != core::kRefusalNone && bx_.refusal_voice_g)
        bx_.refusal_voice_g(r.refusal, false);
    clip.map_dirty = true;
}

void GangPage::confirm_fire(std::size_t ent, bool kill) const {
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Do you really want to %s %s?",
                  kill ? "kill" : "sack",
                  bx_.wq.member_label(ent, bx_.st.roster).c_str());
    bx_.confirm.active = true;
    bx_.confirm.text = msg;
    bx_.confirm.on_yes = [this, ent, kill]() {
        if (kill) {
            bx_.app.cmd.kill_member({static_cast<std::uint32_t>(ent)});
            bx_.cues.play(UiCue::Message);
        } else {
            bx_.app.cmd.dismiss({static_cast<std::uint32_t>(ent)});
            bx_.cues.play(UiCue::Click);
        }
        bx_.st.team_sel = SIZE_MAX;
    };
    bx_.cues.play(UiCue::Click);
}

bool GangPage::right_click(const PageSpace& ps, float x, float y) const {
    BookState& clip = bx_.st;
    const PageSpace& cps = ps;
    const float click_x = x, click_y = y;
    // (U11.3): the card's Pay button no longer steps -$5 on a right
    // click; its editor is the money clip (106 'j', spinner 161 steps down).
    // U13: nor does the hood sheet's (112 'p', its clip's 163).
    if (clip.order_pending >= 0 && !clip.saveload && !clip.news &&
        clip.left_mode == BookLeft::Gang && clip.book_open) {
        const WidgetRect men = jc_rect(bx_.app.assets, cps, ui::kBJcMen, 103);
        if (ui::point_in_rect(click_x, click_y, men.x, men.y, men.w, men.h)) {
            // 0x5B1600 - one down while the spinner is above 0
            // (crew > 1); no wrap.
            if (clip.opt_crew > 1) {
                --clip.opt_crew;
                bx_.cues.play(UiCue::Click);
            }
            return true;
        }
    }
    return false;
}

void GangPage::draw(const BookPaint& p, float mx, float my) const {
    report_map_sync(bx_);
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] const WorldQueries& wq = bx_.wq;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    [[maybe_unused]] const auto& ui_font = a.ui_font;
    [[maybe_unused]] const auto& tip_font = a.tip_font;
    [[maybe_unused]] const auto& tooltips = a.tooltips;
    [[maybe_unused]] const auto& pal = a.pal;
    [[maybe_unused]] const auto& mg_ll = a.mg_ll;
    [[maybe_unused]] const auto& mg_ll1 = a.mg_ll1;
    [[maybe_unused]] const auto& mg_lr = a.mg_lr;
    [[maybe_unused]] const auto& mg_cb = a.mg_cb;
    [[maybe_unused]] const auto& names_dat = a.names_dat;
    [[maybe_unused]] const Rgba kInk = bx_.inks.ink;
    [[maybe_unused]] const Rgba kInkBlue = bx_.inks.blue;
    [[maybe_unused]] const Rgba kInkRed = bx_.inks.red;
    [[maybe_unused]] const DragPayload& drag = sh_.drag;
    static const Inbox kNoInbox{};
    [[maybe_unused]] const Inbox& inbox = hooks_.inbox ? *hooks_.inbox : kNoInbox;
    const auto clip_portrait = [this](std::size_t ent_idx) -> const assets::Sprite* {
        return hooks_.portrait ? hooks_.portrait(ent_idx) : nullptr;
    };
    const auto bk = [&](const std::optional<assets::SpriteBank>& b)
        -> const std::optional<assets::SpriteBank>& { return p.bk(b); };
    // ---- gang page (left, mode 3) ----
    // PRE-WEEK PLANNING surfaces (week_plan.h contract): the held plan
    // is edited here while World::planning() — booked-order rows with
    // remove chips, per-tab count badges, and the begin-week gate.
    const int plan_hgi = human_gang_idx(world);
    const core::WeekPlan* plan =
        (world.planning() && plan_hgi >= 0)
            ? &world.week_plan(static_cast<std::size_t>(plan_hgi))
            : nullptr;
    // Row label: order verb + destination cell / person-target initial.
    [[maybe_unused]] const auto plan_row_label =
        [&](const core::CapturedOrder& c) -> std::string {
        std::string s = core::order_name(c.order.kind);
        if (c.order.target_index1 > 0) {
            const auto& pall = world.entities().all();
            const std::size_t ti =
                static_cast<std::size_t>(c.order.target_index1) - 1;
            const std::string nm =
                ti < pall.size() ? wq.person_name(pall[ti]) : std::string();
            if (!nm.empty())
                s += std::string(" ") + nm[0] + ".";
        } else if (c.order.dest_col != 0xFFFF) {
            // U1: the rolodex row's target detail is
            // the venue name / street form, never raw cells.
            s += " - " + wq.place_label(c.order.dest_col, c.order.dest_row);
        }
        // The booked card's option letters + crew count (the
        // rolodex readout — P priority, V private, R repeat, W wait).
        std::string opts;
        if (c.order.flags & core::kOrderAggressive) opts += 'P';
        if (c.order.flags & core::kOrderAreaSmall) opts += 'V';
        if (c.order.flags & core::kOrderWeeklyRepeat) opts += 'R';
        if (c.order.flags & core::kOrderNoDistract) opts += 'W';
        if (c.order.crew > 1)
            opts += 'x' + std::to_string(
                              static_cast<unsigned>(c.order.crew));
        if (!opts.empty()) s += " [" + opts + "]";
        return s;
    };
    // `nick' surname, the retail row and job-card form ('Silent'
    // Bassett, capture sweep17_*), from the card's own name source.
    const auto nick_sur = [&](const core::Entity& m) -> std::string {
        std::string fore, nick, sur;   // T1: retail's getters (WorldQueries::person_triple)
        if (!wq.person_triple(m, fore, nick, sur)) return wq.person_name(m);
        if (sur.empty()) sur = fore;
        return nick.empty() ? sur : "'" + nick + "' " + sur;
    };
    p.putB(mg_ll, 30, ui::kBRosterBase);       // roster strip base
    // Roster strip t0 (the retail state model, mgmt spec §2.2 +
    // §4.1): fr30 ships EVERY slot card authored OCCUPIED — a generic
    // hood portrait is baked into the base art. Per-item states: an
    // occupied unselected slot draws NOTHING (the baked card IS the
    // occupied look), the selected slot draws the red-wrap card fr63+i,
    // and an EMPTY slot draws the fr71+i cover plate that hides the
    // baked face. Items are hotspot-authored (fr63 −5,−5 overhang,
    // fr71 +1,0 inset) — put_hot, the original piece-strip draw.
    // The 800 t0 item table is non-uniform — resolve per rung.
    const auto roster_item_xy = [&](int i, int* wx, int* wy) {
        if (ps.hi) {
            *wx = ps.ox + static_cast<int>(ui::kRosterItemX8 * ps.s);
            *wy = ps.oy + static_cast<int>(ui::kRosterItemY8[i] * ps.s);
        } else {
            *wx = ps.X(ui::kRosterItemX6);
            *wy = ps.Y(ui::kRosterItemY6[i]);
        }
    };
    // 0x46FD00 draws NO faces on the tabs: the baked hood of
    // fr30 (and of the red-wrap fr63+i) IS the occupied look. The W-E member
    // portraits were an invention (pale opaque boxes over the art). Every
    // occupied tab carries its 13-state time pie, empty or not (v91[i] != 2).
    const int plan_g = human_gang_idx(world);
    for (std::size_t i = 0; i < 8; ++i) {
        int wx = 0, wy = 0;
        roster_item_xy(static_cast<int>(i), &wx, &wy);
        if (i < clip.roster.size()) {
            if (static_cast<int>(i) == clip.roster_sel)
                p.put_at(mg_ll, 63 + i, wx, wy, true);
            const int t = plan && plan_g >= 0
                              ? world.team_time_used(
                                    static_cast<std::size_t>(plan_g),
                                    clip.roster[i], clip.dup_entry)
                              : 0;
            const ui::B pie{17, ui::kRosterPieY6[i], 22, ui::kRosterPieY8[i]};
            p.put_hotB(mg_ll1,
                       (ps.hi ? 67u : 66u) +
                           static_cast<std::size_t>(ui::card_dial_state(t)),
                       pie);
        } else {
            p.put_at(mg_ll, 71 + i, wx, wy, true);
        }
    }
    // ---- the person card (Team Details Panel) — (rows 2/6/7/8): the AUTHORED plate composition.
    // The
    // fr29 card plate carries the banner strip, the 3-row ruled name
    // box, the portrait pane, the baked hat/revolver/truck icon band,
    // the dial ring and the money box — content prints INTO the baked
    // furniture (the retail composition model; the old floating
    // text/digits on bare paper are gone). Drawn after the category
    // column + spine, the 0x46FD00 record order (the card plate
    // overlays the column's left band).
    // 0x46FD00 L245: the card plate belongs to the "with a person" branch (draws only the
    // two toggles without one).
    if (!clip.roster.empty()) p.putB(mg_ll1, 29, ui::kBCardPlate);
    if (!clip.roster.empty()) {
        const std::size_t ei = clip.roster[static_cast<std::size_t>(
            std::clamp(clip.roster_sel, 0,
                       static_cast<int>(clip.roster.size()) - 1))];
        const core::Entity& e = world.entities().all()[ei];
        // The member portrait, then the photo slip with its baked paperclip
        // over it (0x46FD00). The drag registrar mirrors the
        // portrait rect.
        if (const goc::assets::Sprite* pt = clip_portrait(ei))
            draw_sprite_scaled(out, *pt, ps.BX(ui::kBCardPort),
                               ps.BY(ui::kBCardPort),
                               ps.W(ui::kCardPortS),
                               ps.W(ui::kCardPortS));
        p.put_hotB(mg_ll1, 1, ui::kBCardSlip);
        // TIME DIAL (pieceN fr30+state at the baked ring): "fills
        // with red as the week is allocated" (37); the
        // state reads the team's +0x174 GroupTime share (0x5FF5E0).
        {
            const int used =
                plan ? world.team_time_used(static_cast<std::size_t>(plan_hgi), ei,
                                                      clip.dup_entry)
                     : 0;
            p.putB(mg_ll1,
                 30 + static_cast<std::size_t>(
                          ui::card_dial_state(used)),
                 ui::kBCardDial);
        }
        // Banner = the TEAM name (34: "the team name above the
        // lieutenant's own name"; rec 0x7A5B30). Boss teams carry the
        // gang name; a hood shows his leader's team.
        {
            std::string team;
            std::size_t leader = ei;
            if (!(e.raw_tag == 28 && e.type_index == 31) && e.raw_tag != 31 &&
                e.crew_leader_index1 != 0)
                leader = e.crew_leader_index1 - 1;
            const core::Entity& le = world.entities().all()[leader];
            const int hg3 = human_gang_idx(world);
            // A lieutenant's line is his +352 name (0x687170,
            // "No name" when unset), the edit text while the line holds him.
            const bool line = clip.team_ent != SIZE_MAX && clip.team_ent == leader;
            if (le.raw_tag == 31) {
                if (hg3 >= 0)
                    team = world.gangs()[static_cast<std::size_t>(hg3)]
                               .name;
            } else if (line) {
                team = clip.team_text;
            } else if (le.raw_tag == 28 && le.type_index == 31) {
                team = le.team_name.empty() ? std::string("No name") : le.team_name;
            }
            if (team.empty() && !line && hg3 >= 0)
                team = world.gangs()[static_cast<std::size_t>(hg3)].name;
            p.textB(ui::kBCardBanner, team, kInk);
            // The caret (0x5FA7B0) while the line
            // has the keyboard: flipped every 500 ms of the book clock, a
            // 2-px bar the text's height in its ink at column x - 2 (x 0 at
            // column 0). The recode's old fixed "_" is gone.
            if (line && clip.team_focus) {
                if (clip.clock_ms > clip.team_blink_ms) {
                    clip.team_blink_ms = clip.clock_ms + 500;
                    clip.team_caret_on = !clip.team_caret_on;
                }
                if (clip.team_caret_on && ui_font) {
                    const int cx = ps.BX(ui::kBCardBanner) + team_caret_x(bx_, ps.ts);
                    fill_rect(out, cx, ps.BY(ui::kBCardBanner) + p.text_dy(),
                              std::max(1, static_cast<int>(2.0f * ps.ts)),
                              ui_font->line_height(ps.ts), kInk);
                }
            }
        }
        // The three name rows: first / 'nick' / last (the 0x5FF5E0
        // name triple into the baked ruled box; the nickname from the
        // authored Names.dat pool, the retail card's own quote form).
        // NO rank word and NO location line on the card (rank reads from the roster
        // context, location is map
        // highlight + street grammar elsewhere).
        // (lane PAY1): the name rows (recs +52 / +72 / +92) go to state 2 on the
        // same underpaid flag as the money rows (0x46FD00).
        const Rgba card_ink =
            e.paid_wage() + 20 < static_cast<std::int16_t>(e.wage_demand) ? kInkRed : kInk;
        if (names_dat) {
            std::string fore, nick, sur;   // T1: retail's getters (vt+0x70 / +0x74, 0x461AF0)
            (void)wq.person_triple(e, fore, nick, sur);
            p.textB(ui::kBCardName[0], fore, card_ink);
            if (!nick.empty())
                p.textB(ui::kBCardName[1], "'" + nick + "'", card_ink);
            if (!sur.empty()) p.textB(ui::kBCardName[2], sur, card_ink);
        } else {
            p.textB(ui::kBCardName[0],
                  std::string(e.raw_tag == 31   ? "Boss "
                              : (e.raw_tag == 28 && e.type_index == 31) ? "Lieutenant "
                                                : "Hood ") +
                      std::to_string(clip.roster_sel + 1),
                  card_ink);
        }
        // (lane PAY1): the money plate (rec +144, LL1 fr65) carries the man's own
        // pair, as 0x5FF5E0 fills it: "$%i" of the demand +0x9A into rec +150
        // (0x7A5B56, y 132, the upper row) and of the wage +0x7E into rec +170 (0x7A5B6A,
        // y 146). 0x46FD00 draws both in state 2 (colour 176; the records'
        // colours are 21 / 176 / 176) while the flag +48 = `+0x7E + 20 < +0x9A` is set.
        // The wage is shown as it is, 0 included (the $40 placeholder and the gang
        // ladder model were the recode's).
        p.putB(mg_ll1, 65, ui::kBCardMoneyPlate);
        {
            char m1[16], m2[16];
            std::snprintf(m1, sizeof(m1), "$%d", static_cast<int>(e.wage_demand));
            std::snprintf(m2, sizeof(m2), "$%d", e.paid_wage());
            p.textB(ui::kBCardPay, m1, card_ink);
            p.textB(ui::kBCardDemand, m2, card_ink);
        }
        // Count digits on the baked icon band: hoods in the team /
        // weapons / vehicles. 0x46FD00 reads
        // the TAB person's own stock, not the gang's armoury: the five
        // held-gun dwords +0x184..+0x194 (kinds 0..4; the non-gun kind 5
        // +0x198 is left out) and the count of his car list +0x220 (+0x22C;
        // KIT1: the car entities on his list, World::res_person_vehicles).
        // The Resources card 0x4766B0 reads the same.
        if (mg_ll1) {
            const std::uint32_t t1 = static_cast<std::uint32_t>(ei) + 1;
            long weapons = 0, vehicles = 0;
            for (int k = 0; k < 5; ++k)
                weapons += world.res_person_weapons(t1, k);
            for (int r = 0; r < core::World::kResVehicleRows; ++r)
                vehicles += world.res_person_vehicles(t1, r);
            const assets::SpriteBank& dg = *bk(mg_ll1);
            // (lane PAY1): 0x46FD00 prints the team-row count +32 plus
            // one, the lieutenant himself (PT1.2; the Resources card 0x4766B0
            // L212 prints the same +32 + 1).
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[0]),
                        ps.BY(ui::kBCardDigit[0]), ps.W(18), ps.W(13),
                        ui::team_size(world.entities().all(), ei) + 1,
                        false, ps.s);
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[1]),
                        ps.BY(ui::kBCardDigit[1]), ps.W(18), ps.W(13),
                        weapons, false, ps.s);
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[2]),
                        ps.BY(ui::kBCardDigit[2]), ps.W(18), ps.W(13),
                        vehicles, false, ps.s);
        }
        // Captivity STATE plate (★correction of [MSS] §4.1's
        // "order-book icon pair"): LieutLeft fr28 = face behind bars
        // (arrested/jailed), fr29 = person tied to a chair (kidnapped)
        // — "If any member of the team has been kidnapped or arrested,
        // they are shown as a person tied to a chair or a face behind
        // bars respectively". Empty paper otherwise; the plate
        // is not a button (U3 root cause: it used to be the only
        // orders-mode toggle).
        {
            // 0x601390: the kidnapped bit 0x80000 first (a held captive is in custody too), else 0x80.
            if (hp_kidnapped(world, ei))
                p.putB(mg_ll, 29, ui::kBCaptivity);
            else if (e.arrested || e.custody)
                p.putB(mg_ll, 28, ui::kBCaptivity);
        }
        // Retail prints no status or planning text on this page (no
        // such string in the exe); clip.order_status stays a log value.
        // The selected member's booked entries (indices into the full
        // WeekPlan.entries vector — plan_remove takes these).
        std::vector<std::size_t> plan_mine;
        if (plan) {
            for (std::size_t k = 0; k < plan->entries.size(); ++k)
                if (plan_entry_is_team(world, plan->entries[k], ei))
                    plan_mine.push_back(k);
        }
        {
            // The lower-left plate is ALWAYS the team notepad (fr2 and
            // its dog-ear fr21, 0x46FD00): the team's names (rows
            // +1242, colour 136), or the skill sheet with the crowd button.
            // Orders mode keeps it (capture sweep17_*):
            // the job card sits above it. The authored 800 berths (fr2
            // (44,340), rows (88,359) pitch 16).
            // A report (not Recruit) hides the notepad for its card.
            const bool rolodex =
                clip.report_tab >= 0 && clip.report_tab < 5 && !clip.book_open;
            if (rolodex) {
                const ReportCard rc = report_card(bx_);
                const auto& mg_lwl_ = a.mg_lwl;
                p.put_hotB(a.mg_lwl1, 0, kRepPlate);
                p.put_hotB(mg_lwl_, rc.idx > 0 ? 26u : 44u, kRepPrev);
                p.put_hotB(mg_lwl_, rc.idx + 1 < rc.count ? 24u : 43u, kRepNext);
                if (clip.report_tab == 0)
                    p.put_hotB(mg_lwl_, rc.plan_entry != SIZE_MAX ? 28u : 30u, kRepEdit);
                // 228 Retry Order: state 2 when 0x4AF490 says no.
                if (clip.report_tab == 1) {
                    const bool on = rc.result != SIZE_MAX &&
                                    retry_allowed(clip, world, world.orders().result_log()[rc.result]);
                    p.put_hotB(mg_lwl_, on ? 37u : 39u, kRepRetry);
                }
                // 0x46FD00: the Interrogate card above the rolodex.
                if (rc.told) {
                    p.put_hotB(a.mg_lwl1, 17, kRepTold);
                    if (rc.told_cursor > 0) p.put_hotB(mg_lwl_, 31, kRepToldPrev);
                    if (rc.told_cursor + 1 < rc.told_count) p.put_hotB(mg_lwl_, 34, kRepToldNext);
                    const Rgba c87t = (*a.pal)[87];
                    if (rc.told_person != SIZE_MAX) {
                        if (hooks_.portrait)
                            if (const assets::Sprite* port = hooks_.portrait(rc.told_person))
                                draw_sprite_scaled(out, *port, ps.BX(kRepToldPortrait), ps.BY(kRepToldPortrait),
                                                   ps.W(64), ps.W(64));
                        for (int r = 0; r < 3; ++r)
                            if (!rc.told_rows[static_cast<std::size_t>(r)].empty())
                                p.text_box(kRepToldName[r], 137, 148,
                                           rc.told_rows[static_cast<std::size_t>(r)], c87t);
                    } else {
                        p.text_box(kRepToldPlace, 173, 216, rc.told_rows[0], c87t);
                    }
                }
                // REPORT-02: 0x46FD00 with no portrait: the plate, the sentence broken at
                // the lines' width (0x6A3910, 0x4AEF30; a fourth line is not drawn), and the
                // arrows that lead somewhere.
                if (rc.name_count > 0) {
                    p.put_hotB(a.mg_lwl1, 17, kRepTold);
                    if (rc.name_cursor > 0) p.put_hotB(mg_lwl_, 31, kRepToldPrev);
                    if (rc.name_cursor + 1 < rc.name_count) p.put_hotB(mg_lwl_, 34, kRepToldNext);
                    if (a.ui_font) {
                        const ui::PageMeasure wf{*a.ui_font, ps.hi, ps.s, ps.ts};
                        std::size_t at = 0, end = 0;
                        for (int r = 0; r < 3 && ui::retail_break_6a3910(wf, rc.name_line,
                                                                         ps.hi ? 216 : 173, at, end); ++r) {
                            p.textB(kRepNameRow[r], rc.name_line.substr(at, end - at), (*a.pal)[101]);
                            at = end;
                        }
                    }
                }
                const Rgba c87 = (*a.pal)[87];
                if (rc.person != SIZE_MAX) {
                    if (hooks_.portrait)
                        if (const assets::Sprite* port = hooks_.portrait(rc.person))
                            draw_sprite_scaled(out, *port, ps.BX(kRepPortrait), ps.BY(kRepPortrait),
                                               ps.W(64), ps.W(64));
                    p.put_hotB(mg_ll1, 23, kRepFrame);
                    for (int r = 0; r < 4; ++r)
                        if (!rc.rows[static_cast<std::size_t>(r)].empty())
                            p.text_box(kRepRowB[r], 115, 148, rc.rows[static_cast<std::size_t>(r)], c87);
                    p.put_hotB(mg_lwl_, 40, kRepClose);
                } else {
                    for (int r = 0; r < 5; ++r)
                        if (!rc.rows[static_cast<std::size_t>(r)].empty())
                            p.text_box(kRepRowA[r], r == 4 ? 175 : 168, r == 4 ? 200 : 211,
                                       rc.rows[static_cast<std::size_t>(r)], c87);
                }
            } else {
                p.putB(mg_ll1, 2, ui::kBSquadPlate);
                p.put_hotB(mg_ll, 21, ui::kBWatermark);
            }
            const int sq_y0 = ps.hi ? ui::kBSquadRow0.y8 : ui::kBSquadRow0.y6;
            const int sq_p = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
            // Row helper in WINDOW space over the authored grid (the
            // ROW COORDS below are grid indices, not 640-space ys).
            [[maybe_unused]] const auto sq_text = [&](int col_x, int row, int dy,
                                     const std::string& t, Rgba ink) {
                if (ui_font)
                    ui_font->draw(
                        out, ps.ox + static_cast<int>(col_x * ps.s),
                        ps.oy + p.text_dy() +
                            static_cast<int>((sq_y0 + row * sq_p + dy) * ps.s),
                        t, ink, ps.ts);
            };
            // The skill rows (0x46FD00 and: label records +304 + 24i via
            // 0x407EB9, half-star records +568 + 60i of 0x601E80's count, LL1 fr3 full / fr4 half).
            const auto draw_skill_rows = [&](const core::Entity& who) {
                for (int i = 0; i < 11; ++i) {
                    const ui::B lb{70, static_cast<short>(282 + 13 * i), 88,
                                   static_cast<short>(359 + 16 * i)};
                    p.textB(lb, kSkillNames[i], kInk);
                    const int hs = hp_half_stars(i, hp_skill(who, i));
                    for (int n = 0; n < hs / 2 + (hs & 1); ++n) {
                        const ui::B st{static_cast<short>(166 + 14 * n),
                                       static_cast<short>(278 + 13 * i),
                                       static_cast<short>(202 + 19 * n),
                                       static_cast<short>(358 + 16 * i)};
                        p.put_hotB(mg_ll1, n < hs / 2 ? 3u : 4u, st);
                    }
                }
            };
            if (clip.report_tab >= 0 && !clip.book_open) {
                // Drawn above, on the card.
            } else if (!clip.show_skills) {
                // Rows: colour 136, 181 on the chosen one (+97, 0x46FD00 L481).
                // (lane PAY1): else colour 176, state 2, on the row's underpaid
                // flag +34 (0x5FF5E0: `+0x7E + 20 < +0x9A`; 0x46FD00
                // tests the pick first; rec +1242 = 0x7A5F9A, colours
                // 136 / 181 / 176).
                const std::vector<std::size_t> team = team_members(world, ei);
                const std::size_t picked =
                    clip.order_pending >= 0 ? clip.order_pref : clip.team_sel;
                const int pitch = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
                for (std::size_t r = 0; r < team.size(); ++r) {
                    const int dy = static_cast<int>(r) * pitch;
                    const ui::B row{ui::kBTeamRow0.x6,
                                    static_cast<short>(ui::kBTeamRow0.y6 + dy),
                                    ui::kBTeamRow0.x8,
                                    static_cast<short>(ui::kBTeamRow0.y8 + dy)};
                    const core::Entity& tm = world.entities().all()[team[r]];
                    const bool low =
                        tm.paid_wage() + 20 < static_cast<std::int16_t>(tm.wage_demand);
                    p.textB(row, nick_sur(tm),
                            pal ? (*pal)[team[r] == picked ? 181 : low ? 176 : 136] : kInk);
                }
                // The hood's sheet (0x46FD00).
                if (clip.team_sel != SIZE_MAX && !clip.book_open &&
                    std::find(team.begin(), team.end(), clip.team_sel) != team.end()) {
                    const core::Entity& h = world.entities().all()[clip.team_sel];
                    p.put_hotB(mg_ll1, 54, ui::kBDetailPlate);
                    // (player report 2026-12-05: the skill rows overlap the
                    // team list): 0x46FD00's sheet branch re-emits the plates +1422 and +298 (the
                    // squad plate the team branch draws under its rows, LL1 fr2) before its text
                    //So the team rows are covered and the skills sit on paper.
                    p.putB(mg_ll1, 2, ui::kBSquadPlate);
                    if (const goc::assets::Sprite* pt = clip_portrait(clip.team_sel))
                        draw_sprite_scaled(out, *pt, ps.BX(ui::kBHoodPort),
                                           ps.BY(ui::kBHoodPort),
                                           ps.W(ui::kCardPortS), ps.W(ui::kCardPortS));
                    p.put_hotB(mg_ll1, 1, ui::kBHoodSlip);
                    // (lane PAY1): the sheet draws the team row's own record
                    // (0x46FD00), names and money in state 2 (colour 176) on
                    // its flag +34 = `+0x7E + 20 < +0x9A`: rec +1504 (0x7A60A0, y 244,
                    // the upper row) holds "$%i" of the demand +0x9A, rec +1524
                    // (0x7A60B4, y 258) of the wage +0x7E (0x5FF5E0).
                    // the wage as it is, 0 included (the $40 placeholder is gone).
                    const Rgba hink =
                        h.paid_wage() + 20 < static_cast<std::int16_t>(h.wage_demand) ? kInkRed
                                                                                       : kInk;
                    if (names_dat) {
                        std::string hf, nk, hs;   // T1: retail's getters
                        (void)wq.person_triple(h, hf, nk, hs);
                        p.textB(ui::kBHoodName[0], hf, hink);
                        if (!nk.empty())
                            p.textB(ui::kBHoodName[1], "'" + nk + "'", hink);
                        if (!hs.empty()) p.textB(ui::kBHoodName[2], hs, hink);
                    }
                    p.put_hotB(mg_ll1, 65, ui::kBHoodMoney);
                    p.textB(ui::kBHoodPay, "$" + std::to_string(h.wage_demand), hink);
                    p.textB(ui::kBHoodDemand, "$" + std::to_string(h.paid_wage()), hink);
                    for (int hb = 0; hb < 5; ++hb) {
                        const ui::B& bb = ui::kBHoodBtn[hb];
                        // (lane PAY1): Promote's disabled face (rec +1586 frames
                        // 25 / 26 / 27) at 8 lieutenants (0x5FF5E0).
                        if (hb == 3 && promote_full()) {
                            p.put_hotB(mg_ll, static_cast<std::size_t>(ui::kHoodBtnFr[hb] + 2), bb);
                            continue;
                        }
                        // U13: 'p' reads lit while its clip is open (+5211 = 1,
                        // 0x46FD00 L504).
                        const bool hov = hood_piece(a, ps, hb).over(mx, my) ||
                                         (hb == 4 && clip.pay_clip_hood &&
                                          clip.pay_clip_ent == clip.team_sel);
                        p.put_hotB(mg_ll, static_cast<std::size_t>(ui::kHoodBtnFr[hb] + (hov ? 1 : 0)),
                                   bb);
                    }
                    // GH#1 (player report, 2026-12-03): 0x46FD00 then draws the 11 skill
                    // labels and the hood row's half-star bytes +37..+47 (filled by 0x5FF5E0 L410 /
                    // L478 / L573 from the hood) on the same records as the skill sheet.
                    draw_skill_rows(h);
                }
            } else {
                // The skill sheet (0x46FD00): label rows +304 +
                // 24i, half-star rows of 0x601E80, LL1 fr3 full / fr4 half at
                // (166 + 14n, 278 + 13r) / (202 + 19n, 358 + 16r) (+568 ..).
                draw_skill_rows(e);
            }
        }
        // The Clipboard (0x473150), drawn after the page and before
        // the job card.
        clipboard_draw(bx_, p, mx, my);
        // U9.1: Set Up Business's type picker (0x473A70), after the Clipboard.
        if (clip.setup.open && !clip.setup.front.open) {
            const SetupPicker& sp = clip.setup;
            p.put_hotB(a.mg_cb, 244, ui::kBOrdBackdrop);
            p.put_hotB(a.mg_cb, 254, ui::kBOrdListPlate);
            p.put_hotB(a.mg_cb, 229, kSetupStrip);
            for (int i = 0; i < kSetupCats; ++i) {
                const int st = sp.cat_state[static_cast<std::size_t>(i)];
                if (st == 1) p.put_hotB(a.mg_cb, 230u + static_cast<unsigned>(i), setup_tab_b(i));
                else if (st == 2) p.put_hotB(a.mg_cb, 235u + static_cast<unsigned>(i), setup_tab_b(i));
            }
            const auto over = [&](const WidgetRect& r) {
                return ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h);
            };
            if (setup_can_up(sp))
                p.put_hotB(a.mg_cb,
                           clip.lmb && over(piece_rect(a, ps, a.mg_cb, kSetupUp, 240)) ? 242u : 240u,
                           kSetupUp);
            if (setup_can_down(sp))
                p.put_hotB(a.mg_cb,
                           clip.lmb && over(piece_rect(a, ps, a.mg_cb, kSetupDown, 241)) ? 243u : 241u,
                           kSetupDown);
            if (a.pal) {
                const auto& rows = sp.rows();
                for (int i = 0; i < kSetupRows && sp.scroll + i < static_cast<int>(rows.size()); ++i) {
                    // 0x5420B0: state 1 = pressed on (the id under
                    // the mouse with the button down), 2 = the selection.
                    int ink = 87;
                    if (clip.lmb && over(setup_row_rect(ps, i))) ink = 181;
                    if (sp.sel == sp.scroll + i) ink = 3;
                    p.textB(setup_row_b(i), rows[static_cast<std::size_t>(sp.scroll + i)].name,
                            (*a.pal)[static_cast<std::uint8_t>(ink)]);
                }
            }
            setup_box_paint(bx_, p);   // GAPUI: the type-ahead's edit box
        }
        // ---- the job card (0x4735E0, primary 3). Retail's order panel
        // is this card over the team notepad.
        if (clip.book_open) {
            const bool editing = clip.order_pending >= 0;
            clip.card_idx = std::clamp(
                clip.card_idx, 0,
                std::max(0, static_cast<int>(plan_mine.size()) - 1));
            const bool browsing = !editing && plan && !plan_mine.empty();
            if ((editing || browsing) && a.mg_os1) {
                const auto hov = [&](const ui::B& b, std::size_t fr) {
                    const WidgetRect r = jc_rect(a, ps, b, fr);
                    return ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h);
                };
                // piece3: state 0 normal, 1 lit, 2 disabled.
                const auto piece3 = [&](const ui::B& b, std::size_t f0,
                                        std::size_t f1, std::size_t f2, int st) {
                    p.put_hotB(a.mg_os, st == 2 ? f2 : st == 1 ? f1 : f0, b);
                };
                std::uint32_t card_flags = 0;
                int card_kind = clip.order_pending, crew = clip.opt_crew;
                const core::CapturedOrder* ce =
                    browsing ? &plan->entries[plan_mine[static_cast<std::size_t>(
                                   clip.card_idx)]]
                             : nullptr;
                if (ce) {
                    card_flags = ce->order.flags;
                    card_kind = static_cast<int>(ce->order.kind);
                    crew = ce->order.crew;
                } else {
                    crew = clip.opt_crew;   // Drawn as it stands
                }
                const bool prio = ce ? (card_flags & core::kOrderAggressive) != 0
                                     : clip.opt_priority;
                const bool priv = ce ? (card_flags & core::kOrderAreaSmall) != 0
                                     : clip.opt_private;
                const bool rep = ce ? (card_flags & core::kOrderWeeklyRepeat) != 0
                                    : clip.opt_repeat;
                const bool wait = ce ? (card_flags & core::kOrderNoDistract) != 0
                                     : clip.opt_wait;
                p.put_hotB(a.mg_os1, 3, ui::kBJobCard);
                if (editing)
                    piece3(ui::kBJcCancel, 0, 5, 10,
                           hov(ui::kBJcCancel, 0) ? 1 : 0);
                else
                    piece3(ui::kBJcEdit, 56, 57, 58,
                           hov(ui::kBJcEdit, 56) ? 1 : 0);
                piece3(ui::kBJcPrio, 1, 6, 11, prio ? 1 : 0);
                if (kind_has_public_private(card_kind))
                    piece3(ui::kBJcSpec, 2, 7, 12, priv ? 1 : 0);
                else
                    piece3(ui::kBJcSpec, 93, 94, 95,
                           kind_has_repeat(card_kind) ? (rep ? 1 : 0) : 2);
                piece3(ui::kBJcWait, 3, 8, 13, wait ? 1 : 0);
                if (editing)
                    piece3(ui::kBJcConfirm, 4, 9, 14,
                           !clip.target_staged ||
                                   (card_kind ==
                                        static_cast<int>(core::OrderKind::SetUpBusiness) &&
                                    !setup_ready(clip, world))
                               ? 2
                           : hov(ui::kBJcConfirm, 4) ? 1
                                                     : 0);
                else {
                    const int n = static_cast<int>(plan_mine.size());
                    piece3(ui::kBJcPrev, 47, 49, 51, clip.card_idx > 0 ? 0 : 2);
                    piece3(ui::kBJcNext, 48, 50, 52,
                           clip.card_idx + 1 < n ? 0 : 2);
                }
                p.put_hotB(a.mg_os,
                           103 + static_cast<std::size_t>(std::max(1, crew) - 1),
                           ui::kBJcMen);
                // The four rows (colour 87): the member, the order, the target
                // or the retail prompt (0x5B1D70's per-page switch), the cost.
                int row = 0;
                const auto card_row = [&](const std::string& t) {
                    // The retail text widget (0x4735E0 -> 0x408986): a greedy word
                    // wrap at the record width (178 / 204), nothing truncated (no ".." tail).
                    p.text_box(ui::kBJobLine[row++], ui::kJcTextW6, ui::kJcTextW8, t, kInkBlue);
                };
                card_row(nick_sur(
                    ce && ce->unit_index1 > 0
                        ? world.entities().all()[ce->unit_index1 - 1]
                    : card_pref(clip, world, ei) != SIZE_MAX
                        ? world.entities().all()[clip.order_pref]
                        : e));
                // U9.3: an open Recruit card names its class on line 2
                // (0x5BB4C0 / 0x5B10E0 -> 0x5BB570).
                const bool setup_card =
                    !ce && card_kind == static_cast<int>(core::OrderKind::SetUpBusiness);
                if (!ce && card_kind == static_cast<int>(core::OrderKind::Recruit))
                    card_row(recruit_class_caption(clip.recruit_class));
                else if (setup_card)
                    // U9.1: 0x5B82F0: the type's name once a
                    // site holds, else "Set up business".
                    card_row(clip.setup.kind >= 0 && clip.target_staged ? clip.setup.name
                                                                        : "Set up business");
                else if (ce)
                    // (item 4): a booked Recruit names its class
                    // (0x5B3440 case 0xF), as the open card does.
                    card_row(booked_card_order_line(world, ce->order));
                else
                    card_row(ui::order_ui_name(static_cast<core::OrderKind>(card_kind)));   // 0x5B1D70 L84 -> 0x5AA9B0
                if (ce) {
                    // (item 4): 0x5B3440 refreshes the booked card
                    // through 0x4068A7 -> 0x5B7AD0 (an area kind: "Territory
                    // selected") or 0x5B8920 (a person).
                    const std::string third = booked_card_target_line(wq, ce->order);
                    if (!third.empty()) card_row(third);
                    if (ce->order.kind == core::OrderKind::AdjustProtection) {
                        // U9: +28 is the level here, not a cost (0x5B3440
                        // type 5: the level caption on the fourth line).
                        row = 3;
                        card_row(prot_level_caption(ce->order.money));
                    } else if (ce->order.kind == core::OrderKind::BribePerson &&
                               ce->order.money > 0) {
                        // (lane ORD7): 0x5B8920's "With $%i" for kind 13.
                        row = 3;
                        card_row("With $" + std::to_string(ce->order.money));
                    } else if (ce->order.kind == core::OrderKind::Recruit) {
                        // Case 0xF writes no "Cost" line and record +226
                        // last: "" when classed, "Select type" when not.
                        if (booked_recruit_class(ce->order) == 0) {
                            row = 3;
                            card_row("Select type");
                        }
                    } else if (ce->order.money > 0)
                        card_row("Cost $" + std::to_string(ce->order.money));
                } else if (setup_card) {
                    // U9.1: a site: line 3 "Behind %s" for an illegal type
                    // (0x5B8B90, the front's name) else blank, line 4 "Cost
                    // $%i" (0x5B82F0); no site: "Select location".
                    if (clip.setup.kind >= 0 && clip.target_staged) {
                        // U12: the site is the block centre; the name is its
                        // front's (0x69DAB0 -> +12632 / +12636, game::setup_front;
                        // the booked order carries it at +70 / +72, S37).
                        if (const auto* front = clip.setup.front.picked())
                            card_row("Behind " + wq.cell_place_name(front->x, front->y));
                        row = 3;
                        const std::int32_t q = setup_quote(world, clip.setup, clip.target_fc,
                                                           clip.target_fr);
                        if (q > 0) card_row("Cost $" + std::to_string(q));
                    } else {
                        card_row("Select location");
                    }
                } else if (clip.target_staged) {
                    card_row(ui::area_pick_mode(card_kind) != 0 &&
                                     !clip.area_sel.empty()
                                 ? std::string("Territory selected")
                             : clip.target_victim != SIZE_MAX
                                 ? wq.person_line(clip.target_victim)
                             : card_kind == static_cast<int>(core::OrderKind::BuyPremises)
                                 ? wq.buy_card_label(clip.target_fc, clip.target_fr)
                                 : wq.place_label(clip.target_fc, clip.target_fr));
                    // The staged purchase's price (0x5271C0 quote).
                    if (card_kind ==
                        static_cast<int>(core::OrderKind::BuyPremises)) {
                        const std::int32_t q =
                            wq.buy_quote_at(clip.target_fc, clip.target_fr);
                        if (q != 0) card_row("Cost $" + std::to_string(q));
                    }
                    // U9.4: Donate's amount on the fourth line (0x5B8920
                    // "$%i").
                    if (card_kind == static_cast<int>(core::OrderKind::DeliverMoney)) {
                        const std::int32_t q =
                            wq.donate_quote_at(clip.target_fc, clip.target_fr);
                        if (q > 0) {
                            row = 3;
                            card_row("$" + std::to_string(q));
                        }
                    }
                    // (lane ORD7): Bribe's price on the fourth line (0x5B8920
                    // "With $%i" at record +226 while +12612 is non-zero).
                    if (card_kind == static_cast<int>(core::OrderKind::BribePerson) &&
                        (clip.target_victim != SIZE_MAX || clip.target_place != 0)) {
                        const std::int32_t q =
                            clip.target_victim != SIZE_MAX
                                ? wq.bribe_quote_for(clip.target_victim)
                                : wq.bribe_quote_for_place(clip.target_place, clip.target_org,
                                                           clip.target_fc, clip.target_fr);
                        if (q > 0) {
                            row = 3;
                            card_row("With $" + std::to_string(q));
                        }
                    }
                    // U9: the level caption on the fourth line (0x5B7250 at
                    // the open, 0x5B1600 on each step; record +226).
                    if (card_kind ==
                        static_cast<int>(core::OrderKind::AdjustProtection)) {
                        row = 3;
                        card_row(prot_level_caption(clip.prot_level));
                    }
                } else {
                    // 0x5B1D70's per-page prompt (0x5B6E90 "Select
                    // location" pages 1 3 6 8 12 16 18 20 21; 0x5B6FB0 "Select
                    // person" pages 7 13 17 19 22; 0x5B6DA0 family for the area
                    // pages; page 14 "/ person"; page 11 "/ hood" unless the class
                    // strip asked for the plain one).
                    using OK = core::OrderKind;
                    const char* prompt = "Select location";
                    switch (static_cast<OK>(card_kind)) {
                        case OK::DeliverMoney: case OK::BribePerson: case OK::Kidnap:
                        case OK::AssaultPerson: case OK::KillPerson:
                            prompt = "Select person";
                            break;
                        case OK::IntimidatePerson:
                            prompt = "Select territory / person";
                            break;
                        case OK::Recruit:
                            prompt = clip.recruit_plain_prompt ? "Select territory"
                                                               : "Select territory / hood";
                            break;
                        case OK::Explore: case OK::ExtortBusiness: case OK::Ambush:
                        case OK::CollectProtection: case OK::AdjustProtection:
                        case OK::Patrol:
                            prompt = "Select territory";
                            break;
                        default:
                            break;
                    }
                    card_row(prompt);
                }
                // (0x5BB4C0): an open Recruit card with no class
                // (Edit of a classless record) writes "Select type" on record +226.
                if (!ce && card_kind == static_cast<int>(core::OrderKind::Recruit) &&
                    clip.recruit_class != 26 && clip.recruit_class != 27 &&
                    clip.recruit_class != 29) {
                    row = 3;
                    card_row("Select type");
                }
                // 0x4735E0 L72 (@0x473A55-@0x473A61): the back sheet with
                // its paperclip is drawn LAST, over the four text rows (retail-exact:
                // at 1024 the clip covers the row's opening quote).
                p.putB(a.mg_os1, 2, ui::kBJobSheet);
            }
        }
    }
    // With no lieutenant retail draws nothing else here (0x46FD00): the recode's
    // "No field units" text and the dog-ear watermark (the skill sheet's frame, only drawn inside
    // the person branch, L284) are gone.
    // The five card ACTION buttons (★correction of the
    // [MSS] "skill-tab" label: sack / kill / demote /
    // team-attributes toggle / edit pay). piece3 triplets — the +1
    // frame is the authored lit face (hover/active).
    static const int* const kCardBtnFr = kCardBtnFr0;
    // U17: each button record's tooltip id (gang table +228 / +242 /
    // +256 / +270 / +284, 640 0x7A5BA4..: ids 101 / 102 / 104 / 103 / 106, tips
    // 118 / 119 / 121 / 120 / 123), as Tooltips.dat rows (id - 1): "Sack
    // Lieutenant", "Kill Lieutenant", "Demote Lieutenant", "Lieutenant's Team /
    // Attributes", "Lieutenant's Pay". The recode's own SACK / KILL / ... are gone.
    static const int kCardBtnTipRow[5] = {117, 118, 120, 119, 122};
    int card_btn_hover = -1;
    // The five buttons are drawn and hover-tested only with a person (0x46FD00).
    for (int i = 0; i < 5 && !clip.roster.empty(); ++i) {
        // The authored per-rung berths (the baked white boxes on
        // the card plate: 640 (54+31i,132), 800 (62+39i,165)).
        const ui::B& bb = ui::kBCardBtn[i];
        const int wx = ps.BX(bb), wy = ps.BY(bb);
        const bool hov5 = card_piece(a, ps, i).over(mx, my);   // fr0 + hotspot + mask
        if (hov5) card_btn_hover = i;
        // 'j' reads lit while its clip is open (+5206 = 1, 0x417E40).
        const bool lit5 = hov5 || (i == 3 && clip.show_skills && !clip.book_open) ||
                          (i == 4 && clip.pay_clip_ent != SIZE_MAX && !clip.pay_clip_hood &&
                           clip.pay_clip_spec == 0);
        // Sack / Kill / Demote read disabled (piece3 third frame) while
        // a job card is up (capture sweep17_extort_jobcard vs _business_orders).
        const bool off5 = i < 3 && clip.book_open && clip.order_pending >= 0;
        p.put_at(mg_ll,
               static_cast<std::size_t>(kCardBtnFr0[i] + (off5 ? 2 : lit5 ? 1 : 0)),
               wx, wy, false);
    }
    // The column-toggle button pair (OPEN(b) SETTLED by
    // the authored Tooltips.dat rows 144/145): (243,44) "!" = ORDERS
    // MODE (retail widget 119 — "Click on the Orders button. This
    // changes the Reports Panel to the Orders Panel"); (268,44)
    // = REPORTS (widget 118). 0x46FD00 draws the two records +2012 /
    // +1998 with the column state bytes +5218 / +5217, so each lights
    // while its column is up — the reports face follows the
    // reports column (the orders book closed), no longer the hire /
    // personnel right page.
    // No lieutenant = ORDERS state 2, the dead face fr40 (0x5E6C20; 0x46FD00 L692).
    p.put_hotB(mg_ll, clip.roster.empty() ? 40 : clip.book_open ? 39 : 38, ui::kBTogOrders);
    p.put_hotB(mg_ll, clip.book_open ? 35 : 36, ui::kBTogReports);
    // Hover hints (the curl-hint surface): name the hovered control.
    {
        const char* hint = nullptr;
        std::string hint_owned;
        // U15: the hovered control's id for the book's Tooltip clock (the
        // toggles are widgets 119 / 118; the card buttons and the report
        // tabs take recode keys - only the id's identity matters).
        int hint_id = 0;
        // U17: the anchor 0x58EFD0 hands the tooltip is the panel's
        // +260 / +264, set by the record's hit test: a button record through
        // 0x62A6C0 (thunk 0x4032B0) gives (x + 5, y - 10); a strip through
        // 0x62A940 per its offsTab (case 2: x - 55, y + the table's y offset).
        int ax = 0, ay = 0;
        const auto button_anchor = [&](const ui::B& b) {
            ax = ps.BX(ui::B{static_cast<short>(b.x6 + 5), static_cast<short>(b.y6 - 10),
                             static_cast<short>(b.x8 + 5), static_cast<short>(b.y8 - 10)});
            ay = ps.BY(ui::B{static_cast<short>(b.x6 + 5), static_cast<short>(b.y6 - 10),
                             static_cast<short>(b.x8 + 5), static_cast<short>(b.y8 - 10)});
        };
        const auto row_caption = [&](int row, const char* fallback) {
            const std::size_t r = static_cast<std::size_t>(row);
            hint_owned = r < tooltips.size() && !tooltips[r].empty() ? tooltips[r]
                                                                    : std::string(fallback);
            hint = hint_owned.c_str();
        };
        if (tog_piece(a, ps, true).over(mx, my)) {
            hint_id = 118;
            // The record's authored caption (Tooltips.dat row
            // 144 "Reports"; the old roster-flip hints are gone). U17: record
            // +1998 (0x7A628E: (268,44), id 118, tooltip 145).
            row_caption(ui::kTogReportsTip, "Reports");
            button_anchor(ui::kBTogReports);
        } else if (!clip.roster.empty() && tog_piece(a, ps, false).over(mx, my)) {
            // U17: record +2012 (0x7A629C: (243,44), id 119, tooltip 146 ->
            // Tooltips.dat row 145 "Orders"), whichever column is up.
            row_caption(ui::kTogReportsTip + 1, "Orders");
            hint_id = 119;
            button_anchor(ui::kBTogOrders);
        }
        else if (card_btn_hover >= 0) {
            row_caption(kCardBtnTipRow[card_btn_hover], "");
            hint_id = kTipCardBtnId0 + card_btn_hover;
            button_anchor(ui::kBCardBtn[card_btn_hover]);
        }
        // Reports column: name the hovered tab (the authored
        // Tooltips.dat captions 146-151).
        if (!hint && !clip.book_open && !clip.roster.empty()) {
            for (int t = 0; t < ui::kRepTabs; ++t) {
                const int wx =
                    ps.hi ? ps.ox + static_cast<int>(
                                        (ui::kBCatCol.x8 +
                                         ui::kCatItemX8) *
                                        ps.s)
                          : ps.X(ui::kCatColX + ui::kCatSlotX);
                const int wy =
                    ps.hi ? ps.oy + static_cast<int>(
                                        ui::kRepItemY8[t] * ps.s)
                          : ps.Y(ui::kRepItemY6[t]);
                if (ui::point_in_rect(mx, my, wx, wy, ps.W(34), ps.W(34))) {
                    row_caption(ui::kRepTipBase + t, ui::kRepTabNames[t]);
                    hint_id = kTipRepTabId0 + t;
                    // U17: the strip record +2026 (640 0x7A62AA: (243,44),
                    // offsTab 2, ids 719-724; 800 (307,51)) -> 0x62A940 case 2:
                    // (x - 55, y + the offsTab-2 y offset = the item's y).
                    ax = ps.hi ? ps.ox + static_cast<int>((ui::kBCatCol.x8 - 55) * ps.s)
                               : ps.X(ui::kBCatCol.x6 - 55);
                    ay = wy;
                    break;
                }
            }
        }
        if (hint) {
            // U15: posted to the book's Tooltip clock (1000 ms, ui/tip_clock.h)
            // and drawn by SpreadChrome::draw_overlays when it shows; U17: at
            // the record's anchor, on the 0x42B0B0 surface.
            tip_post(clip, hint_id, ax, ay, hint, BookState::kTipPlate);
        }
    }
}

// The chooser covers the map, so paint it after both pages.
void GangPage::draw_front(const BookPaint& p) const {
    const auto& clip = bx_.st;
    const auto& a = bx_.app.assets;
    const auto& wq = bx_.wq;
    if (clip.setup.front.open && a.pal) {
        const auto& f = clip.setup.front;
        const int mask = f.selected >= 0 ? f.rows[f.selected].highlights : 0;
        p.put_hotB(a.mg_os, 92, kFrontPlate);
        p.put_hotB(a.mg_os, f.selected < 0 ? 61 : f.held == 199 ? 60 : 59, kFrontOK);
        p.put_hotB(a.mg_os, f.held == 200 ? 63 : 62, kFrontCancel);
        int available = 0;
        for (int i = 0; i < f.count; ++i) available |= 1 << f.rows[i].dir;
        for (int dir = 0; dir < 8; ++dir) {
            const int bit = 1 << dir;
            const unsigned frame = (mask & bit) ? 74u : (available & bit) ? 65u : 83u;
            p.put_hotB(a.mg_os, frame + dir, kFrontCells[dir]);
        }
        p.put_hotB(a.mg_os, 73, kFrontCells[8]);
        for (int i = 0; i < f.count; ++i) {
            const auto& row = f.rows[i];
            const auto ink = (*a.pal)[(mask & (1 << row.dir)) ? 3 : 87];
            p.textB(front_name(i), wq.cell_place_name(row.x, row.y), ink);
        }
    }
}

// 0x471280: over whatever right page is up while the gang page is on the left.
void GangPage::draw_report_strip(const BookPaint& p, float mx, float my) const {
    // The report's strip over the right page. Deaths: LieutRight bg
    // 19, lit 20+i, disabled 24+i, the four gangs. Prisoners: bg 10, lit 11+i,
    // disabled 15+i: Interrogate, Assault, Kill, Release (tips 164-167).
    const BookState& rs = bx_.st;
    const AppAssets& ra = bx_.app.assets;
    if (!rs.book_open && rs.left_mode == BookLeft::Gang &&
        (rs.report_tab == 2 || rs.report_tab == 3 || rs.report_tab == 4)) {
        const bool gangs = rs.report_tab != 4;
        p.put_hotB(ra.mg_lr, gangs ? 19u : 10u, kRepStrip);
        if (gangs && gang_tab_row(bx_, 0) != 0) {
            std::array<WidgetRect, 4> tabs{};
            for (std::size_t k = 0; k < tabs.size(); ++k)
                tabs[k] = picture_rect(p, ra.mg_lr, 24u + k, p.ps.BX(kRepStripItem[k]), p.ps.BY(kRepStripItem[k]));
            second_gang_tabs(p, tabs);
        }
        if (gangs) gang_switch_draw(bx_, p, kRepSwitch, mx, my);
        const ReportCard rc = report_card(bx_);
        std::array<bool, 4> on{};
        if (!gangs && rc.abduction != SIZE_MAX)
            on = prisoner_buttons(bx_.app.world.orders().abductions()[rc.abduction]);
        for (int i = 0; i < 4; ++i) {
            const ui::B& b = kRepStripItem[i];
            const bool over = ui::point_in_rect(mx, my, p.ps.BX(b), p.ps.BY(b), p.ps.W(36), p.ps.W(36));
            if (gangs) {
                // 0x4ADD10 / 0x4ADFD0: a colour with no record greys.
                const int row = gang_tab_row(bx_, i);
                bool any = !(rs.report_tab == 2 ? report_deaths(bx_.app.world, row)
                                                : report_seen(bx_.app.world, row)).empty();
                if (!any) p.put_hotB(ra.mg_lr, 24u + static_cast<unsigned>(i), b);
                else if (rs.report_gang == row) put_gang_picture(p, ra.mg_lr, 20u, row, p.ps.BX(b), p.ps.BY(b));
            } else if (!on[static_cast<std::size_t>(i)]) {
                p.put_hotB(ra.mg_lr, 15u + static_cast<unsigned>(i), b);
            } else if (rs.lmb && over) {
                p.put_hotB(ra.mg_lr, 11u + static_cast<unsigned>(i), b);
            }
        }
    }
}

void GangPage::draw_verbs(const BookPaint& p, float mx, float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] const WorldQueries& wq = bx_.wq;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    [[maybe_unused]] const auto& ui_font = a.ui_font;
    [[maybe_unused]] const auto& tip_font = a.tip_font;
    [[maybe_unused]] const auto& tooltips = a.tooltips;
    [[maybe_unused]] const auto& pal = a.pal;
    [[maybe_unused]] const auto& mg_ll = a.mg_ll;
    [[maybe_unused]] const auto& mg_ll1 = a.mg_ll1;
    [[maybe_unused]] const auto& mg_lr = a.mg_lr;
    [[maybe_unused]] const auto& mg_cb = a.mg_cb;
    [[maybe_unused]] const auto& names_dat = a.names_dat;
    [[maybe_unused]] const Rgba kInk = bx_.inks.ink;
    [[maybe_unused]] const Rgba kInkBlue = bx_.inks.blue;
    [[maybe_unused]] const Rgba kInkRed = bx_.inks.red;
    // U13: the hovered verb's id and the anchor 0x62A940 gives an
    // offsTab-3 strip (case 3: x + item width + offs_x + 5, y + offs_y;
    // GL1: StripHit::tip_x, the frState1 frame's width).
    int tip_id = 0, tip_x = 0, tip_y = 0;
    // ---- retail order-VERB picker strip (finisher + this
    // lane's +5344 resolution; ui/verb_picker.h) -------------------
    // ONE of four per-CATEGORY variants at the right-page-common
    // record +286+16k: LieutRight base plate (verb faces baked) +
    // lit run on the armed/pressed slot, offsTab-3 column at
    // (324,43) / (410,51), widget ids 743+i. k = the selected category tab —
    // NOT unit kind (0x5E5E70: ids 729-732 → +5336=+5344=id−729).
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        !clip.roster.empty()) {
        const ui::VerbCat& vc = ui::kVerbCats[clip.book_cat];
        // GL1: the rung's own record + offsTab-3 table (ui::verb_slot_b).
        p.put_hotB(mg_lr, vc.base_fr, ui::kBVerbStrip);
        // GL1: the hover is retail's hit (book/strip_hit.h): the first item
        // whose frState1-sized box holds the point (0x62ACA0).
        const StripHit verb_hit{ps, p.bk(mg_lr), ui::kBVerbStrip, vc.base_fr, vc.lit_fr};
        bool hov_taken = false;
        for (int i = 0; i < vc.count; ++i) {
            const ui::BookVerb& v = vc.verbs[i];
            const ui::B sb = ui::verb_slot_b(ui::kBVerbStrip, i);
            const bool hov = !hov_taken && verb_hit.over_item(sb, mx, my);
            hov_taken = hov_taken || hov;
            // State 1 (lit face, red-ring authored): the armed verb +
            // the pressed slot (LMB held over it). State 0 = the baked
            // base face. State 2 = the parchment cover (vc.cover_fr + i):
            // U12, the Business strip's Set Up / Export per 0x5AB220.
            if (game::strip_item_covered(clip.strip_cover.refresh(bx_.app.world),
                                         clip.book_cat, i))
                p.put_hotB(mg_lr, vc.cover_fr + static_cast<std::size_t>(i), sb);
            else if (clip.order_pending == v.kind || (hov && clip.lmb))
                p.put_hotB(mg_lr, vc.lit_fr + static_cast<std::size_t>(i), sb);
            // U8 (user report: the caption read bare over the map tiles):
            // retail shows a verb's caption as a TOOLTIP on the Tooltip
            // object's own surface (Tooltip_Ctor 0x42AD10 loads the tooltip
            // font; the surface build 0x42B0B0, book_paint draw_tip_surface).
            if (hov) {
                tip_id = kVerbSlotId0 + i;
                tip_x = verb_hit.tip_x(sb);   // 0x62ACA0 case 3: x + w + xoffs + 5
                tip_y = verb_hit.tip_y(sb);
            }
        }
    }
    // U13: 0x58EFD0 hands the hovered id and its anchor to the tooltip
    // (0x42B4C0) every frame; Tooltip_Update 0x42B600 shows it after 1000 ms, at
    // once within 500 ms of the last tip closing, and keeps a left tip up for the
    // same wait (ui/tip_clock.h). The chip clamps to the frame (0x42B600's tail).
    {
        // U15: the one clock of the frame (the posted non-verb hint when no
        // verb is hovered; book_state tip_step).
        const int shown = tip_step(clip, tip_id, tip_x, tip_y);
        const int si = shown - kVerbSlotId0;
        if (shown != 0 && pal && clip.book_open && clip.left_mode == BookLeft::Gang &&
            !clip.roster.empty()) {
            const ui::VerbCat& vc = ui::kVerbCats[clip.book_cat];
            const SprFont* tf = tip_font ? &*tip_font : ui_font ? &*ui_font : nullptr;
            if (tf && si >= 0 && si < vc.count)
                draw_tip_surface(out, *tf, *pal, clip.verb_tip.ax, clip.verb_tip.ay,
                                  verb_caption(vc.verbs[si], tooltips), ps.ts);
        }
    }
    // U9: the right-page pass 0x471280 Adjust Protection's level
    // plate (+12600, set by 0x5B1D70 case 5): the plate, the two buttons
    // (state 2 at an end, 1 while pressed, 0x5B1600) and the level face.
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::AdjustProtection)) {
        const int lvl = std::clamp(clip.prot_level, 0, 4);
        p.put_hotB(mg_ll, 97, kJcPlate);
        const auto btn_state = [&](const ui::B& b, bool up, bool at_end) {
            if (at_end) return 2;
            const WidgetRect r = ll_rect(a, ps, b, lvl_btn_fr(ps, up, 0));
            return clip.lmb && ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h) ? 1 : 0;
        };
        p.put_hotB(mg_ll, lvl_btn_fr(ps, false, btn_state(kJcLvlDown, false, lvl == 0)),
                   kJcLvlDown);
        p.put_hotB(mg_ll, lvl_btn_fr(ps, true, btn_state(kJcLvlUp, true, lvl == 4)),
                   kJcLvlUp);
        p.put_hotB(mg_ll1, static_cast<std::size_t>((ps.hi ? 80 : 79) + lvl), kJcLvlFace);
    }
    // U9.3: Recruit's type strip (0x471280), the class's item lit.
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::Recruit)) {
        p.put_hotB(mg_lr, 114, kRecStrip);
        for (int i = 0; i < 3; ++i)
            if (clip.recruit_class == kRecruitClassOf[i])
                p.put_hotB(mg_lr, 115u + static_cast<unsigned>(i), kRecItem[i]);
    }
    // U9.4: the cost plate (+12609, 0x471280) while a card holds a
    // cost: the plate, the cost in LieutLeft1 $-digits (+540 / +544 / +548,
    // digit 0 = fr5) and the gang's treasury in LawyerRight1 $-digits (+568 /
    // +572 / +576, fr1). Donate sets it with its picked target (0x5B8920 L87).
    std::int32_t plate_cost = 0;
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map && clip.target_staged &&
        clip.order_pending == static_cast<int>(core::OrderKind::DeliverMoney))
        plate_cost = wq.donate_quote_at(clip.target_fc, clip.target_fr);
    // (lane ORD7): Bribe sets it with its picked person (0x5B8920 L41: +12609 = 1).
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map && clip.target_staged &&
        clip.order_pending == static_cast<int>(core::OrderKind::BribePerson) &&
        (clip.target_victim != SIZE_MAX || clip.target_place != 0))
        plate_cost = clip.target_victim != SIZE_MAX
                         ? wq.bribe_quote_for(clip.target_victim)
                         : wq.bribe_quote_for_place(clip.target_place, clip.target_org,
                                                    clip.target_fc, clip.target_fr);
    // U9.1: Set Up's site staged (0x5B82F0: +12609 = 1).
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
        setup_ready(clip, world))
        plate_cost = setup_quote(world, clip.setup, clip.target_fc, clip.target_fr);
    const int hgi = human_gang_idx(world);
    // (U11.3): the money clip (0x471280), on any right page
    // while it is open: plate, spinners (1 while held over), the staged wage, the
    // treasury plate and the treasury.
    if (clip.pay_clip_ent != SIZE_MAX && clip.pay_clip_spec == 0 && hgi >= 0) {
        p.put_hotB(mg_ll, 97, kClipPlate);
        // The pressed face is the latched id's, from the press to the release
        // (0x471280 read +5213 / +5214 / +5215 / +5216).
        const auto spin = [&](const ui::B& b, bool up) {
            const int want = clip.pay_clip_hood ? (up ? kHoodClipUpId : kHoodClipDownId)
                                                : (up ? kPayClipUpId : kPayClipDownId);
            const int s = clip.lmb && !clip.spin_hp && clip.spin_id == want ? 1 : 0;
            p.put_hotB(mg_ll, clip_btn_fr(ps, up, s), b);
        };
        spin(kClipUp, true);
        spin(kClipDown, false);
        if (const auto& d = p.bk(mg_ll1))
            draw_digits(out, *d, 5, ps.BX(kClipWageBox), ps.BY(kClipWageBox),
                        ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(84),
                        ps.hi ? static_cast<int>(23.0f * ps.s) : ps.W(19),
                        clip.pay_clip_value, true, ps.s);
        p.put_hotB(a.mg_lwr1, 0, kClipCashPlate);
        if (const auto& d = p.bk(a.mg_lwr1))
            draw_digits(out, *d, 1, ps.BX(kClipCashBox), ps.BY(kClipCashBox),
                        ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(85),
                        ps.hi ? static_cast<int>(28.0f * ps.s) : ps.W(21),
                        world.gangs()[static_cast<std::size_t>(hgi)].cash, true, ps.s);
    }
    if (plate_cost > 0 && hgi >= 0) {
        p.put_hotB(mg_ll, 97, kJcPlate);
        if (const auto& d = p.bk(mg_ll1))
            draw_digits(out, *d, 5, ps.BX(kJcCostBox), ps.BY(kJcCostBox), ps.W(84),
                        ps.W(19), plate_cost, true, ps.s);
        if (const auto& d = p.bk(a.mg_lwr1))
            draw_digits(out, *d, 1, ps.BX(kJcCashBox), ps.BY(kJcCashBox), ps.W(85),
                        ps.W(21), world.gangs()[static_cast<std::size_t>(hgi)].cash, true,
                        ps.s);
    }
}

}  // namespace goc::game::ui::book
