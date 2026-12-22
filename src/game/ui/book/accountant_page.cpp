#include "game/ui/book/clipboard_panel.h"
#include "core/sim/person_identity.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/int_pips.h"
#include "game/ui/book/payroll_card.h"

#include "game/ui/book/gang_page.h"   // FU1: the specialists' clip

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/spr_font.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

namespace {

// The 0x4747C0 records the page draws beyond the shared card berths
// (ui::kBCard*), as dual 640/800 berths read from the shipped .data tables
// 0x7A8A68 (640) / 0x7AD758 (800).
constexpr B kBAcctHeader{45, 38, 56, 48};       // +22 LL1 fr84 (800 fr85)
constexpr B kBAcctPortrait{47, 62, 59, 73};     // rect +28 (64x64 head)
constexpr B kBAcctNoFace{47, 62, 59, 73};       // +32 AcctLeft1 fr3
constexpr B kBAcctOverlay{47, 62, 59, 73};      // +38 LL fr28 / +44 LL fr29
constexpr B kBAcctFrame{37, 58, 43, 69};        // +56 LL1 fr1
// Panel C, Tax Evasion (+666 / +724 plates, the WEEK label + value rows,
// the "Not Covered" header + amount, the +730 close button).
constexpr B kBTaxPlate{44, 184, 57, 225};       // AcctLeft1 fr2
constexpr B kBTaxRows{55, 228, 70, 280};        // AcctLeft1 fr0
constexpr short kTaxRowY6[8] = {231, 258, 283, 309, 335, 361, 387, 413};
constexpr short kTaxRowY8[8] = {279, 314, 347, 381, 415, 449, 483, 517};
constexpr short kTaxLabelX6 = 57, kTaxLabelX8 = 75;
constexpr short kTaxValueX6 = 148, kTaxValueX8 = 189;
constexpr B kBTaxHeader{57, 198, 75, 239};      // "Not Covered"
constexpr B kBTaxAmount{57, 211, 75, 257};
constexpr B kBTaxClose{234, 426, 298, 530};     // AcctLeft fr17 21x22
// Panel D, Audit (+1238 backdrop, three AcctLeft1 fr1 boxes, labels,
// values, L's portrait / frame / names / location / wage).
constexpr B kBAudPlate{44, 168, 45, 210};       // LL1 fr19
constexpr B kBAudBox[3] = {{53, 294, 68, 358}, {53, 333, 68, 422},
                           {53, 372, 68, 486}};
constexpr B kBAudLabel[3] = {{55, 297, 72, 362}, {55, 336, 72, 425},
                             {55, 375, 72, 490}};
constexpr B kBAudValue[3] = {{146, 309, 184, 385}, {146, 348, 184, 449},
                             {146, 387, 184, 513}};
constexpr B kBAudPortrait{47, 167, 59, 214};    // rect +1102
constexpr B kBAudFrame{37, 163, 43, 210};       // +1106 LL1 fr1
constexpr B kBAudNick{120, 190, 146, 243};      // +1132
constexpr B kBAudLast{120, 205, 146, 261};      // +1152
constexpr B kBAudPlace{120, 236, 146, 284};     // +1218
constexpr B kBAudWage{209, 258, 258, 329};      // +1198

// A dual berth as a widget rect at a 640-design size (the drawn berth).
WidgetRect berth_widget(const PageSpace& ps, const B& b, int w6, int h6) {
    return {ps.BX(b), ps.BY(b), ps.W(w6), ps.W(h6)};
}

// The t2 strip item berth (the reports / orders column at (243,44) /
// (307,51); the 640 t2 offsets {17, 38+..} = kRepItemY6, the 800 set
// x +20 / kRepItemY8 — the gang page's same strip table).
void strip_item_xy(const PageSpace& ps, int i, int* wx, int* wy) {
    if (ps.hi) {
        *wx = ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s);
        *wy = ps.oy + static_cast<int>(ui::kRepItemY8[i] * ps.s);
    } else {
        *wx = ps.X(ui::kCatColX + ui::kCatSlotX);
        *wy = ps.Y(ui::kRepItemY6[i]);
    }
}

}  // namespace

std::size_t AccountantPage::accountant() const {
    const core::World& w = bx_.app.world;
    const int hgi = human_gang_idx(w);
    if (hgi < 0) return SIZE_MAX;
    const std::uint32_t a1 =
        w.gangs()[static_cast<std::size_t>(hgi)].accountant_index1;
    const auto& all = w.entities().all();
    if (a1 == 0 || a1 > all.size() || !all[a1 - 1].alive) return SIZE_MAX;
    return a1 - 1;
}

