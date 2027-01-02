#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/gang_page.h"   // FU1: the specialists' clip
#include "game/ui/book/election_report.h"
#include "game/ui/book/hire_page.h"
#include "core/sim/person_identity.h"
#include "game/playing_tables.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/payroll_card.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/int_pips.h"
#include "game/ui/book/strip_hit.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/sim/election.h"   // gapai: campaign_card_cost (0x6C6C60)
#include "game/setup_cover.h"     // police2: employ_police_types (0x5BB630)
#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/sound_events.h"
#include "game/ui/area_band.h"
#include "game/ui/retail_text_break.h"
#include "core/orders/order_results.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/book_map.h"
#include "game/ui/drag_payload.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

namespace {

// The job card page 0x1A builds order kind 0x26.
constexpr int kEmployPoliceKind = static_cast<int>(core::OrderKind::EmployPolice);

// The lawyer's Employ Police card goes down with the map pick it armed.
void drop_area_card(BookState& st) {
    if (st.order_pending == kEmployPoliceKind) drop_job_card(st);
}

// The Employ Police card (0x5B1D70 case 0x1A) with no area picked yet.
void arm_employ_card(BookState& st, const core::World& w) {
    arm_job_card(st, kEmployPoliceKind);
    st.target_staged = false;
    st.area_sel.clear();
    st.area_sel_kind = -1;
    // (lane police2): 0x5E8D70, the first type not dim (state != 2)
    // becomes +14628 (none: type 0); the page open (0x5B1D70 case 0x1A) installs its plane (map_page).
    const game::EmployPoliceTypes ep = game::employ_police_types(w, human_gang_slot(w));
    st.law_type = 0;
    for (int t = 0; t < kLawTypes; ++t)
        if (ep.live[static_cast<std::size_t>(t)]) {
            st.law_type = t;
            break;
        }
}

// ---- records (table +5104 = 0x7A81F8; view7_8_layout) ----
struct LRec {
    B b;
    std::uint16_t f[3];   // normal, lit, disabled
};
// The Crimes sub-panel (+14820): LawyerLeft1 fr0 plate + the five text rows
// +502..+582 (colour 87; help caps 321 Recipient / 322 Order / - / - / 335).
constexpr B kLCrimePlate{36, 255, 43, 322};
constexpr B kLCrimeRow[5] = {{64, 272, 84, 339}, {64, 286, 84, 357},
                             {64, 300, 84, 374}, {64, 314, 84, 391},
                             {64, 328, 84, 409}};
// The pager (+432 / +446): Previous / Next Job Card.
constexpr LRec kLPrev{{258, 320, 312, 392}, {26, 27, 44}};
constexpr LRec kLNext{{258, 358, 312, 451}, {24, 25, 43}};
// The in-court sub-panel (+14821): LawyerLeft1 fr17 + rows +1136 / +1156 /
// +1176 (colour 101) + the person pager 226 / 227 (+1108 / +1122).
constexpr B kLCourtPlate{45, 169, 56, 217};
constexpr B kLCourtRow[3] = {{59, 187, 76, 236}, {59, 200, 76, 252},
                             {59, 213, 76, 268}};
constexpr LRec kLPersPrev{{234, 169, 294, 217}, {31, 32, 33}};
constexpr LRec kLPersNext{{234, 214, 294, 274}, {34, 35, 36}};
// The right-page crime-type strip (rec 0x7A885A = +234 of 0x7A8770 / 800
// 0x7AD54A = +234 of 0x7AD460): t3 at (324,43) / (410,51), LawyerRight base
// fr0, lit fr1+i / dim fr12+i, n = 11. GL1: items at ui::verb_slot_b.
constexpr B kTypeStrip{324, 43, 410, 51};
// Most Wanted (0x475DA0 psL22-103): up to six LieutRight1 fr4 cards.
constexpr int kWantedCards = 6;

WidgetRect lrec_rect(const AppAssets& a, const PageSpace& ps,
                     const std::optional<assets::SpriteBank>& lo,
                     const LRec& r) {
    const auto& bank = book_bank(a, ps.hi, lo);
    int w = 0, h = 0;
    if (bank && r.f[0] < bank->size()) {
        const assets::Sprite& s = (*bank)[r.f[0]];
        w = ps.hi ? static_cast<int>(s.w * ps.s) : ps.W(s.w);
        h = ps.hi ? static_cast<int>(s.h * ps.s) : ps.W(s.h);
    }
    return {ps.BX(r.b), ps.BY(r.b), w, h};
}

// The strip types (caps 342-352: Bribe, Extort, Intimidate, Kidnap, Raid,
// Ambush, Assault, Bomb, Kill, Smash Up, Torch) as recode order kinds.
constexpr core::OrderKind kTypeKinds[kLawTypes] = {
    core::OrderKind::BribePerson,     core::OrderKind::ExtortBusiness,
    core::OrderKind::IntimidatePerson, core::OrderKind::Kidnap,
    core::OrderKind::Raid,            core::OrderKind::Ambush,
    core::OrderKind::AssaultPerson,   core::OrderKind::BombBusiness,
    core::OrderKind::KillPerson,      core::OrderKind::SmashUpBusiness,
    core::OrderKind::TorchBusiness};

}  // namespace

std::uint8_t law_type_order(int t) {
    return (t >= 0 && t < kLawTypes) ? static_cast<std::uint8_t>(kTypeKinds[t])
                                     : 0;
}

int law_order_type(std::uint8_t order_type) {
    for (int t = 0; t < kLawTypes; ++t)
        if (static_cast<std::uint8_t>(kTypeKinds[t]) == order_type) return t;
    return -1;
}

// / 0x6C6740 psL61-70 (@0x6C6888-@0x6C68A3): the per-type lists are the event log's
// order-report nodes, not the police docket: 0x43A580(code) selects the type-0 nodes (the local
// gang's reports, 0x439A50(0)) and keeps those whose order copy's kind byte equals the type's
// code, in insertion order. The log is emptied at Begin (LW1), so in planning it holds last week's
// reported orders of the human gang, finished or failed alike. The sim is parked while the book is
// up, so reading it live equals retail's per-panel snapshot.
std::vector<const core::OrderResult*> LawyerPage::crimes_of_type(int t) const {
    const core::World& w = bx_.app.world;
    const int human = static_cast<int>(human_gang_slot(w));
    std::vector<const core::OrderResult*> out;
    if (t < 0 || t >= kLawTypes) return out;
    for (const core::OrderResult& r : w.orders().result_log())
        if (r.gang == human && r.kind == kTypeKinds[t]) out.push_back(&r);
    return out;
}

// The Legal Proceedings list is retail's node list (0x6C6D00 + 0x6C70A0), built when the
// management screen is entered (0x5FD8A0 -> 0x6C9640) and kept while the book is up. Its query is
// World::lawyer_legal_nodes (police docket, F.B.I. docket, court list; merge rule). The current
// node (+15040) is rewound here and nowhere else: 723's press and the report close leave it.
// (lane LAW2): a convict stays listed until 0x4849C0 removes him - the query keeps the
// crime's gang as his kept faction.
void LawyerPage::snapshot_legal() const {
    const core::World& w = bx_.app.world;
    bx_.st.law_nodes = w.lawyer_legal_nodes(human_gang_slot(w));
    bx_.st.law_node = 0;
    bx_.st.law_map_node = -1;
}

