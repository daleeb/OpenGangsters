// The command log + replay (see command_log.h).
#include "game/command_log.h"

#include <algorithm>
#include <cstring>
#include <type_traits>
#include <utility>

#include "core/sim/save_state.h"
#include "game/world_queries.h"

namespace goc::game {

namespace {

template <class T>
const T* as(const CommandRecord& r) {
    return std::get_if<T>(&r.payload);
}

CmdResult bad_payload() {
    CmdResult r;
    r.reason = "bad payload";
    return r;
}

// ---- the byte archive ---------------------------------------------------------
struct Out {
    std::vector<std::uint8_t>& b;
    std::uint32_t version = 5;   // the format written (v6 adds order fields)
    template <class T>
    void scalar(T v) {
        static_assert(std::is_trivially_copyable_v<T>);
        std::uint8_t raw[sizeof(T)];
        std::memcpy(raw, &v, sizeof(T));   // x64: little-endian
        b.insert(b.end(), raw, raw + sizeof(T));
    }
    void bytes(const std::vector<std::uint8_t>& v) {
        scalar<std::uint32_t>(static_cast<std::uint32_t>(v.size()));
        b.insert(b.end(), v.begin(), v.end());
    }
    void str(const std::string& s) {
        scalar<std::uint32_t>(static_cast<std::uint32_t>(s.size()));
        b.insert(b.end(), s.begin(), s.end());
    }
};

struct In {
    std::span<const std::uint8_t> b;
    std::uint32_t version = 3;   // the log's version (v1 / v2 order flags are u16)
    std::size_t at = 0;
    bool ok = true;
    template <class T>
    void scalar(T& v) {
        if (!ok || b.size() - at < sizeof(T)) {
            ok = false;
            return;
        }
        std::memcpy(&v, b.data() + at, sizeof(T));
        at += sizeof(T);
    }
    void bytes(std::vector<std::uint8_t>& v) {
        std::uint32_t n = 0;
        scalar(n);
        if (!ok || b.size() - at < n) {
            ok = false;
            return;
        }
        v.assign(b.begin() + static_cast<std::ptrdiff_t>(at),
                 b.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
    }
    void str(std::string& s) {
        std::vector<std::uint8_t> v;
        bytes(v);
        s.assign(v.begin(), v.end());
    }
};

// One field walker per payload: the same list reads and writes.
template <class A, class T>
void f(A& a, T& v) {
    a.scalar(v);
}
template <class A, class E>
void fe(A& a, E& v) {   // an enum field (its underlying integer)
    using U = std::underlying_type_t<E>;
    U u = static_cast<U>(v);
    a.scalar(u);
    v = static_cast<E>(u);
}
template <class A>
void fb(A& a, bool& v) {
    std::uint8_t u = v ? 1 : 0;
    a.scalar(u);
    v = u != 0;
}

template <class A>
void io(A& a, core::Order& o) {
    fe(a, o.kind);
    if constexpr (std::is_same_v<A, In>) {
        if (a.version < 3) {   // A v1 / v2 log's flag word is a u16
            std::uint16_t v16 = 0;
            a.scalar(v16);
            o.flags = v16;
        } else {
            f(a, o.flags);
        }
    } else {
        f(a, o.flags);
    }
    f(a, o.dest_col);
    f(a, o.dest_row);
    f(a, o.dest_sub_x);
    f(a, o.dest_sub_y);
    f(a, o.target_id);
    f(a, o.target_index1);
    f(a, o.money);
    f(a, o.crew);
    f(a, o.patrol_radius);
    f(a, o.area.w);
    f(a, o.area.h);
    a.bytes(o.area.bits);
    f(a, o.setup_mode);
    f(a, o.bkind);
    if (a.version >= 6) {   // The rest of what a job card fills in
        f(a, o.front_col);
        f(a, o.front_row);
        f(a, o.recruit_class);
        f(a, o.target_place);
        f(a, o.target_org);
    }
}

bool v6_fields(const core::Order& o) {
    const core::Order plain;
    return o.front_col != plain.front_col || o.front_row != plain.front_row ||
           o.recruit_class != plain.recruit_class || o.target_place != plain.target_place ||
           o.target_org != plain.target_org;
}
bool v6_fields(const CommandRecord& r) {
    return std::visit([](const auto& c) {
        if constexpr (requires { c.order; }) return v6_fields(c.order);
        else return false;
    }, r.payload);
}

template <class A> void io(A&, std::monostate&) {}
template <class A> void io(A& a, IssueOrderCmd& c) { f(a, c.gang); f(a, c.unit); io(a, c.order); }
template <class A> void io(A& a, ArmedOrderCmd& c) { f(a, c.gang); f(a, c.unit); io(a, c.order); }
template <class A> void io(A& a, StopUnitCmd& c) { f(a, c.gang); f(a, c.unit); }
template <class A> void io(A& a, PlanRemoveCmd& c) { f(a, c.gang); f(a, c.entry); }
template <class A> void io(A& a, SetPayCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, SetManagerWageCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, PromoteCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, AssignTeamCmd& c) { f(a, c.unit); f(a, c.leader); }
template <class A> void io(A& a, DemoteCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, HireCmd& c) { f(a, c.row); }
template <class A> void io(A& a, LieutenantAreaCmd& c) {
    f(a, c.lieutenant);
    f(a, c.bc0);
    f(a, c.br0);
    f(a, c.bc1);
    f(a, c.br1);
}
template <class A> void io(A& a, HireAsMemberCmd& c) { f(a, c.row); f(a, c.leader); }
template <class A> void io(A& a, DismissCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, KillMemberCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, GangCmd& c) { f(a, c.gang); }
template <class A> void io(A& a, BribeOfficialCmd& c) { f(a, c.gang); fe(a, c.target); f(a, c.official_index1); }
template <class A> void io(A& a, SetEvadeTaxCmd& c) { f(a, c.gang); fb(a, c.on); }
template <class A> void io(A& a, SnitchBuyCmd& c) {   // (GOCL v2)
    f(a, c.gang);
    f(a, c.spy_entity);
    std::uint8_t low = static_cast<std::uint8_t>(c.mask), high = static_cast<std::uint8_t>(c.mask >> 8);
    f(a, low);
    if (a.version >= 7) f(a, high);
    c.mask = static_cast<std::uint16_t>(low | high << 8);
    f(a, c.price);
    for (std::uint32_t& t : c.table) f(a, t);
}
template <class A> void io(A& a, SetPrisonerCursorCmd& c) { f(a, c.abduction); f(a, c.delta); }
template <class A> void io(A& a, SetPrisonerActionCmd& c) { f(a, c.abduction); f(a, c.action); f(a, c.gang); }
template <class A> void io(A& a, SetStanceCmd& c) { f(a, c.gang); f(a, c.rival); f(a, c.stance); }
template <class A> void io(A& a, CellCmd& c) { f(a, c.fc); f(a, c.fr); }
template <class A> void io(A& a, CellToggleCmd& c) { f(a, c.fc); f(a, c.fr); fb(a, c.on); }
template <class A> void io(A& a, CellGangCmd& c) { f(a, c.fc); f(a, c.fr); f(a, c.gang); }
template <class A> void io(A& a, BuyArmoryCmd& c) { f(a, c.gang); f(a, c.slot); }
template <class A> void io(A& a, ResourceCmd& c) { f(a, c.person); f(a, c.item); f(a, c.price); }
template <class A> void io(A& a, SetSpeedCmd& c) { f(a, c.level); }
template <class A> void io(A& a, SetPausedCmd& c) { fb(a, c.paused); }
template <class A> void io(A& a, SetGangColourCmd& c) { f(a, c.colour); }
template <class A> void io(A& a, ToggleGenMuteCmd& c) { f(a, c.slot); }
template <class A> void io(A& a, SetValueCmd& c) { f(a, c.value); }
template <class A> void io(A& a, SetHumanGangNameCmd& c) { a.str(c.name); }
template <class A> void io(A& a, SetTeamNameCmd& c) { f(a, c.unit); a.str(c.name); }
template <class A> void io(A& a, SetCareerStampCmd& c) { f(a, c.stamp); }
template <class A> void io(A& a, SetPlanningEnabledCmd& c) { fb(a, c.on); }
template <class A> void io(A& a, CheatCashCmd& c) { f(a, c.gang); f(a, c.cash); }
// GOCL v4: the street list, u32 count + u32 entity indices.
template <class A> void men(A& a, std::vector<std::uint32_t>& v) {
    std::uint32_t n = static_cast<std::uint32_t>(v.size());
    a.scalar(n);
    if constexpr (std::is_same_v<A, In>) {
        if (!a.ok || (a.b.size() - a.at) / sizeof(std::uint32_t) < n) {
            a.ok = false;
            return;
        }
        v.assign(n, 0);
    }
    for (std::uint32_t& u : v) f(a, u);
}
template <class A> void io(A& a, StreetGroupCmd& c) { f(a, c.gang); men(a, c.men); io(a, c.order); }
template <class A> void io(A& a, StreetStopCmd& c) { f(a, c.gang); men(a, c.men); }

// Default-construct alternative `i` of the variant (the reader's switch).
template <std::size_t I = 0>
bool emplace_index(CmdPayload& p, std::size_t i) {
    if constexpr (I < std::variant_size_v<CmdPayload>) {
        if (i == I) {
            p.template emplace<I>();
            return true;
        }
        return emplace_index<I + 1>(p, i);
    } else {
        return false;
    }
}

constexpr std::uint32_t kMagic = 0x4C434F47u;   // "GOCL"
// Version 2: SnitchBuyCmd = {gang, spy_entity, mask, price, table[3]}. A version-1 log
// still reads, unless it holds a SnitchBuy (its {gang, target} payload cannot be replayed).
// Version 3: core::Order::flags is a u32 (retail's +0x0C dword); v1 / v2 read a u16.
// Version 4 (teamsched round 8): the street verbs' group payloads
// StreetGroupCmd / StreetStopCmd (appended to the variant; earlier indexes unchanged).
// Version 5: an i8 issuing gang after the payload index. Older logs read -1, the one player.
// Version 6: Order's front_col / front_row / recruit_class / target_place / target_org, which
// earlier logs dropped (a bribe of a keeper replayed without its target). Written only when an order
// uses one of them, and always between PCs.
// Version 7: the high byte of SnitchBuyCmd::mask (a game with eight gangs). Written only when it is used, and between PCs.
constexpr std::uint32_t kVersion = 7;

// ---- whose command it is ----------------------------------------------
struct SeatRule {
    const core::World& w;
    int seat;