namespace {
// The VM +37 / +38 portrait states (0x6004C0 psL155-159 over person +0x84):
// bit 0x80000 -> +38 (LL fr29, no portrait), else bit 0x80 -> +37 (LL
// fr28 over the portrait). The recode's states for those bits are the gang
// card's captivity pair: arrested / jailed = 0x80 (the
// app.cpp "arrested (0x80)" selection rule), kidnap captive = 0x80000
// (the bit's meaning is inference, recorded).
bool acct_jailed(const core::Entity& e) {
    return e.arrested || e.custody;
}
bool acct_kidnapped(const core::World& w, std::size_t ei) {
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == static_cast<std::uint32_t>(ei) + 1)
            return true;
    return false;
}
}  // namespace

std::array<int, kAcctReports> AccountantPage::report_states() const {
    const core::World& w = bx_.app.world;
    // 0x6004C0 psL161-187: all five start disabled (2), Finances always
    // enables.
    std::array<int, kAcctReports> st{0, 2, 2, 2, 2};
    // 720 Bribes: enabled while the Clipboard's +11611 != 2 (0x507920: 2 = every
    // mode-3 list is empty).
    if (clipboard_bribed_any(bx_)) st[1] = 0;
    // 721 Police on Payroll: panel+10520 (list 8's count) && +14596 (gang+0x48C,
    // the attorney).
    const int hgi = human_gang_idx(w);
    if (hgi >= 0 &&
        w.gangs()[static_cast<std::size_t>(hgi)].attorney_index1 != 0 &&
        clipboard_payroll_any(bx_))
        st[2] = 0;
    const std::size_t ai = accountant();
    if (ai != SIZE_MAX) {
        const core::Entity& e = w.entities().all()[ai];
        if (!acct_kidnapped(w, ai) && !acct_jailed(e)) {
            st[3] = 0;   // 722 Tax Evasion
            // 723 Audit results: acct+0xF4 (the audited man) != 0.
            if (e.audit_target1 != 0) st[4] = 0;
        }
    }
    return st;
}

// 0x4C0390 writes city[8634] after any accepted post. 0x4C0E00
// and the weekly 0x4BEF30 clear it with the orders.
// 0x654C50 sets 12000 and 720000, so 0x6004C0
// always clamps a booked hour to 12. Executing the order does not clear it.
int AccountantPage::order_badge() const {
    const auto ai = accountant();
    const auto& all = bx_.app.world.entities().all();
    return ai < all.size() && all[ai].accountant_posted ? 12 : 0;
}

int AccountantPage::audit_order_state() const {
    // VM +477 (0x6004C0 L99 / L222, @0x60089A-@0x6008C5):
    //   no accountant -> 2;
    //   accountant held (+0x84 & 0x80 / 0x80000) -> not written: the last value stays;
    //   else `+312 (the book's lieutenant count) || 0x4125F0(book+0x2F88) == 0` -> 0,
    //   otherwise 2. book+0x2F88 is the page-24 plane (the human's held buildings,
    //   types 1..10: SetupSites::held, +0x1DC), so 729 is live while the human holds
    //   a man or a building. The once-a-week World::audit_available stamp is retired
    //   here (it only gates the levy settle the press runs).
    const core::World& w = bx_.app.world;
    BookState& st = bx_.st;
    // 0x4747C0: +5336 == 24 overrides VM +477 while the card is up.
    if (st.acct_card) return 1;
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) return 2;
    if (acct_kidnapped(w, ai) || acct_jailed(w.entities().all()[ai])) return st.acct_audit_state;
    const int hgi = human_gang_idx(w);
    const bool lts = hgi >= 0 && ui::lieutenant_count(w.entities().all(), hgi) != 0;
    st.strip_cover.refresh(w);
    st.acct_audit_state = (lts || !st.strip_cover.sites.held.empty()) ? 0 : 2;
    return st.acct_audit_state;
}