// (lane PAY1): 0x600940 starts the six report bytes +39..+44 at 2 (
// 0x02020202 / 0x0202), then +39 (Most Wanted) := 0 always. With a lawyer (gang +0x48C)
// who is neither held (+37, his +0x84 bit 0x80) nor kidnapped (+38, bit 0x80000), each
// other tab goes live on its own list:
//   +40 Squealers        panel this[2648] || this[2651]: the Clipboard lists 26 / 29
//                         (counts +10592 / +10604; the arrays 0x6C9640 joins).
//                          the lists read the tip marks
//                         (Entity::tip_marks), so the tab lights with a marked man;
//   +41 Crimes            any of the 11 type states (+348..+358) not 2 = a type with
//                         records (crimes_of_type, the recode's per-type lists);
//   +42 Election          the race record's phase byte city +9557 in 1..6
//                         (OrderSystem::Politics::race_phase);
//   +43 Legal Proceedings panel this[3759], the case list's count (legal_cases);
//   +44 Employed Police   panel this[2630] = +10520, the Clipboard list 8 count
//                         (clipboard_payroll_any; the accountant's 721 reads the same).
std::array<int, 6> LawyerPage::report_states() const {
    const core::World& w = bx_.app.world;
    std::array<int, 6> st{0, 2, 2, 2, 2, 2};
    const std::size_t human = human_gang_slot(w);
    const auto& all = w.entities().all();
    const std::uint32_t l1 = human < w.gangs().size() ? w.gangs()[human].attorney_index1 : 0;
    if (l1 == 0 || l1 > all.size()) return st;
    const core::Entity& lp = all[l1 - 1];
    bool kidnapped = false;
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == l1) kidnapped = true;
    if (lp.arrested || lp.custody || kidnapped) return st;
    if (!clipboard_people(bx_, 26).empty() || !clipboard_people(bx_, 29).empty())
        st[kLawRepSquealers] = 0;
    for (int t = 0; t < kLawTypes; ++t)
        if (!crimes_of_type(t).empty()) {
            st[kLawRepCrimes] = 0;
            break;
        }
    const std::uint8_t phase = w.politics().race_phase;
    if (phase >= 1 && phase <= 6) st[kLawRepElection] = 0;
    if (!bx_.st.law_nodes.empty()) st[kLawRepLegal] = 0;   // 0x600940: +15036 != 0
    if (clipboard_payroll_any(bx_)) st[kLawRepPolice] = 0;
    return st;
}

// (player report on 1.5: "you can already go straight or select going on campaign for $14
// from the start of the game"): 0x600940 clears +45..+48 (L163), then with a free lawyer
//   +48 Launch campaign  0 while the gang stands (0x4BCCC0) or the race record's phase byte
//                         city +9557 is 1..4, else 2;
//   +47 Go straight      2 in a match (0x46B540) or while the gate 0x761B00 is <= 0.
// The Orders column cannot be opened without a free lawyer (+5218 := 2), so the other bytes are
// not shown then. CHOICE: in a match both are off, as the match rules refuse both.
std::array<int, 4> LawyerPage::order_states() const {
    const core::World& w = bx_.app.world;
    std::array<int, 4> st{0, 0, 0, 0};
    if (!page_specialist_free(w, BookLeft::Lawyer)) return st;
    const std::size_t human = human_gang_slot(w);
    const std::uint8_t phase = w.politics().race_phase;
    if (w.multiplayer() || (!w.politics().campaigning[human] && (phase < 1 || phase > 4))) st[3] = 2;
    if (w.multiplayer() || w.go_straight_gate(human) != core::World::StraightGate::kOk) st[2] = 2;
    return st;
}

void LawyerPage::hold_states() const {
    BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    // CHOICE: the race is over and its record empty (0x4BD585), so the Election Campaign has nobody left to show.
    if (st.law_report == kLawRepElection && w.politics().race_phase == 0) {
        st.law_report = kLawRepNone;
        if (st.right_mode == BookRight::Court)
            set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Map);
    }
    if (page_specialist_free(w, BookLeft::Lawyer)) return;
    if (st.law_orders) {
        st.law_orders = false;
        st.law_order = -1;
        st.law_pick = -1;
        drop_area_card(st);
    }
    if (!lawyer_retained(w)) st.law_report = kLawRepMostWanted;   // +14786 := 1, +5324 := 0
}

void LawyerPage::open_report(int rep) const {
    BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    // 0x5E8D70: the open report's tab again closes it only with a lawyer.
    if (st.law_report == rep && !lawyer_retained(w)) {
        bx_.cues.play(UiCue::Click);
        return;
    }
    // 0x6C7A90 cases 1 / 5: closing the Squealers / Employed Police report shuts the
    // Clipboard it opened (0x50ED00(0)); a different tab's press closes the old report first.
    const int old = st.law_report;
    st.law_map_node = -1;   // 0x5E8D70 psL273-L276: 0x6C7D50 runs again (re-centres the map)
    if (old == kLawRepSquealers || old == kLawRepPolice) clipboard_close(bx_);
    if (old == kLawRepPolice) payroll_card_hide(st);   // 0x6C7A90 case 5
    // Clicking the open report again closes it (0x6C7A90).
    if (old == rep) {
        st.law_report = kLawRepNone;
        if (rep == kLawRepMostWanted || rep == kLawRepElection)   // cases 0 and 3: setMode(0, 2)
            set_pages(st, bx_.confirm, BookLeft::Lawyer, BookRight::Map,
                      lawyer_retained(w));
        bx_.cues.play(UiCue::Click);
        return;
    }
    // 0x5E9239: the open report closes before the next one opens, so the two that fill right page 8 give the map back.
    if ((old == kLawRepMostWanted || old == kLawRepElection) && st.right_mode == BookRight::Court)
        set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Map);
    st.law_report = rep;
    st.law_idx = 0;
    st.law_person = 0;
    if (rep == kLawRepMostWanted || rep == kLawRepElection) {
        // 719: +14786 = 1; setMode(0, 8). 722: 0x6C91A0, +14940 = 1; setMode(0, 8).
        set_pages(st, bx_.confirm, BookLeft::Lawyer, BookRight::Court);
        st.law_report = rep;
    } else if (rep == kLawRepSquealers || rep == kLawRepPolice) {
        // 0x6C97D0 (720) / 0x5E8D70 psL277-294 (724): the Clipboard masked to the report's
        // list; an empty list shuts it again. Retail's 724 then shows the target map
        // (setMode(0, 4)); 720 changes no page.
        const bool ok = rep == kLawRepSquealers ? clipboard_open_squealers(bx_)
                                                : clipboard_open_payroll(bx_);
        if (!ok) st.law_report = kLawRepNone;
        else if (rep == kLawRepPolice && st.right_mode != BookRight::Map)
            set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Map);
        if (ok) st.law_report = rep;
    } else if (rep == kLawRepCrimes) {
        // 721: +14628 = the first type with records, +14936 = 0.
        st.law_type = 0;
        for (int t = 0; t < kLawTypes; ++t)
            if (!crimes_of_type(t).empty()) {
                st.law_type = t;
                break;
            }
    }
    bx_.cues.play(UiCue::Click);
}

bool lawyer_retained(const core::World& w) {
    if (w.gangs().empty()) return false;
    const std::uint32_t l1 = w.gangs()[human_gang_slot(w)].attorney_index1;
    const auto& all = w.entities().all();
    return l1 > 0 && l1 <= all.size() && all[l1 - 1].alive;
}