    bool mine(std::uint32_t gang) const { return static_cast<int>(gang) == seat; }
    bool man(std::uint32_t unit) const {   // his own man, or his retained lawyer / accountant
        const auto& all = w.entities().all();
        if (unit >= all.size() || all[unit].kind != core::EntityKind::Person) return false;
        const core::GangDef& g = w.gangs()[static_cast<std::size_t>(seat)];
        return all[unit].gang == seat || g.attorney_index1 == unit + 1 ||
               g.accountant_index1 == unit + 1;
    }
    bool men(const std::vector<std::uint32_t>& v) const {
        return std::all_of(v.begin(), v.end(), [&](std::uint32_t u) { return man(u); });
    }
    bool captive(std::uint32_t k) const {
        const auto& abs = w.orders().abductions();
        return k < abs.size() && abs[k].captor_index1 != 0 && man(abs[k].captor_index1 - 1);
    }
    bool building(std::uint32_t fc, std::uint32_t fr) const {
        const WorldQueries q(w, nullptr, nullptr, seat);
        return q.biz_ours(q.biz_cell(static_cast<int>(fc), static_cast<int>(fr)));
    }
    static bool wage(std::int32_t v) { return v >= 0 && v <= 0xFFFF; }
    // The job card came from another PC. Everything it points at must exist in this city.
    bool card(const core::Order& o) const {
        const core::CityGrid* g = w.grid();
        if (!g) return false;
        const auto place = [&](std::uint16_t c, std::uint16_t r) {
            return (c == 0xFFFF && r == 0xFFFF) || (c < g->fine_width() && r < g->fine_height());
        };
        const auto raw = static_cast<int>(o.kind);
        if (raw > static_cast<int>(core::OrderKind::WithdrawCampaign) || raw == 0x0A || raw == 0x0B ||
            raw == 0x22 || raw == 0x23 || o.kind == core::OrderKind::Shoot ||
            o.kind == core::OrderKind::ArrestEscort || o.kind == core::OrderKind::Investigate)
            return false;
        const std::size_t cells = std::size_t{o.area.w} * o.area.h;
        const bool sized = (o.area.w == g->width() && o.area.h == g->height()) ||
                           (o.area.w == g->fine_width() && o.area.h == g->fine_height());
        if (o.kind == core::OrderKind::SetUpBusiness && !setup_price(o)) return false;
        const bool area = o.area.bits.empty() || (sized && o.area.bits.size() == (cells + 7) / 8);
        return area && place(o.dest_col, o.dest_row) && place(o.front_col, o.front_row) &&
               o.money >= 0 && o.crew <= 32 &&
               (o.setup_mode <= 3 || o.setup_mode == 6 || o.setup_mode == 7 || o.setup_mode == 9) &&   // B64: the picker's
               o.target_index1 <= w.entities().all().size() &&
               o.target_place <= core::Order::kTargetOrg &&
               (o.target_place != core::Order::kTargetOrg || o.target_org < w.newspaper_orgs().size());
    }

