#include "game/ui/book/captions.h"

#include <algorithm>

#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/ledger_page.h"
#include "game/ui/book/payroll_card.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/setup_picker.h"

namespace goc::game::ui::book {
namespace {

bool in(int id, int first, int n) { return id >= first && id < first + n; }

Caption left_of(int row, int x6, int x8, int gap) { return {row, TipAt::LeftOf, x6 - gap, x8 - gap}; }
// The report and order strips (243,44) / (307,51), offsets table 2.
Caption column(int row) { return left_of(row, 243, 307, 55); }

// The Clipboard's records (table +5060 + 28..: 0x7A7C0C..0x7A7DD8; 0x7AC8FC.. at 800).
Caption clipboard_caption(const ClipboardState& cb, int id) {
    static constexpr int kCat[4] = {234, 270, 298, 285};
    static constexpr int kPeople[8] = {242, 229, 250, 251, 258, 262, 263, 267};
    static constexpr int kBribed[7] = {292, 229, 251, 258, 262, 263, 267};
    const int mode = std::clamp(cb.mode, 0, 3);
    if (id == kClipCloseId) return {308};
    if (id == kClipUpId) return {309};
    if (id == kClipDownId) return {310};
    if (in(id, kClipTrayId0, 2)) return left_of(156 + id - kClipTrayId0, 285, 355, 55);   // (285,326), table 8
    if (in(id, kClipCatId0, 8)) return left_of(kCat[mode] + id - kClipCatId0, 47, 51, 45);
    if (in(id, kClipSubId0, 8)) {
        const int row = mode == 0 && in(cb.cat, 0, 8)   ? kPeople[cb.cat]
                        : mode == 1                     ? 277
                        : mode == 3 && in(cb.cat, 0, 7) ? kBribed[cb.cat]
                                                        : -1;
        if (row >= 0) return left_of(row + id - kClipSubId0, 67, 80, 55);
    }
    return {};
}

// The job card both the gang page and the advisers' pages use (0x7A7F64.. / 0x7A8068..).
Caption card_caption(int id) {
    switch (id) {
        case kTrayCancelId: return {311};
        case kTrayIssueId: return {315};
        case kJcPrioId: return {312};
        case kJcWaitId: return {314};
        case kJcMenId: return {316};
        case kJcPrevId: return {317};
        case kJcNextId: return {318};
        case kJcEditId: return {320};
        case kJcLevelDownId: return {140};
        case kJcLevelUpId: return {139};
        default: return {};
    }
}

Caption gang_caption(const BookState& st, int id) {
    if (st.setup.open) {
        if (in(id, kSetupCatId0, 5)) return left_of(300 + id - kSetupCatId0, 48, 51, 45);
        if (id == kSetupUpId) return {309};
        if (id == kSetupDownId) return {310};
    }
    if (id == kJcSpecId) return {kind_has_public_private(st.order_pending) ? 313 : 319};
    if (in(id, kCatTabId0, 4)) return column(152 + id - kCatTabId0);
    if (in(id, kHoodBtnId0, 5)) return {125 + id - kHoodBtnId0};
    if (id == kPayClipUpId || id == kHoodClipUpId) return {142};
    if (id == kPayClipDownId || id == kHoodClipDownId) return {143};
    if (id == 199 || id == 200) return {193 + id - 199};   // the front picker (0x7A6490..0x7A651C)
    if (in(id, 201, 9)) return {195 + id - 201};
    if (id == kRepPrevId) return {317};
    if (id == kRepNextId) return {318};
    if (id == kRepEditId) return {329};
    if (id == kRepRetryId) return {330};
    if (id == kRepCloseId) return {233};
    if (in(id, kRepStripId0, 4))
        return {(st.report_tab == 4 ? 164 : 160) + id - kRepStripId0, TipAt::RightOf};
    if (in(id, kRecruitTypeId0, 3)) return {305 + id - kRecruitTypeId0, TipAt::RightOf};
    return card_caption(id);
}

Caption lawyer_caption(int id) {
    if (id == kPayCardDismissId) return {kPayCardDismissCap};
    if (id == kLawSackId) return {324};
    if (id == kLawKillId) return {325};
    if (id == kLawPayId) return {326};
    if (id == kLawTogReportsId) return {144};
    if (id == kLawTogOrdersId) return {145};
    if (in(id, kLawReportId0, 6)) return column(478 + id - kLawReportId0);
    if (in(id, kLawOrderId0, 4)) return column(331 + id - kLawOrderId0);
    if (id == kLawPrevId) return {317};
    if (id == kLawNextId) return {318};
    if (in(id, kLawTypeId0, 11)) return {342 + id - kLawTypeId0, TipAt::RightOf};
    return card_caption(id);
}

Caption accountant_caption(int id) {
    if (id == kPayCardDismissId) return {kPayCardDismissCap};
    if (id == kAcctSackId) return {kAcctBtnCap[0]};
    if (id == kAcctKillId) return {kAcctBtnCap[1]};
    if (id == kAcctPayId) return {kAcctBtnCap[2]};
    if (id == kAcctEvadeId) return {kAcctBtnCap[3]};
    if (id == kAcctReportsTogId) return {144};
    if (id == kAcctOrdersTogId) return {145};
    if (in(id, kAcctReportId0, 5)) return column(kAcctReportCap0 + id - kAcctReportId0);
    if (id == kAcctAuditOrderId) return column(kAcctAuditOrderCap);
    return card_caption(id);
}

Caption diplomacy_caption(const BookState& st, int id) {
    // 0x7A9FAA.. the five stances; 0x7A9FF0.. the same buttons of an informant.
    if (in(id, kDiploStanceId0, 5)) return {(st.dip_snitch >= 0 ? 472 : 466) + id - kDiploStanceId0};
    if (id == kDiploAcceptId) return {477};
    if (id == kDiploListId) return column(471);
    if (in(id, kDiploTabId0, 5)) return {458 + id - kDiploTabId0, TipAt::Tab};
    if (in(id, kDiploSnitchTabId0, 3)) return {463, TipAt::Tab};
    return {};
}

Caption hire_caption(const BookState& st, int id) {
    const bool pers = st.right_mode == BookRight::Personnel;
    if (id == kHpCloseId) return {159};
    if (id == kHpPayUpId) return {142};
    if (id == kHpPayDownId) return {143};
    if (id == kHpAllPoolId) return {69};
    if (in(id, kHpStripId0, pers ? 3 : 11)) return {(pers ? 411 : 205) + id - kHpStripId0, TipAt::RightOf};
    if (!pers) {
        if (in(id, kHpSackId, 5)) return {126 + id - kHpSackId};   // 0x7A6FCE..
        return {};
    }
    switch (id) {   // 0x7A7972..: a hood's four, an accountant's or a lawyer's one
        case kHpPromoteId: return {415};
        case kHpPayId: return {417};
        case kHpTeamId: return {416};
        case kHpSackId: return {st.pers_tab == 2 ? 414 : 418};
        default: return {};
    }
}

Caption resources_caption(const BookState& st, int id) {
    const bool cars = st.res_section >= kResVehiclePool;
    if (in(id, kResMoveId0, 12)) return {cars ? 426 : 422};
    if (in(id, kResGiveId0, 11)) return {cars ? 427 : 423};
    if (id == kResMinusId) return {142};
    if (id == kResPlusId) return {143};
    if (id == kResAcceptId) return {430};
    if (id == kResRejectId) return {431};
    if (id == kResShopId) return {cars ? 428 : 424};
    if (id == kResBackId) return {cars ? 429 : 425};
    return {};
}

// More than four gangs: the second row's tabs have no words of their own ("Red Gang" .. "Orange Gang" are the first's).
Caption named(const BookState& st, const Caption& c) {
    for (const int first : {160, 254, 278, 458, 472})
        if (st.second_gangs && in(c.row, first, 4)) return {};
    return c;
}

Caption left_of_page(const BookState& st, int id) {
    if (st.cb.open || st.left_mode == BookLeft::Diplomacy)
        if (const Caption c = clipboard_caption(st.cb, id); c.row >= 0) return c;
    switch (st.left_mode) {
        case BookLeft::Gang: return gang_caption(st, id);
        case BookLeft::Lawyer: return lawyer_caption(id);
        case BookLeft::Accountant: return accountant_caption(id);
        case BookLeft::Diplomacy: return diplomacy_caption(st, id);
        default: return {};
    }
}

}  // namespace

Caption left_caption(const BookState& st, int id) { return named(st, left_of_page(st, id)); }

Caption right_caption(const BookState& st, int id) {
    switch (st.right_mode) {
        case BookRight::Hoods:
        case BookRight::Personnel: return hire_caption(st, id);
        case BookRight::Resources: return resources_caption(st, id);
        case BookRight::Ledger: return id == kLedgerCloseId ? Caption{159} : Caption{};
        default: return {};
    }
}

}  // namespace goc::game::ui::book