bool page_specialist_retained(const core::World& w, BookLeft l) {
    if (l == BookLeft::Lawyer) return lawyer_retained(w);
    if (l != BookLeft::Accountant) return true;
    if (w.gangs().empty()) return false;
    const std::uint32_t a1 = w.gangs()[human_gang_slot(w)].accountant_index1;
    const auto& all = w.entities().all();
    return a1 > 0 && a1 <= all.size() && all[a1 - 1].alive;
}

bool page_specialist_free(const core::World& w, BookLeft l) {
    if (l != BookLeft::Lawyer && l != BookLeft::Accountant) return true;
    if (!page_specialist_retained(w, l)) return false;
    const core::GangDef& g = w.gangs()[human_gang_slot(w)];
    const std::uint32_t i1 = l == BookLeft::Lawyer ? g.attorney_index1 : g.accountant_index1;
    const core::Entity& e = w.entities().all()[i1 - 1];
    if (e.arrested || e.custody) return false;
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == i1) return false;
    return true;
}

// The job card's Confirm (736): the action the old chip ran, through the
// same gates and dialogs. A blocker refuses with the invalid cue and keeps the
// card up; the reason shows on the card's fourth row.
int law_official_index(std::uint8_t cls) {
    static constexpr std::uint8_t kClass[7] = {0x20, 0x21, 21, 22, 0x22, 17, 18};
    for (int i = 0; i < 7; ++i)
        if (kClass[i] == cls) return i;
    return -1;
}

void lawyer_card_restore(const BookContext& bx, const core::Order& o) {
    BookState& st = bx.st;
    const core::World& w = bx.app.world;
    set_pages(st, bx.confirm, BookLeft::Lawyer, BookRight::Map, lawyer_retained(w));
    if (!page_specialist_free(w, BookLeft::Lawyer)) return;
    st.law_orders = true;
    st.law_report = kLawRepNone;
    st.lawyer_status.clear();
    clipboard_close(bx);
    if (o.kind == core::OrderKind::BribeOfficial) {
        st.law_order = 0;
        clipboard_open(bx);
        st.law_pick = law_official_index(o.bkind);
        st.law_pick_ent = o.target_index1 > 0 ? o.target_index1 - 1 : SIZE_MAX;
    } else if (o.kind == core::OrderKind::EmployPolice && w.grid()) {
        st.law_order = 1;
        arm_employ_card(st, w);
        const int fw = static_cast<int>(w.grid()->fine_width());
        std::vector<std::uint8_t> sel = ui::selection_from_area(kEmployPoliceKind, o.area, fw,
                                                                static_cast<int>(w.grid()->fine_height()));
        int c = -1, r = -1;
        if (!sel.empty() && ui::sel_first_0x411f90(sel, fw, c, r)) {
            st.area_sel = std::move(sel);
            st.area_sel_kind = kEmployPoliceKind;
            st.target_fc = c;
            st.target_fr = r;
            st.target_staged = true;
        }
    }
    st.map_dirty = true;
}

void LawyerPage::confirm_order() const {
    using BT = core::World::BribeTarget;
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const auto human32 = static_cast<std::uint32_t>(human);
    // 0x5BBEE0's speaker is the LAWYER (his +0x28 bit 0), not the leader.
    const auto refuse_voice = [&](int reason) {
        if (reason == core::kRefusalNone || !bx_.refusal_voice_g) return;
        const std::uint32_t l1 =
            human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
        const auto& all = world.entities().all();
        bx_.refusal_voice_g(reason, l1 > 0 && l1 <= all.size() && person_female(all[l1 - 1]));
    };
    const auto done = [this] {
        if (bx_.st.law_order == 0) clipboard_close(bx_);   // the Bribe card's list goes with it
        bx_.st.law_order = -1;
        bx_.st.law_pick = -1;
        drop_area_card(bx_.st);
    };
    switch (st.law_order) {
        case 0: {
            static constexpr BT kOfficials[7] = {BT::Mayor,   BT::Chief,     BT::Judge,
                                                 BT::DA,      BT::FbiHead,   BT::Constable,
                                                 BT::Investigator};
            if (st.law_pick < 0) {
                bx_.cues.play(UiCue::Invalid);
                return;
            }
            // (lane LAW2): the card books the lawyer's kind-41 order (0x5B8DC0 case
            // 0x19); he walks to the official, who answers then (0x75F940). World rule.
            const CmdResult r = bx_.app.cmd.bribe_official(
                {human32, kOfficials[st.law_pick],
                 st.law_pick_ent != SIZE_MAX ? static_cast<std::uint32_t>(st.law_pick_ent) + 1 : 0u});
            // A refusal is voice only (0x5BBEE0 prints nothing); the card stays up.
            st.lawyer_status.clear();
            if (!r.ok) refuse_voice(r.refusal);
            bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
            if (r.ok) done();
            return;
        }
        case 1: {
            // 0x5B8DC0 case 0x1A builds a fresh record of
            // kind 0x26 and copies the picked cells block-reduced into OTGT
            // +0x24; the lawyer runs it (0x75FFF0, whose ring search fills the
            // officer, +28). No pick, no order ("Select territory").
            const std::uint32_t law1 =
                human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
            const bool picked = st.order_pending == kEmployPoliceKind && st.target_staged &&
                                st.area_sel_kind == kEmployPoliceKind &&
                                !st.area_sel.empty() && world.grid();
            if (!picked || law1 == 0 || law1 > world.entities().all().size()) {
                bx_.cues.play(UiCue::Invalid);
                return;
            }
            core::Order o;
            o.kind = core::OrderKind::EmployPolice;
            o.area = ui::area_from_selection(
                kEmployPoliceKind, st.area_sel,
                static_cast<int>(world.grid()->fine_width()),
                static_cast<int>(world.grid()->fine_height()));
            const CmdResult r = bx_.app.cmd.issue_order({human32, law1 - 1, o});
            st.lawyer_status.clear();   // Voice only (0x5BBEE0 prints nothing)
            if (!r.ok) refuse_voice(r.refusal);
            bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
            if (r.ok) done();
            return;
        }
        case 2:
            // Go Straight / Resume Crime (82; codes 30 / 27).
            if (world.politics().straight[human]) {
                bx_.app.cmd.resume_crime({human32});
                bx_.cues.play(UiCue::Click);
                done();
            } else if (const char* b = world.go_straight_blocker(human)) {
                st.lawyer_status = b;
                bx_.cues.play(UiCue::Invalid);
            } else {
                // 0x5B8DC0 case 0x1B files the order (kind 39) and asks nothing; the
                // question box here was the recode's.
                const bool ok = bx_.app.cmd.go_straight({human32}).ok;
                bx_.cues.play(ok ? UiCue::Message : UiCue::Invalid);
                if (ok) done();
            }
            return;
        case 3:
            // Run for Office / Withdraw (codes 29 / 28).
            if (world.politics().campaigning[human]) {
                bx_.app.cmd.withdraw_campaign({human32});
                bx_.cues.play(UiCue::Click);
                done();
            } else if (const char* b = world.run_for_office_blocker(human)) {
                st.lawyer_status = b;
                bx_.cues.play(UiCue::Invalid);
            } else {
                // Case 0x1C (kind 40), likewise. No entry fee exists.
                const bool ok = bx_.app.cmd.run_for_office({human32}).ok;
                bx_.cues.play(ok ? UiCue::Message : UiCue::Invalid);
                if (ok) done();
            }
            return;
        default:
            return;
    }
}

