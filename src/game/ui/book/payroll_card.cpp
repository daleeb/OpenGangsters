#include "game/ui/book/payroll_card.h"

#include <cstdint>
#include <string>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/sim_commands.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book_layout.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

namespace {

// The card's records in the accountant table +5096 (0x7A8A68 640 / 0x7AD758 800; both page draws
// read this table), from the .data bytes at +556..+665:
constexpr B kBPayPlate{46, 165, 56, 212};    // +556 piece LL1 fr62
constexpr B kBPayFace{47, 167, 59, 214};     // +562 / +564 the face's x / y
constexpr B kBPayFrame{37, 163, 43, 210};    // +566 piece LL1 fr1
constexpr B kBPayFore{120, 175, 146, 225};   // +572 widget 90x16 / 115x21, colours 101 / 179 / 3
constexpr B kBPaySur{120, 190, 146, 243};    // +592 widget, the same
constexpr B kBPayFee{144, 204, 176, 259};    // +612 widget 48x16 / 44x21, state 0
constexpr B kBPayTotal{144, 219, 176, 278};  // +632 widget, the same
// +652 piece3: 640 bank 0 (LieutLeft) fr 6 / 7 / 8, 800 bank 13 (AccountantLeft) fr 18 / 19 / 20;
// id 0x6D, help / tip 233.
constexpr B kBPayBtn{213, 176, 261, 226};

const std::optional<assets::SpriteBank>& btn_bank(const AppAssets& a, bool hi) {
    return hi ? a.mg_al : a.mg_ll;
}
std::size_t btn_fr(bool hi, int state) {
    return static_cast<std::size_t>((hi ? 18 : 6) + state);
}

// The button record's hit (0x4032B0: the fr0 face at record + hotspot, its mask).
PieceHit btn_hit(const AppAssets& a, const PageSpace& ps) {
    return piece_hit(ps, book_bank(a, ps.hi, btn_bank(a, ps.hi)), kBPayBtn, btn_fr(ps.hi, 0),
                     PageRect{kBPayBtn.x6, kBPayBtn.y6, 28, 25});
}

// 0x5E8BA0 0x5E9640: +5208 = 2 (the disabled face) while the gang has no attorney
// (+14596 == 0).
bool has_attorney(const core::World& w) {
    const int hgi = human_gang_idx(w);
    return hgi >= 0 && static_cast<std::size_t>(hgi) < w.gangs().size() &&
           w.gangs()[static_cast<std::size_t>(hgi)].attorney_index1 != 0;
}

}  // namespace

bool payroll_card_route(const BookState& st) {
    return (st.left_mode == BookLeft::Accountant && st.acct_report == 2) ||
           (st.left_mode == BookLeft::Lawyer && st.law_report == kLawRepPolice);
}

void payroll_card_show(const BookContext& bx, std::size_t officer) {
    BookState& st = bx.st;
    const core::World& w = bx.app.world;
    const auto& all = w.entities().all();
    if (officer >= all.size()) return;
    const core::Entity& o = all[officer];
    st.pay_card = officer;
    // 0x51F1A0 @0x51F3D6-@0x51F428: (u8 0x5A2AB0(g)) - 64 > 0x5A42B0(g), signed (setnle); both
    // getters read 0 for g > 3.
    const int g = human_gang_idx(w);
    const int h = g >= 0 && g <= 3 ? o.attitude_hostility[static_cast<std::size_t>(g)] : 0;
    const int f = g >= 0 && g <= 3 ? o.attitude_fear[static_cast<std::size_t>(g)] : 0;
    st.pay_card_hostile = h - 64 > f;
    // 0x75D950: the first node naming him gives its dword 0 (0 if none); 0x75DA00: the sum of
    // every node's dword 0. Both on the attorney (+14596).
    st.pay_card_fee = 0;
    st.pay_card_total = 0;
    const int hgi = human_gang_idx(w);
    const std::uint32_t l1 =
        hgi >= 0 && static_cast<std::size_t>(hgi) < w.gangs().size()
            ? w.gangs()[static_cast<std::size_t>(hgi)].attorney_index1
            : 0;
    if (l1 != 0 && l1 <= all.size()) {
        bool found = false;
        std::uint32_t total = 0;
        for (const core::Entity::PayrollNode& n : all[l1 - 1].payroll) {
            if (!found && n.officer_index1 == officer + 1) {
                st.pay_card_fee = n.fee;
                found = true;
            }
            total += static_cast<std::uint32_t>(n.fee);   // 32-bit add, as retail's
        }
        st.pay_card_total = static_cast<std::int32_t>(total);
    }
}