    // A set-up is quoted at the middle cell of the footprint the player chose (0x5B82F0),
    // which the order does not carry: no less than the cheapest block it can lie in.
    bool setup_price(const core::Order& o) const {
        if (!w.economy() || o.dest_col == 0xFFFF) return false;
        std::int32_t least = INT32_MAX;
        for (int r = -5; r <= 5; r += 5)
            for (int c = -5; c <= 5; c += 5) {
                const int fc = o.dest_col + c, fr = o.dest_row + r;
                if (fc < 0 || fr < 0) continue;
                const core::Cell* cell = w.grid()->at(static_cast<std::uint32_t>(fc),
                                                      static_cast<std::uint32_t>(fr));
                if (cell)
                    least = std::min(least, static_cast<std::int32_t>(w.economy()->quote_setup(
                        o.setup_mode, o.bkind, cell->land_value,
                        w.economy()->quote_empty_land(cell->land_value))));
            }
        return least != INT32_MAX && o.money >= least;
    }
    // The other priced cards are quoted here again, so the sender's figure never counts (0 = the
    // order quotes itself when it runs).
    void price(core::Order& o) const {
        const WorldQueries q(w, nullptr, nullptr, seat);
        const int fc = o.dest_col, fr = o.dest_row;
        if (o.kind == core::OrderKind::BuyPremises) o.money = q.buy_quote_at(fc, fr);
        else if (o.kind == core::OrderKind::DeliverMoney) o.money = q.donate_quote_at(fc, fr);
        else if (o.kind == core::OrderKind::BribePerson)
            o.money = o.target_place != core::Order::kTargetEntity
                          ? q.bribe_quote_for_place(o.target_place, o.target_org, fc, fr)
                      : o.target_index1 != 0 ? q.bribe_quote_for(o.target_index1 - 1) : 0;
    }