void LawyerPage::layout(const PageSpace& ps, WidgetList& wl) const {
    hold_states();
    BookState& so = bx_.st;
    // The job card is painted over the Clipboard (draw_card runs
    // after clipboard_draw), so its Cancel / Confirm take the press ahead of
    // the Clipboard's plate - the gang page's order. Behind the plate the
    // Bribe Officials card (the one that opens the Clipboard) had no Confirm.
    if (so.law_orders && so.law_order >= 0) {
        const auto btn = [&](const ui::B& b, std::size_t fr) -> WidgetRect {
            const auto& bank = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_os);
            int w = ps.W(27), h = ps.W(27);
            if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
                const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                w = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
                h = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
            }
            return {ps.BX(b), ps.BY(b), w, h};
        };
        wl.add(kLawCancelId, btn(ui::kBJcCancel, 0), [this] {
            if (bx_.st.law_order == 0) clipboard_close(bx_);
            bx_.st.law_order = -1;
            bx_.st.law_pick = -1;
            drop_area_card(bx_.st);
            bx_.cues.play(UiCue::Click);
        });
        wl.add(kLawConfirmId, btn(ui::kBJcConfirm, 4), [this] { confirm_order(); });
    }
    clipboard_layout(bx_, ps, wl, press_x_);   // 0x5E8D70 hosts it on page 8
    // ---- 0x475570 / 0x5E8D70: the header buttons, the column toggles,
    // then the Orders column (its job card's buttons are laid out above) ----
    const core::World& wo = bx_.app.world;
    const std::size_t lhuman = human_gang_slot(wo);
    const std::uint32_t law1o =
        lhuman < wo.gangs().size() ? wo.gangs()[lhuman].attorney_index1 : 0;
    if (law1o > 0 && law1o <= wo.entities().all().size() &&
        wo.entities().all()[law1o - 1].alive) {
        const std::size_t ent = law1o - 1;
        const auto fire = [this, ent](bool kill) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Do you really want to %s %s?",
                          kill ? "kill" : "sack",
                          bx_.wq.person_nick_sur(ent).c_str());
            bx_.confirm.active = true;
            bx_.confirm.text = msg;
            bx_.confirm.on_yes = [this, ent, kill]() {
                if (kill)
                    bx_.app.cmd.kill_member({static_cast<std::uint32_t>(ent)});
                else
                    bx_.app.cmd.dismiss({static_cast<std::uint32_t>(ent)});
                // 0x682290 / 0x6821F0: both end in setMode(3, 2).
                set_pages(bx_.st, bx_.confirm, BookLeft::Gang, BookRight::Map, true);
                bx_.cues.play(UiCue::Click);
            };
            bx_.cues.play(UiCue::Click);
        };
        // The record's fr0 (6 / 9 / 18) at record + hotspot, plus its mask (0x591450).
        const auto cb = [&](int i) {
            static constexpr std::size_t kFr[3] = {6, 9, 18};
            return ll_btn(bx_.app.assets, ps, ui::kBCardBtn[i], kFr[i]);
        };
        cb(0).add(wl, kLawSackId, [fire] { fire(false); });
        if (page_specialist_free(wo, BookLeft::Lawyer))   // a held man: +5202 := 2 (0x6011B0 L19)
            cb(1).add(wl, kLawKillId, [fire] { fire(true); });
        // FU1: 'j' (0x5E8D70 case 'j') opens / shuts the money clip on the lawyer
        // (0x4182C0 / 0x417300 -> 0x6803C0, the wage). The recode's +$5 step is gone.
        cb(2).add(wl, kLawPayId, [this] {
            bx_.cues.play(UiCue::Click);   // 0x407798
            spec_clip_toggle(bx_, 2);
        });
        spec_clip_layout(bx_, ps, wl);
    }
    // 0x475570 draws the two toggles with a lawyer only, and Orders is state 2
    // while he is held (0x6011B0 L14): no press then.
    if (lawyer_retained(wo))
        tog_piece(bx_.app.assets, ps, true).add(wl, kLawTogReportsId, [this] {
            BookState& c = bx_.st;
            if (c.law_orders) {   // 0x5E8D70 case 118
                if (c.law_order == 0) clipboard_close(bx_);
                c.law_orders = false;
                c.law_order = -1;
                c.law_pick = -1;
                c.law_report = -1;
                drop_area_card(c);
            }
            bx_.cues.play(UiCue::Click);
        });
    if (page_specialist_free(wo, BookLeft::Lawyer))
        tog_piece(bx_.app.assets, ps, false).add(wl, kLawTogOrdersId, [this] {
            BookState& c = bx_.st;
            const bool closing = !c.law_orders && c.law_report >= 0;
            if (closing) open_report(c.law_report);   // 0x6C7A90: the open report closes (its click)
            else bx_.cues.play(UiCue::Click);
            c.law_report = c.law_orders ? c.law_report : -1;
            c.law_orders = true;
        });
    // 'm' the officer card's button (+5096 +652, while +14559; 0x591450
    // tests it before the column strips).
    payroll_card_layout(bx_, ps, wl);
    if (so.law_orders) {
        const std::array<int, 4> os = order_states();
        for (int i = 0; i < 4; ++i) {
            const WidgetRect at = ps.hi ? grid_widget(ps, ui::kBCatCol.x8 + ui::kCatItemX8, ui::kRepItemY8[i], 34, 34)
                                        : page_widget(ps, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[i], 34, 34);
            if (os[static_cast<std::size_t>(i)] == 2) {   // a state-2 icon takes no press; it has its caption (0x62ACA0)
                wl.add(kLawOrderId0 + i, at).live = false;
                continue;
            }
            wl.add(kLawOrderId0 + i, at,
                   [this, i] {
                       BookState& c = bx_.st;
                       c.law_order = c.law_order == i ? -1 : i;
                       c.law_pick = -1;
                       // gapai: page 28 (Launch campaign, not yet standing) quotes 0x6C6C60 at the
                       // open (0x5B1D70 case 0x1C); page 29 (Withdraw) writes no cost.
                       {
                           const core::World& w = bx_.app.world;
                           const std::size_t hs = human_gang_slot(w);
                           c.law_cost = c.law_order == 3 && w.grid() && hs < w.gangs().size() &&
                                                !w.politics().campaigning[hs]
                                            ? core::election::campaign_card_cost(*w.grid(), hs)
                                            : 0;
                       }
                       c.lawyer_status.clear();
                       bx_.cues.play(UiCue::Click);
                       // Bribe Officials (kind 25) picks its target on the
                       // Clipboard's Dignitaries (0x6C97D0, 0x5BC170 table 12901).
                       clipboard_close(bx_);
                       if (c.law_order == 0) clipboard_open(bx_);
                       // 730 opens job card page 0x1A
                       // (0x5E8D70 -> 0x407680 = 0x5B1D70 case 0x1A),
                       // whose 0x5B6DA0 sends the map children op 0x409: the
                       // cell pick, mode 3 ("Select territory"). Any other
                       // card, or the same one again, takes it down.
                       if (c.law_order == 1)
                           arm_employ_card(c, bx_.app.world);
                       else
                           drop_area_card(c);
                   });
        }
    }
    // ---- the Reports strip (ids 719-724; the click arms of
    // 0x5E8D70 psL235-297). Squealers and Employed Police
    // open the Clipboard; the Election Campaign is book/election_report.
    const AppAssets& a = bx_.app.assets;
    BookState& st = bx_.st;
    // (lane PAY1): a state-2 tab takes no press; it has its caption (0x62ACA0 writes it first).
    const std::array<int, 6> rs = report_states();
    for (int rep = 0; rep < ui::kRepTabs && !st.law_orders; ++rep) {
        const WidgetRect at = ps.hi ? grid_widget(ps, ui::kBCatCol.x8 + ui::kCatItemX8, ui::kRepItemY8[rep], 34, 34)
                                    : page_widget(ps, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[rep], 34, 34);
        if (rs[static_cast<std::size_t>(rep)] == 2)
            wl.add(kLawReportId0 + rep, at).live = false;
        else
            wl.add(kLawReportId0 + rep, at, [this, rep] { open_report(rep); });
    }
    // The pager 223 / 224 (release 0x5E9640 psL48-80): Legal Proceedings
    // steps the case node, Crimes steps +14936 (0x6C8650 / 0x6C8680).
    const bool crimes = st.law_report == kLawRepCrimes;
    const bool legal = st.law_report == kLawRepLegal;
    if (crimes || legal) {
        const int n = crimes ? static_cast<int>(crimes_of_type(st.law_type).size())
                             : static_cast<int>(st.law_nodes.size());
        int& pos = crimes ? bx_.st.law_idx : bx_.st.law_node;
        if (n > 0 && pos > 0)
            wl.add(kLawPrevId, lrec_rect(a, ps, a.mg_lwl, kLPrev), [this, &pos] {
                --pos;
                bx_.st.law_person = 0;
                bx_.cues.play(UiCue::Click);
            });
        if (n > 0 && pos < n - 1)
            wl.add(kLawNextId, lrec_rect(a, ps, a.mg_lwl, kLNext), [this, &pos] {
                ++pos;
                bx_.st.law_person = 0;
                bx_.cues.play(UiCue::Click);
            });
    }
    // The in-court person pager 226 / 227 (0x6C86F0 / 0x6C8700 ->
    // 0x6C8570): 226 off at index 0, 227 at count - 1; it walks ALL of the
    // crime's suspects (count +0x0C, array +0x10).
    if (legal) {
        if (st.law_node >= 0 && st.law_node < static_cast<int>(st.law_nodes.size()) &&
            st.law_nodes[static_cast<std::size_t>(st.law_node)].state == 3) {
            const core::World& w = bx_.app.world;
            const core::CrimeEvent* cr = nullptr;
            for (const core::CrimeEvent& k : w.justice().crimes())
                if (k.serial ==
                    st.law_nodes[static_cast<std::size_t>(st.law_node)].crime_serial) {
                    cr = &k;
                    break;
                }
            const int np = cr ? static_cast<int>(cr->suspects.size()) : 0;
            if (np > 0 && st.law_person > 0)
                wl.add(kLawPersPrevId, lrec_rect(a, ps, a.mg_lwl, kLPersPrev),
                       [this] {
                           --bx_.st.law_person;
                           bx_.cues.play(UiCue::Click);
                       });
            if (np > 0 && st.law_person < np - 1)
                wl.add(kLawPersNextId, lrec_rect(a, ps, a.mg_lwl, kLPersNext),
                       [this] {
                           ++bx_.st.law_person;
                           bx_.cues.play(UiCue::Click);
                       });
        }
    }
    // The right-page crime-type strip 743-753 (psL357-376): a type with
    // records relights the strip and restarts the Crimes list at 0.
    // GL1: retail's strip hit (book/strip_hit.h; 0x58FE00 -> 0x40569B ->
    // 0x62ACA0 with the +14632 states): the LawyerRight fr0 plate, the fr1 lit
    // face's size; a dim type (state 2, fr12+i) is a dead hit (11).
    // (lane police2): the strip is also up while the Employ Police card is open
    // (+5344 == 0, 0x471280 with the +14632 states of 0x5BB630); a type click then
    // re-installs the card's plane (0x5E8D70 -> 0x5BBAA0, map_page reads law_type).
    const bool ep_card = st.order_pending == kEmployPoliceKind;
    if (crimes || ep_card) {
        const StripHit type_hit{ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_lwr),
                                kTypeStrip, 0, 1};
        const game::EmployPoliceTypes ep =
            ep_card ? game::employ_police_types(bx_.app.world, human_gang_slot(bx_.app.world))
                    : game::EmployPoliceTypes{};
        for (int t = 0; t < kLawTypes; ++t) {
            const WidgetRect r = type_hit.item(ui::verb_slot_b(kTypeStrip, t));
            const bool dim = ep_card ? !ep.live[static_cast<std::size_t>(t)]
                                     : crimes_of_type(t).empty();
            if (dim) {   // dim fr12+i
                wl.add(kLawTypeId0 + t, r).live = false;
                continue;
            }
            wl.add(kLawTypeId0 + t, r,
                   [this, t, ep_card] {
                       // 0x5E8D70 psL357-378: the current type only plays the click
                       // (0x407798); another type restarts the list, or with the Employ
                       // Police card up (+5336 == 26) re-installs its plane (0x5BBAA0).
                       if (bx_.st.law_type != t) {
                           bx_.st.law_type = t;
                           // 0x5E8D70 -> 0x5BBAA0 sends the
                           // selected 0x1000 plane to both map views. The
                           // City Plan caches its pixels until invalidated.
                           if (ep_card) bx_.st.map_dirty = true;
                           else bx_.st.law_idx = 0;
                       }
                       bx_.cues.play(UiCue::Click);
                   });
        }
    }
}