void payroll_card_hide(BookState& st) { st.pay_card = SIZE_MAX; }

void payroll_card_dismiss(const BookContext& bx) {
    BookState& st = bx.st;
    const std::size_t o = st.pay_card;
    if (o == SIZE_MAX) return;
    // 0x686CA0 L5: 0x75D6E0(attorney, officer).
    bx.app.cmd.payroll_dismiss({static_cast<std::uint32_t>(human_gang_slot(bx.app.world)),
                                static_cast<std::uint32_t>(o)});
    payroll_card_hide(st);   // L6: 0x5207B0(0)
    // the Clipboard rebuilds its lists under the report's mask; a list left shows again
    // (0x50E000), none closes it (0x50ED00(0), which ends the report: +5324 = -1).
    clipboard_payroll_reselect(bx);
}

void payroll_card_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl) {
    if (bx.st.pay_card == SIZE_MAX || !has_attorney(bx.app.world)) return;
    btn_hit(bx.app.assets, ps).add(wl, kPayCardDismissId, [&bx] {
        bx.cues.play(UiCue::Click);   // 0x5E84B0 case 'm': 0x407798
        payroll_card_dismiss(bx);
    });
}

void payroll_card_draw(const BookContext& bx, const BookPaint& p,
                       const std::function<const assets::Sprite*(std::size_t)>& portrait) {
    const BookState& st = bx.st;
    const core::World& w = bx.app.world;
    const auto& all = w.entities().all();
    if (st.pay_card == SIZE_MAX || st.pay_card >= all.size()) return;
    const AppAssets& a = bx.app.assets;
    const PageSpace& ps = p.ps;
    const auto ink = [&](int idx) { return (*a.pal)[static_cast<std::uint8_t>(idx)]; };
    const core::Entity& o = all[st.pay_card];
    p.putB(a.mg_ll1, 62, kBPayPlate);
    if (portrait)
        if (const assets::Sprite* pt = portrait(st.pay_card))
            draw_sprite_scaled(p.out, *pt, ps.BX(kBPayFace), ps.BY(kBPayFace), ps.W(64),
                               ps.W(64));
    p.put_hotB(a.mg_ll1, 1, kBPayFrame);
    // The name rows in state +14148 (colour 101, or 179 for a hostile officer), the money rows
    // in state 0 (101).
    const auto name_ink = ink(st.pay_card_hostile ? 179 : 101);
    if (a.names_dat) {
        core::PersonName pn;
        (void)core::person_name_parts(&*a.names_dat, o, pn);
        p.textB(kBPayFore, pn.first, name_ink);
        p.textB(kBPaySur, pn.sur, name_ink);
    }
    p.textB(kBPayFee, format_money(st.pay_card_fee), ink(101));
    p.textB(kBPayTotal, format_money(st.pay_card_total), ink(101));
    p.put_hotB(btn_bank(a, ps.hi), btn_fr(ps.hi, has_attorney(w) ? 0 : 2), kBPayBtn);
}

int payroll_card_caption(const BookContext& bx, const PageSpace& ps, float mx, float my) {
    if (bx.st.pay_card == SIZE_MAX || !has_attorney(bx.app.world)) return -1;
    return btn_hit(bx.app.assets, ps).over(mx, my) ? kPayCardDismissCap : -1;
}

}  // namespace goc::game::ui::book