bool AccountantPage::orders_toggle_disabled() const {
    // (0x601020, page entry): no accountant -> +5218 := 2; a held
    // accountant -> 2; else with no map order armed and
    // `0x4125F0(+0x2F88) && !+312` -> 2: the Orders toggle takes LL 40 and
    // lays out no widget. Retail decides at the entry; the recode reads the same
    // inputs live (nothing else raises +5218 back from 2).
    const core::World& w = bx_.app.world;
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) return true;
    if (acct_kidnapped(w, ai) || acct_jailed(w.entities().all()[ai])) return true;
    if (bx_.st.order_pending >= 0) return false;
    const int hgi = human_gang_idx(w);
    const bool lts = hgi >= 0 && ui::lieutenant_count(w.entities().all(), hgi) != 0;
    bx_.st.strip_cover.refresh(w);
    return !lts && bx_.st.strip_cover.sites.held.empty();
}

void AccountantPage::close_report() const {
    BookState& st = bx_.st;
    switch (st.acct_report) {
        case 0:   // Finances: the ledger closes, the map returns (setMode(0,2))
            st.acct_fin = false;
            set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Map);
            break;
        case 3:
            st.acct_tax = false;
            break;
        case 4:
            st.acct_audit = false;
            break;
        case 1:
        case 2:   // 0x5207F0 cases 1, 2: the Clipboard they opened
            clipboard_close(bx_);
            if (st.acct_report == 2) payroll_card_hide(st);   // case 2: +14559 = 0
            break;
        default:
            break;
    }
}

std::size_t AccountantPage::audited() const {
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) return SIZE_MAX;
    const auto& all = bx_.app.world.entities().all();
    const std::uint32_t t1 = all[ai].audit_target1;
    return t1 != 0 && t1 <= all.size() ? t1 - 1 : SIZE_MAX;
}

// The 729 press (0x5E84B0: +5336 = 24, +5340 = 0, +5344 = -1,
// 0x403E45(1), 0x407680 = 0x5B1D70). Case 0x18: +11728 = 24, the page plane to the
// map ({3, +11784, 1}), +12641 = +12648 = 1 (a person pick), 0x5B6FB0 ("Select person",
// +12644 = 0), then the Clipboard: 0x50B600({4, 0, 0, 0}), 0x508220, +11448 = -1 and 0x50AA60:
// a list -> 0x50E000 / 0x4030C1(-1), none -> 0x50ED00(0) (shut). Not modelled: the map centring
// 0x405407(+13260, +13264) and the map's person pick mode ({0x1009, 4}); the pick is the
// Clipboard's.
void AccountantPage::open_audit_card() const {
    BookState& st = bx_.st;
    drop_job_card(st);
    st.acct_card = true;
    st.acct_card_target = SIZE_MAX;
    clipboard_close(bx_);
    clipboard_open(bx_);   // the card's mask (active_mask) -> mode 2, or shut when empty
}

// Confirm: 0x5B8DC0 case 0x18 builds kind 36 (OrderKind::Audit)
// with the target +24 = +12644 and flag 0x10 clear; the accountant takes it (0x4C0390 case 0x24,
// whose +8 is CrimeTime[0x24]). No pick: the card stays and the press is refused.
void AccountantPage::confirm_audit() const {
    BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    const std::size_t ai = accountant();
    const auto& all = w.entities().all();
    if (ai == SIZE_MAX || st.acct_card_target >= all.size()) {
        bx_.cues.play(UiCue::Invalid);
        return;
    }
    core::Order o;
    o.kind = core::OrderKind::Audit;
    o.target_index1 = static_cast<std::uint32_t>(st.acct_card_target) + 1;
    o.target_id = all[st.acct_card_target].id;
    const auto hg = static_cast<std::uint32_t>(human_gang_slot(w));
    const CmdResult r = bx_.app.cmd.issue_order({hg, static_cast<std::uint32_t>(ai), o});
    bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
    if (!r.ok) return;
    drop_job_card(st);
    clipboard_close(bx_);
}

void AccountantPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    // The card is painted over the Clipboard, so its Cancel / Confirm take
    // the press ahead of the Clipboard's plate (the lawyer page's order).
    if (st.acct_card) {
        const auto btn = [&](const ui::B& b, std::size_t fr) -> WidgetRect {
            const auto& bank = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_os);
            int bw = ps.W(27), bh = ps.W(27);
            if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
                const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                bw = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
                bh = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
            }
            return {ps.BX(b), ps.BY(b), bw, bh};
        };
        wl.add(kAcctCardCancelId, btn(ui::kBJcCancel, 0), [this] {
            drop_job_card(bx_.st);
            clipboard_close(bx_);
            bx_.cues.play(UiCue::Click);
        });
        wl.add(kAcctCardConfirmId, btn(ui::kBJcConfirm, 4), [this] { confirm_audit(); });
    }
    clipboard_layout(bx_, ps, wl, press_x_);   // 0x5E84B0 hosts it on page 7
    const std::size_t ai = accountant();
    const auto click = [this] { bx_.cues.play(UiCue::Click); };
    if (ai != SIZE_MAX) {
        // 'e' / 'f' (0x5E84B0 psL104-124): the sack / kill confirms.
        for (int k = 0; k < 2; ++k)
            ll_btn(bx_.app.assets, ps, ui::kBCardBtn[k], k == 0 ? 6 : 9)
                .add(wl, k == 0 ? kAcctSackId : kAcctKillId,
                   [this, k, ai] {
                       const WorldQueries& wq = bx_.wq;
                       std::string nick, sur;
                       wq.person_ident(bx_.app.world.entities().all()[ai],
                                       nick, sur);
                       char msg[160];
                       std::snprintf(msg, sizeof(msg),
                                     "Do you really want to %s \"%s\" %s?",
                                     k == 0 ? "sack" : "kill", nick.c_str(),
                                     sur.c_str());
                       bx_.confirm.active = true;
                       bx_.confirm.text = msg;
                       bx_.confirm.buttons = 4;
                       if (k == 0)
                           bx_.confirm.on_yes = [this, ai] {
                               bx_.app.cmd.dismiss(
                                   {static_cast<std::uint32_t>(ai)});
                               bx_.cues.play(UiCue::Click);
                           };
                       else
                           bx_.confirm.on_yes = [this, ai] {
                               bx_.app.cmd.kill_member(
                                   {static_cast<std::uint32_t>(ai)});
                               bx_.cues.play(UiCue::Message);
                           };
                       bx_.cues.play(UiCue::Click);
                   });
        // 'j' Accountant's Pay (0x5E84B0 case 'j'): +5206 == 1 shuts the money
        // clip (0x406938 = 0x4172C0 -> 0x680250, the wage), else opens it on him
        // (0x401807 = 0x418290). FU1: the recode's +$5 step is gone.
        ll_btn(bx_.app.assets, ps, ui::kBCardBtn[2], 18).add(wl, kAcctPayId, [this] {
            bx_.cues.play(UiCue::Click);   // 0x407798
            spec_clip_toggle(bx_, 1);
        });
        spec_clip_layout(bx_, ps, wl);
    }
    // 'v' / 'w': the column toggles (the shared gang-page berths).
    tog_piece(bx_.app.assets, ps, true).add(wl, kAcctReportsTogId,
           [&st, click] {
               click();
               if (st.acct_strip != BookState::kAcctStripReports) {
                   drop_job_card(st);   // 0x403E45(0)
                   st.acct_strip = BookState::kAcctStripReports;
                   st.acct_report = -1;
               }
           });
    if (!orders_toggle_disabled())
    tog_piece(bx_.app.assets, ps, false).add(wl, kAcctOrdersTogId,
           [this, &st, click] {
               click();
               if (st.acct_strip != BookState::kAcctStripOrders) {
                   close_report();
                   st.acct_fin = false;
                   st.acct_tax = false;
                   st.acct_strip = BookState::kAcctStripOrders;
               }
           });
    // The Reports strip (719-723, while +5217): disabled items hit 11
    // (no id, 0x62ACA0 tail) — they take no widget.
    if (st.acct_strip == BookState::kAcctStripReports) {
        const auto rs = report_states();
        for (int i = 0; i < kAcctReports; ++i) {
            if (rs[static_cast<std::size_t>(i)] == 2) continue;
            int wx = 0, wy = 0;
            strip_item_xy(ps, i, &wx, &wy);
            wl.add(kAcctReportId0 + i, {wx, wy, ps.W(34), ps.W(34)},
                   [this, &st, i, ai, click] {
                       click();
                       // psL223-279: the open report closes first; the lit
                       // item again deselects.
                       const int was = st.acct_report;
                       if (ai != SIZE_MAX || was == 1 || was == 2) close_report();
                       if (was == i) {
                           st.acct_report = -1;
                           return;
                       }
                       st.acct_report = i;
                       switch (i) {
                           case 0:   // Finances -> the right-page ledger
                               if (st.right_mode != BookRight::Ledger)
                                   set_pages(st, bx_.confirm, BookLeft::Keep,
                                             BookRight::Ledger);
                               st.acct_report = 0;
                               st.acct_fin = true;
                               break;
                           case 1:
                           case 2:
                               // 0x5E84B0 cases 1, 2: the Clipboard in mode 3, or
                               // People masked to Police > On Payroll. An empty
                               // list shuts it again. Retail then shows its
                               // target-map child, setMode(0,4); the recode's map
                               // page hosts the Clipboard's highlight.
                               if (i == 1 ? !clipboard_open_bribed(bx_)
                                          : !clipboard_open_payroll(bx_))
                                   st.acct_report = -1;
                               else if (st.right_mode != BookRight::Map)
                                   set_pages(st, bx_.confirm, BookLeft::Keep, BookRight::Map);
                               break;
                           case 3:
                               st.acct_tax = true;
                               break;
                           case 4:
                               st.acct_audit = true;
                               break;
                           default:
                               break;
                       }
                   });
        }
    }
    // The Orders strip (729 Audit, while +5218): the job card for the Audit order
    // (open_audit_card).
    if (st.acct_strip == BookState::kAcctStripOrders &&
        audit_order_state() != 2) {
        int wx = 0, wy = 0;
        strip_item_xy(ps, 0, &wx, &wy);
        wl.add(kAcctAuditOrderId, {wx, wy, ps.W(34), ps.W(34)}, [this] {
            bx_.cues.play(UiCue::Click);   // 0x5E84B0 L296: the click
            open_audit_card();
        });
    }
    // 'm' the officer card's button (+652, while +14559; 0x591250 tests it before +246).
    payroll_card_layout(bx_, ps, wl);
    // 'g' Evade Tax (+246 AcctLeft 14-16): the accountant's evade toggle.
    if (ai != SIZE_MAX)
        ll_btn(bx_.app.assets, ps, ui::kBCardBtn[3], 14, true).add(wl, kAcctEvadeId,
               [this] {
                   const core::World& w = bx_.app.world;
                   const std::size_t hg = human_gang_slot(w);
                   // 0x5E84B0 case 'g' acts on states 0 / 1 only; 2 (a captive
                   // accountant's portrait) does nothing. The toggle is the accountant's own
                   // +0xF8, flipped through 0x680530.
                   const std::size_t ci = accountant();
                   if (ci == SIZE_MAX) return;
                   const core::Entity& ce = w.entities().all()[ci];
                   if (acct_kidnapped(w, ci) || acct_jailed(ce)) return;
                   bx_.app.cmd.set_evade_tax(
                       {static_cast<std::uint32_t>(hg), !ce.evade_tax});
                   bx_.cues.play(UiCue::Click);
               });
    // 'n' the Tax Evasion panel's close (+730, while +14558).
    if (st.acct_tax)
        piece_hit(ps, book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_al), kBTaxClose, 17,
                  PageRect{kBTaxClose.x6, kBTaxClose.y6, 21, 22})
            .add(wl, kAcctTaxCloseId,
               [this, &st, click] {
                   click();
                   close_report();
                   st.acct_report = -1;
               });
}