// The body below is the spread's draw verbatim (the report panels
// replace the recode's exposure block and member rows); the preamble binds
// its names to this page's context.
void LawyerPage::draw(const BookPaint& p) const {
    hold_states();
    const core::World& world = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    BookState& clip = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& mg_lwl1 = bx_.app.assets.mg_lwl1;
    // ---- lawyer page (left, mode 8; 0x475570, table +5104) ----
    // The header block from its records, the two column strips, the job
    // card. The old text buttons and status lines were the recode's.
    const std::size_t human = human_gang_slot(world);
    const auto& all = world.entities().all();
    const auto& a8 = bx_.app.assets;
    const std::uint32_t law1 =
        human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
    const bool has_lawyer =
        law1 > 0 && law1 <= all.size() && all[law1 - 1].alive;
    p.put_hotB(a8.mg_ll1, ps.hi ? 85u : 84u, ui::kBCardPlate);
    // (player report on 1.5: "the empty chair isn't showing"): 0x475570 without a
    // lawyer one picture, the accountant table's +32 (AcctLeft1 fr3), and neither the dial nor the
    // two column toggles.
    if (!has_lawyer) p.putB(a8.mg_al1, 3, ui::kBCardPort);
    const bool law_free = page_specialist_free(world, BookLeft::Lawyer);
    if (has_lawyer) {
        const std::size_t le = law1 - 1;
        const core::Entity& lp = all[le];
        // held, the bars (+32 = LL fr28) over the portrait; kidnapped, +38 = LL fr29 alone.
        // 0x600940: the kidnapped bit 0x80000 first (a held captive is in custody too), else 0x80.
        const bool jailed = (lp.arrested || lp.custody) && !hp_kidnapped(world, le);
        if (jailed || law_free)
            if (const assets::Sprite* pt = portrait_ ? portrait_(le) : nullptr)
                draw_sprite_scaled(out, *pt, ps.BX(ui::kBCardPort), ps.BY(ui::kBCardPort),
                                   ps.W(ui::kCardPortS), ps.W(ui::kCardPortS));
        if (law_free)
            p.put_hotB(a8.mg_ll1, 1, ui::kBCardSlip);
        else
            p.putB(a8.mg_ll, jailed ? 28 : 29, ui::kBCardPort);
        const int state = ui::card_dial_state(world.lawyer_time_used(human), world.week_time() * 60);
        p.put_hotB(a8.mg_ll1, 30u + static_cast<std::size_t>(state), ui::kBCardDial);
        // (lane PAY1): 0x600940 fills the card from the lawyer's own
        // pair: "$%i" of the wage +0x7E into rec +178 (0x7A82AA, y 146) and of the
        // demand +0x9A into rec +158 (0x7A8296, y 132, the upper row); the flag +28 =
        // `+0x7E + 20 < +0x9A`. 0x475570 draws the three name rows and both
        // money rows in state 2 on it (the records' colours 101 / 177 / 3), as the
        // accountant card does. The wage is shown as it is (the $40 placeholder and
        // the wage printed twice were the recode's).
        const int lwage = lp.paid_wage();
        const int ldemand = static_cast<std::int16_t>(lp.wage_demand);
        const Rgba c101 = (*a8.pal)[lwage + 20 < ldemand ? 3 : 101];
        if (const data::NamesDat* pools = playing_names(world, a8)) {
            core::PersonName pn;   // T1: retail's getters (person_identity.h)
            (void)core::person_name_parts(pools, lp, pn);
            p.textB(ui::kBCardName[0], pn.first, c101);
            if (!pn.nick.empty()) p.textB(ui::kBCardName[1], "'" + pn.nick + "'", c101);
            if (!pn.sur.empty()) p.textB(ui::kBCardName[2], pn.sur, c101);
        }
        p.put_hotB(a8.mg_ll1, 65, ui::kBCardMoneyPlate);
        p.textB(ui::kBCardPay, "$" + std::to_string(ldemand), c101);
        p.textB(ui::kBCardDemand, "$" + std::to_string(lwage), c101);
        p.put_hotB(a8.mg_ll, 6, ui::kBCardBtn[0]);
        p.put_hotB(a8.mg_ll, law_free ? 9u : 11u, ui::kBCardBtn[1]);
        // FU1: 'j' lit (its piece's second frame) while the clip is open (+5206 = 1).
        p.put_hotB(a8.mg_ll, clip.pay_clip_spec == 2 && clip.pay_clip_ent == le ? 19u : 18u,
                   ui::kBCardBtn[2]);
        // 0x475570 the card's car digit (@0x4758DC: 1 while the lawyer's car
        // slot +0xEC is not 0, the car on his list, whether he sits in it or not; the accountant
        // page draws it the same way) and the Intelligence
        // pips (+240 / +270 records, count from +14612).
        if (a8.mg_ll1)
            draw_digits(out, *p.bk(a8.mg_ll1), 43, ps.BX(ui::kBCardDigit[2]),
                        ps.BY(ui::kBCardDigit[2]), ps.W(18), ps.W(13),
                        lp.gang >= 0 && !world.car_list(static_cast<std::size_t>(lp.gang),
                                                        static_cast<std::uint32_t>(le) + 1).empty() ? 1 : 0,
                        false, ps.s);
        draw_int_pips(p, a8.mg_ll1, lp.intelligence);
    }
    // ---- the Reports strip (LawyerLeft fr0 at the gang column
    // berth; the open report's lit face fr2+i) ----
    const auto& mg_lwl = bx_.app.assets.mg_lwl;
    p.put_hotB(mg_lwl, clip.law_orders ? 1 : 0, ui::kBCatCol);
    if (has_lawyer) {
        p.put_hotB(a8.mg_ll, !law_free ? 40u : clip.law_orders ? 39u : 38u, ui::kBTogOrders);
        p.put_hotB(a8.mg_ll, clip.law_orders ? 35 : 36, ui::kBTogReports);
    }
    // The strip record +352 (0x7A8358 at 640: LawyerLeft base fr1, lit fr14+i, dim fr19+i, n 4,
    // ids 729-732; 0x7AD048 at 800: the same with dim fr18+i, that sheet has one lit face less).
    if (clip.law_orders) {
        const std::array<int, 4> os = order_states();
        for (std::size_t i = 0; i < os.size(); ++i) {
            if (os[i] != 2) continue;
            if (ps.hi)
                p.put_at(mg_lwl, 18 + i,
                         ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                         ps.oy + static_cast<int>(ui::kRepItemY8[i] * ps.s), true);
            else
                p.put_hot(mg_lwl, 19 + i, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[i]);
        }
    }
    if (clip.law_orders && clip.law_order >= 0) {
        const auto ord = static_cast<std::size_t>(clip.law_order);
        if (ps.hi)
            p.put_at(mg_lwl, 14 + ord,
                     ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                     ps.oy + static_cast<int>(ui::kRepItemY8[ord] * ps.s), true);
        else
            p.put_hot(mg_lwl, 14 + ord, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[ord]);
    }
    // (lane PAY1): the strip record +336 (0x7A8348: t2, LawyerLeft base fr0, lit
    // fr2+i, dim fr8+i, n 6, ids 719-724) draws a state-2 tab's dim face.
    if (!clip.law_orders) {
        const std::array<int, 6> rs = report_states();
        for (std::size_t rep = 0; rep < rs.size(); ++rep) {
            if (rs[rep] != 2) continue;
            if (ps.hi)
                p.put_at(mg_lwl, 8 + rep,
                         ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                         ps.oy + static_cast<int>(ui::kRepItemY8[rep] * ps.s), true);
            else
                p.put_hot(mg_lwl, 8 + rep, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[rep]);
        }
    }
    if (!clip.law_orders && clip.law_report >= 0) {
        const auto rep = static_cast<std::size_t>(clip.law_report);
        if (ps.hi)
            p.put_at(mg_lwl, 2 + rep,
                     ps.BX(ui::kBCatCol) +
                         static_cast<int>(ui::kCatItemX8 * ps.s),
                     ps.oy + static_cast<int>(ui::kRepItemY8[rep] * ps.s),
                     true);
        else
            p.put_hot(mg_lwl, 2 + rep, ui::kCatColX + ui::kCatSlotX,
                      ui::kRepItemY6[rep]);
    }
    const auto& pal = *bx_.app.assets.pal;
    const Rgba kCol87 = pal[87], kCol101 = pal[101];
    // At the frame's own offset: at 800 the two dim pieces of the knob (fr43 / fr44, 12 px wide) carry (12, 0) and
    // (12, 16), the 640 sheet's are all 0.
    const auto pager = [&](const LRec& r, bool on) {
        p.put_hotB(mg_lwl, r.f[on ? 0 : 2], r.b);
    };
    if (clip.law_report != kLawRepLegal && clip.law_map_node != -1) {
        clip.law_map_node = -1;   // 0x6C7A90 case 4: the report close clears the overlay
        clip.law_hl.clear();
        clip.map_dirty = true;
    }
    if (clip.law_orders) {
        // The report plates give way to the Orders column.
    } else if (clip.law_report == kLawRepCrimes) {
        // The Crimes sub-panel (+14820; 0x6C7CB0 -> 0x6C8710): row 1 = the reporting man, row 2
        // the order. Owns the remaining rows (the order copy's risk byte, cost, target).
        p.putB(mg_lwl1, 0, kLCrimePlate);
        const auto recs = crimes_of_type(clip.law_type);
        const int n = static_cast<int>(recs.size());
        if (clip.law_idx >= n) clip.law_idx = n > 0 ? n - 1 : 0;
        if (n > 0) {
            const core::OrderResult& c = *recs[static_cast<std::size_t>(clip.law_idx)];
            std::string who;
            if (c.reporter_index1 > 0 && c.reporter_index1 <= all.size())
                who = wq.person_line(c.reporter_index1 - 1);   // 0x6C8710: "%s %s"
            p.textB(kLCrimeRow[0], who, kCol87);
            p.textB(kLCrimeRow[1], ui::order_ui_name(c.kind), kCol87);   // 0x5AA9B0 via 0x6C8710 ("Order: " prefix is)
        }
        pager(kLPrev, n > 0 && clip.law_idx > 0);
        pager(kLNext, n > 0 && clip.law_idx < n - 1);
    } else if (clip.law_report == kLawRepElection) {
        draw_election_report(bx_, p, true);   // 0x475570 from 0x475AF0; the others on right page 8
    } else if (clip.law_report == kLawRepLegal) {
        // Legal Proceedings (0x6C7D50 psL40-210): states 0/1/2 print one
        // line; in court the Judge / Attorney / person rows + the status.
        p.putB(mg_lwl1, 0, kLCrimePlate);
        const std::vector<core::LegalNode>& cs = clip.law_nodes;
        const int n = static_cast<int>(cs.size());
        if (clip.law_node >= n) clip.law_node = n > 0 ? n - 1 : 0;
        if (n > 0) {
            const core::World& w = bx_.app.world;
            const core::LegalNode& nd = cs[static_cast<std::size_t>(clip.law_node)];
            const core::CrimeEvent* cr = nullptr;
            for (const core::CrimeEvent& k : w.justice().crimes())
                if (k.serial == nd.crime_serial) {
                    cr = &k;
                    break;
                }
            // 0x595CC0 for the names, 0x596160 for the crime.
            // Map part: 0x6C81D0 / 0x6C7D50 psL151-L198 run per node change: the
            // overlay is cleared, a state 0-2 node's merged bitmap is assigned to +0x2DF8, and
            // the map is centred on the crime cell (the victim's when it is unset), unless the
            // cell is type 2 and unknown to the local gang. The two rungs centre as 0x50F050
            // does for one building (Rooftop at the cell, City Plan at its block).
            if (clip.law_map_node != clip.law_node || clip.law_map_serial != nd.crime_serial) {
                clip.law_map_node = clip.law_node;
                clip.law_map_serial = nd.crime_serial;
                clip.law_hl.clear();
                const core::CityGrid* grid = w.grid();
                if (grid) {
                    const int fw = static_cast<int>(grid->fine_width());
                    const int fh = static_cast<int>(grid->fine_height());
                    const std::size_t human_g = human_gang_slot(w);
                    const auto known_ok = [&](int col, int row) -> const core::Cell* {
                        if (col < 0 || col == 0xFFFF || row < 0 || row == 0xFFFF) return nullptr;
                        const core::Cell* c = grid->at(static_cast<std::uint32_t>(col),
                                                       static_cast<std::uint32_t>(row));
                        if (!c) return nullptr;
                        return (static_cast<std::int8_t>(c->type) != 2 ||
                                c->known_to(static_cast<int>(human_g)))
                                   ? c
                                   : nullptr;
                    };
                    if (nd.state < 3 && !nd.merged_cells.empty()) {
                        clip.law_hl.assign(static_cast<std::size_t>(fw) * fh, 0);
                        for (const auto& [mc, mr] : nd.merged_cells)
                            if (mc >= 0 && mr >= 0 && mc < fw && mr < fh)
                                clip.law_hl[static_cast<std::size_t>(mr) * fw + mc] = 1;
                    }
                    if (cr) {
                        int col = cr->col, row = cr->row;
                        const auto& ents = w.entities().all();
                        if (col == 0xFFFF && cr->victim_index1 > 0 &&
                            cr->victim_index1 <= ents.size()) {
                            col = ents[cr->victim_index1 - 1].fine_col;
                            row = ents[cr->victim_index1 - 1].fine_row;
                        }
                        if (known_ok(col, row)) {
                            if (clip.map_zoom >= ui::kBookMapRoofLevel) {
                                clip.map_cx = ui::book_cell_world(col);
                                clip.map_cy = ui::book_cell_world(row);
                            } else {
                                clip.map_cx = ui::book_cell_world(5 * (col / 5) + 2);
                                clip.map_cy = ui::book_cell_world(5 * (row / 5) + 2);
                            }
                        }
                    }
                }
                clip.map_dirty = true;
            }
            const std::string nm = w.lawyer_person_name(nd.person1);
            const std::string agency = nd.agency == 1 ? "the FBI" : "the police";
            const std::string crime = w.lawyer_crime_text(cr);
            std::string line;
            std::string status;
            if (nd.state == 0) {
                line = nm + " wanted by " + agency + " for " + crime;
            } else if (nd.state == 1) {
                line = nm + " arrested by " + agency + " for " + crime;
            } else if (nd.state == 2) {
                line = agency + " have dropped the case against " + nm + " for " + crime;
                // 0x595E50 psL79: a-z, 0xE0-0xF6 and 0xF8-0xFE upcase (not std::toupper).
                const auto u = static_cast<unsigned char>(line[0]);
                if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
                    (u >= 0xF8 && u <= 0xFE))
                    line[0] = static_cast<char>(u - 32);
            } else {
                line = "For " + crime + ".";
                // 0x6C7D50 psL114-L150: case byte 0 picks the status; byte 0 == 3 switches on
                // the verdict byte; any other value leaves the "For %s." buffer, which then
                // prints in row 5.
                static constexpr const char* kStatus[3] = {
                    "Status: Interrogating", "Status: Part read",
                    "Status: Adjourned"};
                static constexpr const char* kVerdict[4] = {
                    "Status: No verdict", "Verdict: Not guilty",
                    "Verdict: Guilty", "Status: Case dropped"};
                int cs0 = -1, vb = -1;
                if (nd.court_idx >= 0 &&
                    nd.court_idx < static_cast<int>(w.justice().court_cases().size())) {
                    const core::CourtCase& cc =
                        w.justice().court_cases()[static_cast<std::size_t>(nd.court_idx)];
                    cs0 = cc.state;
                    vb = cc.verdict;
                }
                if (cs0 >= 0 && cs0 < 3) status = kStatus[cs0];
                else if (cs0 == 3 && vb >= 0 && vb < 4) status = kVerdict[vb];
                else status = line;
                // The in-court sub-panel (+14821): the person pager over all suspects.
                p.putB(mg_lwl1, 17, kLCourtPlate);
                const int np = cr ? static_cast<int>(cr->suspects.size()) : 0;
                if (clip.law_person >= np) clip.law_person = np > 0 ? np - 1 : 0;
                if (np > 0)
                    p.textB(kLCourtRow[0],
                            w.lawyer_person_name(
                                cr->suspects[static_cast<std::size_t>(clip.law_person)], false),
                            kCol101);
                if (cr && cr->judge_index1 != 0)
                    p.textB(kLCourtRow[1], "Judge: " + w.lawyer_person_name(cr->judge_index1),
                            kCol101);
                if (cr && cr->attorney_index1 != 0)
                    p.textB(kLCourtRow[2],
                            "Attorney: " + w.lawyer_person_name(cr->attorney_index1), kCol101);
                p.putB(mg_lwl, kLPersPrev.f[np > 0 && clip.law_person > 0 ? 0 : 2],
                       kLPersPrev.b);
                p.putB(mg_lwl,
                       kLPersNext.f[np > 0 && clip.law_person < np - 1 ? 0 : 2],
                       kLPersNext.b);
            }
            // 0x6C8350 -> 0x6A3910 / 0x6A31E0 at the page font (640: TextFont, 168;
            // 800 / 1024: Interface\800 Font, 211 - row 1's w for every line), at most five rows
            // with the rest cleared; the status then always replaces row 5 (psL114-150).
            // Each row is cut to its record's width (rows 1-4 168 / 211, row 5 175 / 200).
            if (bx_.app.assets.ui_font) {
                const ui::PageMeasure wf{*bx_.app.assets.ui_font, ps.hi, ps.s, ps.ts};
                std::array<std::string, 5> rows =
                    ui::lawyer_rows_6c8350(wf, line, ps.hi ? 211 : 168);
                if (!status.empty()) rows[4] = status;
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    std::string t = rows[i];
                    const int cap = i == 4 ? (ps.hi ? 200 : 175) : (ps.hi ? 211 : 168);
                    while (!t.empty() && wf(t) > cap) t.pop_back();
                    if (!t.empty()) p.textB(kLCrimeRow[i], t, kCol87);
                }
            }
        }
        pager(kLPrev, n > 0 && clip.law_node > 0);
        pager(kLNext, n > 0 && clip.law_node < n - 1);
    }
    // The officer card (+14559; 0x475570 over the accountant
    // table's records).
    payroll_card_draw(bx_, p, portrait_);
}