    // Anything not named here is not a player's verb: the clock, the session knobs, the lobby's
    // name and colour, the per-PC telegram mutes, the cheats and the QA verbs.
    template <class T> bool operator()(const T&) const { return false; }
    bool operator()(const IssueOrderCmd& c) const { return mine(c.gang) && man(c.unit) && card(c.order); }
    bool operator()(const ArmedOrderCmd& c) const { return mine(c.gang) && man(c.unit) && card(c.order); }
    bool operator()(const StopUnitCmd& c) const { return mine(c.gang); }   // the unit: see below
    bool operator()(const StreetGroupCmd& c) const { return mine(c.gang) && men(c.men) && card(c.order); }
    bool operator()(const StreetStopCmd& c) const { return mine(c.gang) && men(c.men); }
    bool operator()(const PlanRemoveCmd& c) const { return mine(c.gang); }
    bool operator()(const SetPayCmd& c) const { return man(c.unit) && wage(c.wage); }
    bool operator()(const SetManagerWageCmd& c) const { return man(c.unit) && wage(c.wage); }
    bool operator()(const PromoteCmd& c) const { return man(c.unit) && wage(c.wage); }
    bool operator()(const AssignTeamCmd& c) const { return man(c.unit) && man(c.leader); }
    bool operator()(const DemoteCmd& c) const { return man(c.unit); }
    bool operator()(const HireCmd& c) const { return c.row >= 0; }   // the issuer's own list decides
    bool operator()(const HireAsMemberCmd& c) const { return c.row >= 0 && man(c.leader); }
    bool operator()(const LieutenantAreaCmd& c) const {
        return c.lieutenant != 0 && man(c.lieutenant - 1);
    }
    bool operator()(const DismissCmd& c) const { return man(c.unit); }
    bool operator()(const KillMemberCmd& c) const { return man(c.unit); }
    bool operator()(const GangCmd& c) const { return mine(c.gang); }
    bool operator()(const BribeOfficialCmd& c) const { return mine(c.gang); }
    bool operator()(const SetEvadeTaxCmd& c) const { return mine(c.gang); }
    bool operator()(const SnitchBuyCmd& c) const { return mine(c.gang) && c.price >= 0; }
    bool operator()(const SetPrisonerCursorCmd& c) const {
        return captive(c.abduction) && c.delta >= -1 && c.delta <= 1;
    }
    bool operator()(const SetPrisonerActionCmd& c) const { return mine(c.gang) && captive(c.abduction); }
    bool operator()(const SetStanceCmd& c) const {
        return mine(c.gang) && !mine(c.rival) && c.rival < w.gangs().size();
    }
    bool operator()(const CellToggleCmd& c) const { return building(c.fc, c.fr); }
    bool operator()(const CellGangCmd& c) const { return c.gang == seat && building(c.fc, c.fr); }
    bool operator()(const ResourceCmd& c) const { return man(c.person) && c.price >= 0; }
    bool operator()(const SetTeamNameCmd& c) const { return man(c.unit); }
};

}  // namespace

std::uint64_t replay_state_hash(const core::World& w) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& [name, sh] : core::debug_save_section_hashes(w)) {
        if (name == "hdr_meta") continue;
        h ^= sh;
        h *= 1099511628211ull;
    }
    return h;
}