void AccountantPage::draw(const BookPaint& p, float mx, float my) const {
    const BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const WorldQueries& wq = bx_.wq;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& pal = a.pal;
    const auto ink = [&](int idx) {
        return (*pal)[static_cast<std::uint8_t>(idx)];
    };
    const auto portrait = [this](std::size_t e) -> const assets::Sprite* {
        return hooks_.portrait ? hooks_.portrait(e) : nullptr;
    };
    // Header plate (+22): LL1 fr84 on the 640 set, fr85 on the 800 set.
    p.putB(a.mg_ll1, ps.hi ? 85u : 84u, kBAcctHeader);
    // The Reports strip (+478, while +5217): AcctLeft fr0 column; items lit
    // fr2+i (the selected report) / disabled fr7+i (0x629B10 states).
    if (st.acct_strip == BookState::kAcctStripReports) {
        p.put_hotB(a.mg_al, 0, ui::kBCatCol);
        auto rs = report_states();
        if (st.acct_report >= 0 && st.acct_report < kAcctReports)
            rs[static_cast<std::size_t>(st.acct_report)] = 1;
        for (int i = 0; i < kAcctReports; ++i) {
            const int s = rs[static_cast<std::size_t>(i)];
            if (s == 0) continue;
            int wx = 0, wy = 0;
            strip_item_xy(ps, i, &wx, &wy);
            p.put_at(a.mg_al,
                     static_cast<std::size_t>((s == 1 ? 2 : 7) + i), wx, wy,
                     true);
        }
    }
    // The Orders strip (+494, while +5218): AcctLeft fr1; the Audit item
    // lit fr12 for the pending Audit job card, dim fr13 when disabled.
    if (st.acct_strip == BookState::kAcctStripOrders) {
        p.put_hotB(a.mg_al, 1, ui::kBCatCol);
        const int audit = audit_order_state();
        if (audit != 0) {
            int wx = 0, wy = 0;
            strip_item_xy(ps, 0, &wx, &wy);
            p.put_at(a.mg_al, audit == 1 ? 12 : 13, wx, wy, true);
        }
    }
    // The column toggles (+450 Reports LL 35/36/37 by +5217, +464 Orders
    // LL 38/39/40 by +5218) at the gang page's berths.
    p.put_hotB(a.mg_ll, orders_toggle_disabled()                          ? 40
                        : st.acct_strip == BookState::kAcctStripOrders ? 39
                                                                       : 38,
               ui::kBTogOrders);
    p.put_hotB(a.mg_ll, st.acct_strip == BookState::kAcctStripReports ? 36 : 35,
               ui::kBTogReports);
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) {
        // No accountant: the +32 face (AcctLeft1 fr3) instead of the card.
        p.putB(a.mg_al1, 3, kBAcctNoFace);
    } else {
        const core::Entity& e = world.entities().all()[ai];
        const bool kidnapped = acct_kidnapped(world, ai);
        const bool jailed = !kidnapped && acct_jailed(e);
        const auto draw_face = [&](std::size_t ent, const B& b) {
            if (const assets::Sprite* pt = portrait(ent))
                draw_sprite_scaled(out, *pt, ps.BX(b), ps.BY(b), ps.W(64),
                                   ps.W(64));
        };
        if (jailed) {
            draw_face(ai, kBAcctPortrait);
            p.putB(a.mg_ll, 28, kBAcctOverlay);
        } else if (kidnapped) {
            p.putB(a.mg_ll, 29, kBAcctOverlay);
        } else {
            draw_face(ai, kBAcctPortrait);
            p.put_hotB(a.mg_ll1, 1, kBAcctFrame);
        }
        p.putB(a.mg_ll1, static_cast<std::size_t>(30 + order_badge()), ui::kBCardDial);
        // Names (+98 first / +118 'nick' / +138 last): colour 101, state 2
        // (colour 3) when wage + 20 < demand (psL127-128). The names are
        // the gang card's Names.dat roll (the same person reads the same).
        const int wage = e.paid_wage();
        const int demand = e.wage_demand;
        const Rgba nink = wage + 20 < demand ? ink(3) : ink(101);
        if (a.names_dat) {
            core::PersonName pn;   // T1: retail's getters (person_identity.h)
            (void)core::person_name_parts(&*a.names_dat, e, pn);
            const std::string nick = pn.nick;
            const std::string fore = pn.first, sur = pn.sur;
            p.textB(ui::kBCardName[0], fore, nink);
            if (!nick.empty())
                p.textB(ui::kBCardName[1], "`" + nick + "'", nink);
            if (!sur.empty()) p.textB(ui::kBCardName[2], sur, nink);
        }
        // Stat plate (+158 LL1 fr65) + demand (+164, y 132) / wage (+184,
        // y 146), "$%i".
        p.putB(a.mg_ll1, 65, ui::kBCardMoneyPlate);
        p.textB(ui::kBCardPay, "$" + std::to_string(demand), nink);
        p.textB(ui::kBCardDemand, "$" + std::to_string(wage), nink);
        // The four card buttons (piece3 normal faces; Evade Tax shows the
        // accountant's evade toggle — +469 = acct+0xF8, the recode's
        // gang-level OrderSystem/politics tax_evading flag). +14557 = (acct+0xF8 !=
        // 0), set to 2 while the card shows a captivity portrait (0x6004C0 psL158-172,
        // 0x5E8BA0). CHOICE: the byte is derived at every draw, where retail's keeps
        // its 2 until the next fill.
        const unsigned evade_face = kidnapped || jailed ? 16u : e.evade_tax ? 15u : 14u;
        p.putB(a.mg_ll, 6, ui::kBCardBtn[0]);
        p.putB(a.mg_ll, 9, ui::kBCardBtn[1]);
        // FU1: 'j' lit (its second frame) while the clip is open (+5206 = 1).
        p.putB(a.mg_ll, bx_.st.pay_clip_spec == 1 ? 19u : 18u, ui::kBCardBtn[2]);
        p.put_hotB(a.mg_al, evade_face, ui::kBCardBtn[3]);   // 0x6A0820 adds the hotspot: 640 hot (-1,0)
        // The counter digit (+90/+94/+76, LL1 d0 fr43): person +0xAC != 0
        // — the personal-car pointer (0x4BFE00), the recode's bound
        // car (Entity::vehicle_index1).
        if (a.mg_ll1)
            draw_digits(out, *p.bk(a.mg_ll1), 43,
                        ps.BX(ui::kBCardDigit[2]), ps.BY(ui::kBCardDigit[2]),
                        ps.W(18), ps.W(13), e.vehicle_index1 != 0 ? 1 : 0,
                        false, ps.s);
        // Intelligence pips (+260+6k LL1 fr3 full, +290+6k fr4 half): the shared records.
        draw_int_pips(p, a.mg_ll1, e.intelligence);
    }
    // ---- The officer card (+14559; 0x4747C0, 0x51F1A0 fill) ----
    payroll_card_draw(bx_, p, portrait);
    // ---- Panel C, Tax Evasion (+14558; 0x51F450 fill) ----
    if (st.acct_tax) {
        p.putB(a.mg_al1, 2, kBTaxPlate);
        p.putB(a.mg_al1, 0, kBTaxRows);
        const core::Entity* acc =
            ai != SIZE_MAX ? &world.entities().all()[ai] : nullptr;
        for (int w = 0; w < 8; ++w) {
            const B lb{kTaxLabelX6, kTaxRowY6[w], kTaxLabelX8, kTaxRowY8[w]};
            const B vb{kTaxValueX6, kTaxRowY6[w], kTaxValueX8, kTaxRowY8[w]};
            p.textB(lb, "WEEK " + std::to_string(w + 1), ink(177));
            if (acc) {
                const int v = acc->evasion_ring[static_cast<std::size_t>(
                    acct_ring_index(acc->evasion_slot, w))];
                p.textB(vb, format_money(v), ink(12));
            }
        }
        p.textB(kBTaxHeader, "Not Covered", ink(177));
        const int hgi = human_gang_idx(world);
        const long long pool =
            hgi >= 0 ? world.gangs()[static_cast<std::size_t>(hgi)]
                           .ledger.launder_pool
                     : 0;
        p.textB(kBTaxAmount, format_money(std::max<long long>(pool, 0)),
                ink(176));
        p.putB(a.mg_al, 17, kBTaxClose);
    }
    // ---- Panel D, Audit (+14555; 0x51F620 fill) over L = acct+0xF4 ----
    if (st.acct_audit) {
        p.putB(a.mg_ll1, 19, kBAudPlate);
        for (int k = 0; k < 3; ++k) p.putB(a.mg_al1, 1, kBAudBox[k]);
        static const char* kAudLabels[3] = {"TAKINGS", "DECLARED",
                                            "SHORTFALL"};
        for (int k = 0; k < 3; ++k)
            p.textB(kBAudLabel[k], kAudLabels[k], ink(74));
        const auto& all = world.entities().all();
        const std::size_t aud = audited();   // acct+0xF4
        if (aud < all.size()) {
            const core::Entity& l = all[aud];
            // SHORTFALL = L+0x13C (Entity::skim_kept). TAKINGS = L+0x138 and
            // DECLARED = +0x138 - +0x13C need the lieutenant's week take,
            // which the recode does not carry (6.12 GAP): those
            // two value boxes stay empty — recorded, not invented.
            p.textB(kBAudValue[2], format_money(l.skim_kept), ink(74));
            if (const assets::Sprite* lp = portrait(aud))
                draw_sprite_scaled(out, *lp, ps.BX(kBAudPortrait),
                                   ps.BY(kBAudPortrait), ps.W(64), ps.W(64));
            p.put_hotB(a.mg_ll1, 1, kBAudFrame);
            std::string nick, sur;
            wq.person_ident(l, nick, sur);
            p.textB(kBAudNick, nick, ink(101));
            p.textB(kBAudLast, sur, ink(101));
            if (l.has_home)
                p.textB(kBAudPlace, wq.place_label(l.home_col, l.home_row),
                        ink(101));
            p.textB(kBAudWage, "$" + std::to_string(l.paid_wage()),
                    ink(101));
        }
    }
    // Hover captions (the Tooltips.dat rows at record tip - 1).
    const auto& tooltips = a.tooltips;
    int cap = -1;
    const ui::PageProbe on{ps, mx, my};
    for (int k = 0; k < 4 && cap < 0 && ai != SIZE_MAX; ++k) {
        static constexpr std::size_t kFr[4] = {6, 9, 18, 14};
        if (ll_btn(a, ps, ui::kBCardBtn[k], kFr[k], k == 3).over(mx, my))
            cap = kAcctBtnCap[k];
    }
    if (cap < 0) cap = payroll_card_caption(bx_, ps, mx, my);
    if (cap < 0 && tog_piece(a, ps, true).over(mx, my)) cap = ui::kTogReportsTip;
    if (cap < 0 && tog_piece(a, ps, false).over(mx, my)) cap = ui::kTogOrdersTip;
    for (int i = 0; i < kAcctReports && cap < 0; ++i) {
        if (st.acct_strip == BookState::kAcctStripOrders && i > 0) break;
        int wx = 0, wy = 0;
        strip_item_xy(ps, i, &wx, &wy);
        if (ui::point_in_rect(mx, my, wx, wy, ps.W(34), ps.W(34)))
            cap = st.acct_strip == BookState::kAcctStripReports
                      ? kAcctReportCap0 + i
                      : kAcctAuditOrderCap;
    }
    if (cap >= 0 && static_cast<std::size_t>(cap) < tooltips.size() &&
        !tooltips[static_cast<std::size_t>(cap)].empty()) {
        const std::string& hint = tooltips[static_cast<std::size_t>(cap)];
        const SprFont* hf = a.tip_font   ? &*a.tip_font
                            : a.ui_font  ? &*a.ui_font
                                         : nullptr;
        if (hf) {
            const int tw = hf->text_width(hint, 1);
            const int th = hf->line_height(1);
            int ax = static_cast<int>(mx) + ps.W(10);
            int ay = static_cast<int>(my) - th - 10;
            ax = std::clamp(ax, 0, std::max(0, out.w - tw - 12));
            ay = std::clamp(ay, 0, std::max(0, out.h - th - 8));
            fill_rect_alpha(out, ax, ay, tw + 12, th + 8, ink(253), 245);
            outline_rect(out, ax, ay, tw + 12, th + 8, 1, ink(213));
            hud_text(out, hf, ax + 6, ay + 4, 2, ink(134), hint);
        }
    }
}