// The card goes over the Clipboard (0x473150, then 0x4735E0), so the
// screen draws it after the page, the spine and the plate.
void LawyerPage::draw_card(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const BookState& clip = bx_.st;
    const auto& a8 = bx_.app.assets;
    const WorldQueries& wq = bx_.wq;
    const std::size_t human = human_gang_slot(world);
    const auto& all = world.entities().all();
    const std::uint32_t law1 =
        human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
    const bool has_lawyer = law1 > 0 && law1 <= all.size() && all[law1 - 1].alive;
    // The job card (0x4735E0, primary 8): the plate, Cancel / Confirm, the rows.
    if (clip.law_orders && clip.law_order >= 0) {
        const auto& os = a8.mg_os;
        p.put_hotB(a8.mg_os1, 3, ui::kBJobCard);
        p.put_hotB(os, 0, ui::kBJcCancel);
        const bool area_picked = clip.order_pending == kEmployPoliceKind &&
                                 clip.target_staged && !clip.area_sel.empty();
        const bool ready = clip.law_order == 1   ? area_picked
                           : clip.law_order == 0 ? clip.law_pick >= 0
                                                 : true;
        p.put_hotB(os, ready ? 4u : 14u, ui::kBJcConfirm);
        p.putB(a8.mg_os1, 2, ui::kBJobSheet);
        // The card title is 0x5AA9B0's page text (0x5B1D70 L84): Bribe 25, Employ police
        // 26, Go straight 27 / Resume crime 30, Launch campaign 28 / Withdraw from campaign 29.
        const Rgba c87 = (*a8.pal)[87];
        const bool stra = world.politics().straight[human];
        const bool camp = world.politics().campaigning[human];
        std::string nm;
        if (has_lawyer) nm = wq.person_nick_sur(law1 - 1);
        p.textB(ui::kBJobLine[0], nm, c87);
        p.textB(ui::kBJobLine[1],
                ui::job_page_name(clip.law_order == 2 && stra   ? 30
                                  : clip.law_order == 3 && camp ? 29
                                                                : 25 + clip.law_order),
                c87);
        if (clip.law_order == 0) {
            // 0x5B8920: the target row is "%s %s", the person's two names.
            std::string first, nick, sur;
            std::string who;
            if (clip.law_pick >= 0) {
                const auto& ents = world.entities().all();
                if (clip.law_pick_ent != SIZE_MAX && clip.law_pick_ent < ents.size()) {
                    if (wq.person_triple(ents[clip.law_pick_ent], first, nick, sur))
                        who = first + " " + sur;
                } else if (world.official_name(clip.law_pick == kClipOfficialMayor
                                                   ? core::World::kOfficialMayor
                                               : clip.law_pick == kClipOfficialChief
                                                   ? core::World::kOfficialPoliceChief
                                                   : core::World::kOfficialFbiHead,
                                               first, sur)) {
                    who = first + " " + sur;
                }
            } else {
                who = "Select person";
            }
            p.textB(ui::kBJobLine[2], who, c87);
        } else if (clip.law_order == 1) {
            // 0x5B6DA0 at the open: "Select territory" (+11716); the gang
            // card's reading once cells are picked. 0x5B8920 writes no cost
            // row for page 0x1A.
            p.textB(ui::kBJobLine[2], area_picked ? "Territory selected" : "Select territory",
                    c87);
        }
        if (!clip.lawyer_status.empty()) {
            p.textB(ui::kBJobLine[3], clip.lawyer_status, c87);
        } else if (clip.law_order == 3 && !camp) {
            // gapai: 0x5B1D70 case 0x1C: "Cost $%i" (+12612, 0x6C6C60) on record +226.
            p.textB(ui::kBJobLine[3], "Cost $" + std::to_string(clip.law_cost), c87);
        } else if (clip.law_order == 0 && clip.law_pick >= 0) {
            using BT = core::World::BribeTarget;
            static constexpr BT kWho[7] = {BT::Mayor, BT::Chief,     BT::Judge,       BT::DA,
                                           BT::FbiHead, BT::Constable, BT::Investigator};
            // 0x5B8920 L80: "With $%i", the person's quote vt+0x64 (on the picked
            // official's own resistance and case).
            const std::uint32_t ent1 = clip.law_pick_ent != SIZE_MAX
                                           ? static_cast<std::uint32_t>(clip.law_pick_ent) + 1
                                           : 0u;
            p.textB(ui::kBJobLine[3],
                    "With $" + std::to_string(world.bribe_official_quote(human, kWho[clip.law_pick],
                                                                         ent1)),
                    c87);
        }
    }
}