static CmdResult apply_payload(SimCommands& sc, const CommandRecord& r) {
#define GOC_APPLY(T, call)                       \
    do {                                         \
        const T* c = as<T>(r);                   \
        return c ? sc.call(*c) : bad_payload();  \
    } while (0)
#define GOC_APPLY0(call)                                         \
    do {                                                         \
        return as<std::monostate>(r) ? sc.call() : bad_payload(); \
    } while (0)
    switch (r.id) {
        case CmdId::None: return bad_payload();
        case CmdId::IssueOrder: GOC_APPLY(IssueOrderCmd, issue_order);
        case CmdId::ArmedMove:
        case CmdId::ArmedKill:
        case CmdId::ArmedAssault:
        case CmdId::ArmedTail:
            // The group verb (GOCL v4); a per-man record replays as written.
            if (const StreetGroupCmd* g = as<StreetGroupCmd>(r)) return sc.street_group_order(*g);
            GOC_APPLY(ArmedOrderCmd, issue_armed_order);
        case CmdId::StopUnit:
            if (const StreetStopCmd* g = as<StreetStopCmd>(r)) return sc.street_stop(*g);
            GOC_APPLY(StopUnitCmd, stop_unit);
        case CmdId::WatchCancelOrder: GOC_APPLY(StopUnitCmd, watch_cancel_order);
        case CmdId::WatchWaitContinue: GOC_APPLY(StopUnitCmd, watch_wait_continue);
        case CmdId::WatchLeaveVehicle: GOC_APPLY(StopUnitCmd, watch_leave_vehicle);
        case CmdId::WatchScatterMark: GOC_APPLY(StopUnitCmd, watch_scatter_mark);
        case CmdId::WatchScatterClear: GOC_APPLY(StopUnitCmd, watch_scatter_clear);
        case CmdId::PayrollDismiss: GOC_APPLY(StopUnitCmd, payroll_dismiss);
        case CmdId::PlanRemove: GOC_APPLY(PlanRemoveCmd, plan_remove);
        case CmdId::PlanBookDup: GOC_APPLY(IssueOrderCmd, plan_book_dup);
        case CmdId::PlanGateBooked: GOC_APPLY(PlanRemoveCmd, plan_gate_booked);
        case CmdId::PayGangster:
        case CmdId::PayHood: GOC_APPLY(SetPayCmd, set_pay);
        case CmdId::SetManagerWage: GOC_APPLY(SetManagerWageCmd, set_manager_wage);
        case CmdId::PromoteMember:
        case CmdId::PromotePoolHood: GOC_APPLY(PromoteCmd, promote);
        case CmdId::AssignTeam: GOC_APPLY(AssignTeamCmd, assign_team);
        case CmdId::DemoteLieutenant: GOC_APPLY(DemoteCmd, demote_lieutenant);
        case CmdId::DemoteMember: GOC_APPLY(DemoteCmd, demote_member);
        case CmdId::HireToPool: GOC_APPLY(HireCmd, hire_to_pool);
        case CmdId::HireAllToPool: GOC_APPLY0(hire_all_to_pool);
        case CmdId::LieutenantArea: GOC_APPLY(LieutenantAreaCmd, toggle_lieutenant_area);
        case CmdId::HireAsLieutenant: GOC_APPLY(HireCmd, hire_as_lieutenant);
        case CmdId::HireAsMember: GOC_APPLY(HireAsMemberCmd, hire_as_member);
        case CmdId::Dismiss: GOC_APPLY(DismissCmd, dismiss);
        case CmdId::KillMember: GOC_APPLY(KillMemberCmd, kill_member);
        case CmdId::BribeOfficial: GOC_APPLY(BribeOfficialCmd, bribe_official);
        case CmdId::EmployPolice: GOC_APPLY(GangCmd, employ_police);
        case CmdId::GoStraight: GOC_APPLY(GangCmd, go_straight);
        case CmdId::ResumeCrime: GOC_APPLY(GangCmd, resume_crime);
        case CmdId::RunForOffice: GOC_APPLY(GangCmd, run_for_office);
        case CmdId::WithdrawCampaign: GOC_APPLY(GangCmd, withdraw_campaign);
        case CmdId::SetEvadeTax: GOC_APPLY(SetEvadeTaxCmd, set_evade_tax);
        case CmdId::SnitchBuy: GOC_APPLY(SnitchBuyCmd, snitch_buy);
        case CmdId::SetPrisonerAction: GOC_APPLY(SetPrisonerActionCmd, set_prisoner_action);
        case CmdId::SetPrisonerCursor: GOC_APPLY(SetPrisonerCursorCmd, set_prisoner_read_cursor);
        case CmdId::SetStance: GOC_APPLY(SetStanceCmd, set_stance);
        case CmdId::SetTrading: {
            // A log written before CellToggleCmd carried id 36 (the old
            // DropProtection) with a CellCmd: replay it as the off arm.
            if (const CellCmd* old = as<CellCmd>(r)) return sc.set_trading({old->fc, old->fr, false});
            GOC_APPLY(CellToggleCmd, set_trading);
        }
        case CmdId::SetRepair: GOC_APPLY(CellToggleCmd, set_repair);
        case CmdId::BookShutdown: GOC_APPLY(CellGangCmd, book_shutdown);
        case CmdId::BookSale: GOC_APPLY(CellGangCmd, book_sale);
        case CmdId::SackManager: GOC_APPLY(CellGangCmd, sack_manager);
        case CmdId::ReturnManager: GOC_APPLY(CellGangCmd, return_manager);
        case CmdId::GiveWeapon: GOC_APPLY(ResourceCmd, give_weapon);
        case CmdId::TakeWeapon: GOC_APPLY(ResourceCmd, take_weapon);
        case CmdId::BuyWeapon: GOC_APPLY(ResourceCmd, buy_weapon);
        case CmdId::SellWeapon: GOC_APPLY(ResourceCmd, sell_weapon);
        case CmdId::GiveVehicle: GOC_APPLY(ResourceCmd, give_vehicle);
        case CmdId::TakeVehicle: GOC_APPLY(ResourceCmd, take_vehicle);
        case CmdId::BuyVehicle: GOC_APPLY(ResourceCmd, buy_vehicle);
        case CmdId::SellVehicle: GOC_APPLY(ResourceCmd, sell_vehicle);
        case CmdId::SetSpeed: GOC_APPLY(SetSpeedCmd, set_speed);
        case CmdId::Pause:
        case CmdId::Unpause: GOC_APPLY(SetPausedCmd, set_paused);
        case CmdId::BeginWeek: GOC_APPLY0(begin_working_week);
        case CmdId::EnterPlanning: GOC_APPLY0(enter_planning);
        case CmdId::SetGangColour: GOC_APPLY(SetGangColourCmd, set_gang_colour);
        case CmdId::ToggleGenMute: GOC_APPLY(ToggleGenMuteCmd, toggle_gen_mute);
        case CmdId::SetEconomyStrength: GOC_APPLY(SetValueCmd, set_economy_strength);
        case CmdId::SetOpponentsAi: GOC_APPLY(SetValueCmd, set_opponents_ai);
        case CmdId::SetHumanGangName: GOC_APPLY(SetHumanGangNameCmd, set_human_gang_name);
        case CmdId::SetTeamName: GOC_APPLY(SetTeamNameCmd, set_team_name);
        case CmdId::SetCareerStamp: GOC_APPLY(SetCareerStampCmd, set_career_stamp);
        case CmdId::SetPlanningEnabled: GOC_APPLY(SetPlanningEnabledCmd, set_planning_enabled);
        case CmdId::CheatCash: GOC_APPLY(CheatCashCmd, cheat_cash);
        case CmdId::QaIssueOrderNow: GOC_APPLY(IssueOrderCmd, qa_issue_order_now);
        case CmdId::QaStockArmory: GOC_APPLY(BuyArmoryCmd, qa_stock_armory);
        case CmdId::QaPlantWorks: GOC_APPLY(CellCmd, qa_plant_works);
    }
#undef GOC_APPLY
#undef GOC_APPLY0
    return bad_payload();
}