// The Audit job card over the Clipboard (0x4735E0's records, as the lawyer
// page's card): the plate, Cancel, Confirm (lit while a man is picked), the sheet; row 0 the
// accountant, row 1 the page name (0x5AA9B0(24) "Audit"), row 2 the pick "%s %s" (0x5B8920) or
// 0x5B6FB0's "Select person".
void AccountantPage::draw_card(const BookPaint& p) const {
    const BookState& st = bx_.st;
    if (!st.acct_card || st.left_mode != BookLeft::Accountant) return;
    const AppAssets& a = bx_.app.assets;
    const core::World& w = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    const auto& all = w.entities().all();
    const bool picked = st.acct_card_target < all.size();
    p.put_hotB(a.mg_os1, 3, ui::kBJobCard);
    p.put_hotB(a.mg_os, 0, ui::kBJcCancel);
    p.put_hotB(a.mg_os, picked ? 4u : 14u, ui::kBJcConfirm);
    p.putB(a.mg_os1, 2, ui::kBJobSheet);
    const assets::Rgba c87 = (*a.pal)[87];
    const std::size_t ai = accountant();
    p.textB(ui::kBJobLine[0], ai != SIZE_MAX ? wq.person_nick_sur(ai) : std::string(), c87);
    p.textB(ui::kBJobLine[1], ui::job_page_name(24), c87);
    std::string who = "Select person";
    if (picked) {
        std::string first, nick, sur;
        if (wq.person_triple(all[st.acct_card_target], first, nick, sur)) who = first + " " + sur;
    }
    p.textB(ui::kBJobLine[2], who, c87);
}

}  // namespace goc::game::ui::book