void LawyerPage::draw_type_strip(const BookPaint& p) const {
    const BookState& st = bx_.st;
    if (st.left_mode != BookLeft::Lawyer) return;
    // (lane police2): 0x471280, the Employ Police card's strip
    // (+5344 != -1) with the 0x5BB630 states +14632: dim fr12+t (state 2), the current type lit
    // fr1+t (state 1, 0x629B10). The Crimes strip draws after it.
    if (st.order_pending == kEmployPoliceKind) {
        const auto& lwr = bx_.app.assets.mg_lwr;
        const game::EmployPoliceTypes ep =
            game::employ_police_types(bx_.app.world, human_gang_slot(bx_.app.world));
        p.put_hotB(lwr, 0, kTypeStrip);
        for (int t = 0; t < kLawTypes; ++t) {
            const ui::B sb = ui::verb_slot_b(kTypeStrip, t);
            const auto ut = static_cast<std::size_t>(t);
            if (!ep.live[ut]) p.put_hotB(lwr, 12 + ut, sb);
            else if (t == st.law_type) p.put_hotB(lwr, 1 + ut, sb);
        }
    }
    if (st.law_report != kLawRepCrimes) return;
    // 0x471280 psL75-81: the base plate and the types without records dimmed (fr12+t).
    // +14924 holds only 0 and 2 (0x6C6740 psL55-67) and 0x629B10 draws lit only for
    // state 1, so the selected type is never drawn lit in the Crimes report.
    const auto& mg_lwr = bx_.app.assets.mg_lwr;
    p.put_hotB(mg_lwr, 0, kTypeStrip);
    for (int t = 0; t < kLawTypes; ++t) {
        const ui::B sb = ui::verb_slot_b(kTypeStrip, t);
        const auto ut = static_cast<std::size_t>(t);
        if (crimes_of_type(t).empty()) p.put_hotB(mg_lwr, 12 + ut, sb);
    }
}

}  // namespace goc::game::ui::book