CmdResult apply_record(SimCommands& sc, const CommandRecord& r) {
    const int was = sc.set_issuer(r.seat);
    const bool outer = std::exchange(sc.applying_, true);
    CmdResult out = apply_payload(sc, r);
    sc.applying_ = outer;
    sc.set_issuer(was);
    return out;
}

bool player_verb(CmdId id, const CmdPayload& payload) {
    if (is_qa_command(id) || is_clock_command(id) || cmd_channel(id) == CmdChannel::Session)
        return false;
    switch (id) {
        case CmdId::SetGangColour:
        case CmdId::ToggleGenMute:
        case CmdId::SetEconomyStrength:
        case CmdId::SetOpponentsAi:
        case CmdId::SetHumanGangName:
        case CmdId::SetCareerStamp:
        case CmdId::SetPlanningEnabled:
        case CmdId::EnterPlanning:
        case CmdId::CheatCash:
            return false;
        default:
            return !std::holds_alternative<std::monostate>(payload) || id == CmdId::HireAllToPool;
    }
}

bool seat_may_issue(const core::World& w, int seat, const CommandRecord& r) {
    if (seat > 3 || !w.human_gang(seat) || w.seat_out(seat)) return false;
    if (r.id == CmdId::QaIssueOrderNow) return false;   // shares a player's payload
    if (std::holds_alternative<std::monostate>(r.payload)) return r.id == CmdId::HireAllToPool;
    const SeatRule rule{w, seat};
    // The price is the city's, never the sender's: what the page would have quoted.
    if (const ResourceCmd* c = as<ResourceCmd>(r)) {
        const bool gun = r.id == CmdId::BuyWeapon || r.id == CmdId::SellWeapon;
        const bool car = r.id == CmdId::BuyVehicle || r.id == CmdId::SellVehicle;
        if (gun || car) {
            const int rows = gun ? core::World::kResKinds : core::World::kResVehicleRows;
            if (c->item < 0 || c->item >= rows) return false;
            const int full = gun ? core::World::res_weapon_price(c->item, w.arms_percent())
                                 : core::World::res_vehicle_price(c->item, w.arms_percent());
            const bool sale = r.id == CmdId::SellWeapon || r.id == CmdId::SellVehicle;
            if (c->price != (sale ? full >> 1 : full)) return false;
        }
    }
    if (const SnitchBuyCmd* c = as<SnitchBuyCmd>(r))
        if ((c->mask >> (w.gang_slots().n + 1)) != 0 || c->price != w.snitch_offer(c->spy_entity, c->mask, static_cast<std::size_t>(seat)))
            return false;
    // The payroll's unit is a policeman on the gang's own lawyer's list (core tests it); every
    // other stop / watch verb names the player's man.
    if (const StopUnitCmd* c = as<StopUnitCmd>(r))
        return rule(*c) && (r.id == CmdId::PayrollDismiss || rule.man(c->unit));
    return std::visit(rule, r.payload);
}

CmdResult apply_seat_record(SimCommands& sc, const core::World& w, int seat, const CommandRecord& r) {
    if (!seat_may_issue(w, seat, r)) {
        CmdResult out;
        out.reason = "not yours";
        return out;
    }
    CommandRecord mine = r;
    mine.seat = static_cast<std::int8_t>(seat);
    // The flag bits the running order keeps for itself are never the player's to set.
    std::visit([&](auto& c) {
        if constexpr (requires { c.order; }) {
            SeatRule{w, seat}.price(c.order);
            c.order.flags &= ~(core::kOrderDone | core::kOrderFbiDetail | core::kOrderPoliceSquad |
                               core::kOrderPhaseMask);
        }
    }, mine.payload);
    return apply_record(sc, mine);
}

ReplayResult replay(core::World& world, SimCommands& sc,
                    const CommandLog& log, std::uint64_t end_tick) {
    ReplayResult out;
    if (log.start_hash != 0 && replay_state_hash(world) != log.start_hash) {
        out.error = "start state differs from the recording's";
        return out;
    }
    // One tick per pump; a run of empty pumps means the world is parked
    // (paused / the planning halt) short of the target — only a command
    // could release it, so the start diverged. (One empty pump can be FP
    // dust in the accumulator.)
    const auto run_to = [&](std::uint64_t tick) -> bool {
        int idle = 0;
        while (world.sim_ticks() < tick) {
            if (world.advance(world.scheduler().tick_seconds()) == 0) {
                if (++idle > 4) return false;
            } else {
                idle = 0;
            }
        }
        return true;
    };
    for (const CommandRecord& r : log.records()) {
        if (!run_to(r.tick)) {
            out.error = "parked short of tick " + std::to_string(r.tick);
            return out;
        }
        if (world.sim_ticks() != r.tick) {
            out.error = "passed tick " + std::to_string(r.tick);
            return out;
        }
        apply_record(sc, r);
        ++out.applied;
    }
    if (end_tick > world.sim_ticks() && !run_to(end_tick)) {
        out.error = "parked short of the end tick";
        return out;
    }
    out.ok = true;
    return out;
}

std::vector<std::uint8_t> encode_command(CmdId id, const CmdPayload& payload) {
    std::vector<std::uint8_t> buf;
    Out o{buf, kVersion};
    o.scalar(static_cast<std::uint16_t>(id));
    o.scalar(static_cast<std::uint8_t>(payload.index()));
    CmdPayload copy = payload;
    std::visit([&](auto& p) { io(o, p); }, copy);
    return buf;
}

bool decode_command(std::span<const std::uint8_t> bytes, CmdId& id, CmdPayload& payload) {
    In in{bytes, kVersion};
    std::uint16_t raw = 0;
    std::uint8_t idx = 0;
    in.scalar(raw);
    in.scalar(idx);
    CmdPayload p;
    if (!in.ok || !emplace_index(p, idx)) return false;
    std::visit([&](auto& v) { io(in, v); }, p);
    if (!in.ok || in.at != bytes.size()) return false;
    id = static_cast<CmdId>(raw);
    payload = std::move(p);
    return true;
}

std::vector<std::uint8_t> serialize(const CommandLog& log) {
    std::vector<std::uint8_t> buf;
    Out o{buf};
    // The seat byte (v5) only when a log carries seats: a one-player log stays a v4 file.
    const bool seats = std::any_of(log.records().begin(), log.records().end(),
                                   [](const CommandRecord& r) { return r.seat >= 0; });
    o.scalar(kMagic);
    const bool full = std::any_of(log.records().begin(), log.records().end(),
                                  [](const CommandRecord& r) { return v6_fields(r); });
    const bool wide = std::any_of(log.records().begin(), log.records().end(), [](const CommandRecord& r) {
        const auto* c = std::get_if<SnitchBuyCmd>(&r.payload);
        return c && c->mask > 0xFF;
    });
    o.version = wide ? 7u : full ? 6u : seats ? 5u : 4u;
    o.scalar(o.version);
    o.scalar(log.start_hash);
    o.scalar(static_cast<std::uint64_t>(log.records().size()));
    for (const CommandRecord& r : log.records()) {
        o.scalar(r.tick);
        o.scalar(static_cast<std::uint16_t>(r.id));
        o.scalar(static_cast<std::uint8_t>(r.payload.index()));
        if (o.version >= 5) o.scalar(r.seat);
        CmdPayload copy = r.payload;
        std::visit([&](auto& p) { io(o, p); }, copy);
    }
    return buf;
}

bool deserialize(std::span<const std::uint8_t> bytes, CommandLog& out) {
    In in{bytes};
    std::uint32_t magic = 0, version = 0;
    std::uint64_t hash = 0, n = 0;
    in.scalar(magic);
    in.scalar(version);
    in.scalar(hash);
    in.scalar(n);
    if (!in.ok || magic != kMagic || version < 1 || version > kVersion) return false;
    in.version = version;
    CommandLog log;
    log.start_hash = hash;
    for (std::uint64_t i = 0; i < n; ++i) {
        CommandRecord r;
        std::uint16_t id = 0;
        std::uint8_t idx = 0;
        in.scalar(r.tick);
        in.scalar(id);
        in.scalar(idx);
        if (version >= 5) in.scalar(r.seat);
        if (!in.ok || !emplace_index(r.payload, idx)) return false;
        if (version == 1 && std::holds_alternative<SnitchBuyCmd>(r.payload)) return false;   // gate
        r.id = static_cast<CmdId>(id);
        std::visit([&](auto& p) { io(in, p); }, r.payload);
        if (!in.ok) return false;
        log.records().push_back(std::move(r));
    }
    if (in.at != bytes.size()) return false;
    out = std::move(log);
    return true;
}

}  // namespace goc::game
