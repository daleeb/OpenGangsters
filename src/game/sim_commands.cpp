// The UI -> simulation command seam (see sim_commands.h). Every body
// below is the app's former inline code, moved verbatim (the UI keeps its
// selection derivation, dialogs, cues and status lines; the world writes and
// the world-side rules live here).
#include "game/sim_commands.h"

#include <algorithm>
#include <utility>

#include "core/fire/appearance_gen.h"   // qa_plant_works
#include "core/sim/command_tabs.h"     // The gang page tabs
#include "game/armed_orders.h"
#include "game/command_log.h"
#include "game/sound_events.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"

namespace goc::game {

namespace {

CmdResult done() {
    CmdResult r;
    r.ok = true;
    return r;
}
CmdResult refused(std::string reason = {}, int refusal = core::kRefusalNone) {
    CmdResult r;
    r.reason = std::move(reason);
    r.refusal = refusal;
    return r;
}

// The armed verb's id by its order kind (2.2, the armed_orders.h evidence table).
CmdId armed_id(core::OrderKind kind) {
    for (int m = 0; m < 4; ++m)
        if (kArmedOrderModes[m].kind == kind)
            return static_cast<CmdId>(0x0100 | kArmedOrderModes[m].net_cmd);
    return CmdId::ArmedMove;
}

}  // namespace

// ---- the command log ------------------------------------------------
template <class T>
void SimCommands::note(const T& payload) {
    if (log_) log_->stage(w_.sim_ticks(), CmdPayload{payload}, w_.multiplayer() ? issuer() : -1);
}
void SimCommands::note() {
    if (log_) log_->stage(w_.sim_ticks(), CmdPayload{}, w_.multiplayer() ? issuer() : -1);
}
void SimCommands::commit_log(CmdId id) { log_->commit(id); }

// ---- presentation feed drains -----------------------------------------------

std::vector<core::Telegram> SimCommands::take_telegrams() {
    auto& built = w_.telegram_feed().composed();
    std::vector<core::Telegram> out = std::move(built);
    built.clear();
    return out;
}

std::vector<std::uint32_t> SimCommands::take_retired_telegrams() {
    auto& gone = w_.telegram_feed().retired();
    std::vector<std::uint32_t> out = std::move(gone);
    gone.clear();
    return out;
}

void SimCommands::erase_telegram(std::uint32_t id) {
    w_.telegram_feed().erase(id);
}

std::uint32_t SimCommands::telegram_purges() const { return w_.telegram_feed().purges(); }
std::uint32_t SimCommands::telegram_purge_mark() const {
    return w_.telegram_feed().purge_mark();
}

// ---- orders -------------------------------------------------------------------

// The planning-vs-live routing the book tray and the armed click shared:
// PLANNING books into the week plan (World::plan_assign — the begin-week
// muster releases it), otherwise the unit's queue is replaced.
// Both paths run the 0x5B9C00 booking gate first (0x4917D0
// GroupTime, World::booking_refusal) — a refused order is not kept and the
// result carries the 0x5BBEE0 reason for the order-refused voice.
// A -10 hands the 0x492E80 trim back (0x5B9C00 copies the trimmed
// area into the job card, +11768) on both paths.
int SimCommands::route_order(std::size_t gang, std::size_t unit,
                             const core::Order& o, core::Order* trimmed) {
    // (the user's ruling 2026-11-29): a dead lieutenant keeps his
    // page tab until the rollover. No verb on the card tests the holder's life (the
    // booking 0x5B9C00, the check 0x4917D0 and the submit 0x5B9A00 hold no +0x24 & 0x38000000
    // test), so a dead, not-yet-delisted tab holder of the human gang books like a live man;
    // the order never runs (his tick 0x4C3DD0 @0x4C3E2D-@0x4C3E3C takes the live arm only for
    // life 0 / 0x20000000; the OrderSystem slot tick skips a non-alive unit) and the
    // rollover's release drops him with his orders. A dead man with no tab (not of the human
    // gang, or delisted) has no card to book on: refused as before (CHOICE, named).
    {
        const auto& all = w_.entities().all();
        if (unit < all.size() && all[unit].kind == core::EntityKind::Person && !all[unit].alive &&
            (all[unit].delisted || !w_.human_member_tab(unit)))
            return core::kRefusalNotEnoughPeople;
    }
    // 0x5B9C00 the lawyer's card runs 0x760880 over his whole list.
    if (o.kind == core::OrderKind::EmployPolice && gang < w_.gangs().size() &&
        w_.gangs()[gang].attorney_index1 == unit + 1) {
        const int lr = w_.lawyer_list_refusal(gang, o);
        if (lr != core::kRefusalNone) return lr;
    }
    if (w_.planning()) return w_.plan_assign(gang, unit, o, trimmed);
    w_.book_team_bomb(gang, unit, o);   // 0x5B9C00 @0x5BA03E
    core::Order probe = o;
    const int r = w_.booking_refusal(gang, unit, probe);
    if (r != core::kRefusalNone) {
        if (trimmed && r == core::kRefusalOnlyThisMuch) *trimmed = probe;
        return r;
    }
    w_.orders().clear(unit);
    w_.orders().assign(unit, o);
    w_.accountant_post(gang, unit, o.kind);
    return core::kRefusalNone;
}

CmdResult SimCommands::issue_order(const IssueOrderCmd& c) {
    if (diverting()) return divert_(CmdId::IssueOrder, c);
    note(c);
    core::Order trimmed;
    const int r = route_order(c.gang, c.unit, c.order, &trimmed);
    if (r != core::kRefusalNone) {
        CmdResult res = refused({}, r);
        if (r == core::kRefusalOnlyThisMuch) res.area = trimmed.area;
        return fire(CmdId::IssueOrder, res);
    }
    return fire(CmdId::IssueOrder, done());
}

CmdResult SimCommands::issue_armed_order(const ArmedOrderCmd& c) {
    if (diverting()) return divert_(armed_id(c.order.kind), c);
    note(c);
    // The id is the armed row's entity sub-command (the
    // armed_orders.h evidence table): kill 11 / assault 12 / tail 13 /
    // move-to 10.
    CmdId id = CmdId::ArmedMove;
    for (int m = 0; m < 4; ++m)
        if (kArmedOrderModes[m].kind == c.order.kind) {
            id = static_cast<CmdId>(0x0100 | kArmedOrderModes[m].net_cmd);
            break;
        }
    // (lane ORD7): every armed verb ends in 0x6DA370 (0x70C780 / 0x70CB40 / 0x70CF00
    // via 0x40277A; a network client's cmd 11 reaches it through 0x6DDF40). For kind 26 it
    // tests each listed crew head's own +0xC4 (a tag-29 man's head is his +0xBC, else
    // himself): a gun code 1 / 2 / 3 / 9 / 10 passes, anything else issues nothing,
    // the man keeps his order and, for the local gang, says bark 9. A head that
    // passes goes to 0x6DA6D0, the group dispatch: there is no 0x4917D0 (GroupTime, the
    // armory / time refusals) on this path. Planning keeps the recode's week-plan routing.
    const auto& all = w_.entities().all();
    if (c.order.kind == core::OrderKind::KillPerson && c.unit < all.size()) {
        const core::Entity& man = all[c.unit];
        std::size_t head = c.unit;
        if (man.raw_tag == 29 && man.head_index1 != 0 && man.head_index1 <= all.size())
            head = man.head_index1 - 1;
        if (!core::is_gun_code(all[head].weapon)) {
            if (static_cast<int>(c.gang) == human_gang_idx(w_))
                w_.push_order_bark(static_cast<std::uint32_t>(head), 9);
            return fire(id, refused({}, core::kRefusalNone));
        }
    }
    if (!w_.planning()) {
        if (c.unit >= all.size() ||
            (all[c.unit].kind == core::EntityKind::Person && !all[c.unit].alive))
            return fire(id, refused({}, core::kRefusalNotEnoughPeople));
        w_.orders().clear(c.unit);
        // 0x6DA6D0 hands every armed verb's order as a copy with +0x0C |= 0x80
        // (the one riding head, the group's head; its other order writes
        // are sub_4036E8(0) clears, L755 / L950).
        core::Order o = c.order;
        o.flags |= core::kOrderCopy80;
        w_.orders().assign(c.unit, o);
        return fire(id, done());
    }
    const int r = route_order(c.gang, c.unit, c.order);
    if (r != core::kRefusalNone) return fire(id, refused({}, r));
    return fire(id, done());
}

CmdResult SimCommands::street_group_order(const StreetGroupCmd& c) {
    if (diverting()) return divert_(armed_id(c.order.kind), c);
    note(c);
    CmdId id = CmdId::ArmedMove;
    for (int m = 0; m < 4; ++m)
        if (kArmedOrderModes[m].kind == c.order.kind) {
            id = static_cast<CmdId>(0x0100 | kArmedOrderModes[m].net_cmd);
            break;
        }
    const auto& all = w_.entities().all();
    if (w_.planning()) {
        // The recode's planning routing, per listed man (issue_armed_order's planning arm).
        bool any = false;
        int last = core::kRefusalNone;
        for (const std::uint32_t u : c.men) {
            if (u >= all.size()) continue;
            if (c.order.kind == core::OrderKind::KillPerson) {
                std::size_t head = u;
                if (all[u].raw_tag == 29 && all[u].head_index1 != 0 &&
                    all[u].head_index1 <= all.size())
                    head = all[u].head_index1 - 1;
                if (!core::is_gun_code(all[head].weapon)) {
                    if (static_cast<int>(c.gang) == human_gang_idx(w_))
                        w_.push_order_bark(static_cast<std::uint32_t>(head), 9);
                    continue;
                }
            }
            last = route_order(c.gang, u, c.order);
            if (last == core::kRefusalNone) any = true;
        }
        return fire(id, any ? done() : refused({}, last));
    }
    std::vector<std::size_t> sel(c.men.begin(), c.men.end());
    const int heads = w_.street_group_order(c.gang, sel, c.order);
    return fire(id, heads > 0 ? done() : refused());
}

CmdResult SimCommands::street_stop(const StreetStopCmd& c) {
    if (diverting()) return divert_(CmdId::StopUnit, c);
    note(c);
    if (w_.planning()) {
        for (const std::uint32_t u : c.men) {
            w_.plan_clear_unit(c.gang, u);
            w_.orders().clear(u);
        }
        return fire(CmdId::StopUnit, done());
    }
    // 0x70D680 @0x70D8A6-@0x70D903: a fresh 0x566900(0, 1) (kind 0, place (-1, -1) by 0x606340),
    // +8 |= 2 | 0x10 | 0x100, kind byte := 0, then 0x40277A = 0x6DA370 on the list.
    core::Order o;
    o.kind = core::OrderKind::GoTo;
    // Teamsched r21: flag 0x100 is the GoTo exec's phase-0 back-off arm (0x4CB870): the copy's
    // place (snapped to the corner spot by 0x6DA6D0) is overwritten by the point 15 cells off, which is
    // what he walks (kOrderFleeHost keys OrderSystem's arm).
    o.flags = core::kOrderAggressive | core::kOrderPlanned | core::kOrderNoDistract |
              core::kOrderFleeHost;
    o.dest_col = 0xFFFF;
    o.dest_row = 0xFFFF;
    std::vector<std::size_t> sel(c.men.begin(), c.men.end());
    const int heads = w_.street_group_order(c.gang, sel, o);
    return fire(CmdId::StopUnit, heads > 0 ? done() : refused());
}

void SimCommands::street_ack(std::uint32_t gang, const std::vector<std::size_t>& men,
                             core::OrderKind kind) {
    // 0x6DA6D0: the planning halt has no 0x6DA6D0 call (the week plan books
    // through 0x48FF60); the ack is the local gang's (@0x6DBAF5).
    if (w_.planning() || static_cast<int>(gang) != human_gang_idx(w_)) return;
    const auto& all = w_.entities().all();
    const auto head_of = [&](std::size_t m) {
        std::size_t head = m;
        if (all[m].raw_tag == 29 && all[m].head_index1 != 0 &&
            all[m].head_index1 <= all.size())
            head = all[m].head_index1 - 1;
        return head;
    };
    std::vector<std::size_t> heads;
    for (const std::size_t m : men) {
        if (m >= all.size()) continue;
        const std::size_t head = head_of(m);
        if (std::find(heads.begin(), heads.end(), head) == heads.end()) heads.push_back(head);
    }
    for (const std::size_t head : heads) {
        // 0x6DA370: a Kill head without a gun was refused (bark 9), no order.
        if (kind == core::OrderKind::KillPerson && !core::is_gun_code(all[head].weapon))
            continue;
        // 0x6DA6D0: the group's rank-28 / 31 members; exactly one and he
        // is riding a car (vt+0xA4 = 0x5DDD60) -> the order goes to him whole, no ack.
        int ranked = 0;
        std::size_t last = head;
        for (const std::size_t m : men) {
            if (m >= all.size() || head_of(m) != head) continue;
            if (all[m].raw_tag == 28 || all[m].raw_tag == 31) {
                ++ranked;
                last = m;
            }
        }
        if (ranked == 1 && all[last].aboard) continue;
        w_.push_order_bark(static_cast<std::uint32_t>(head), core::World::kBarkAckMarker);
    }
}

CmdResult SimCommands::stop_unit(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::StopUnit, c);
    note(c);
    // ArmedOrder_StopSelection 0x70D680: drop every order NOW (kind 0,
    // flags 2|0x10|0x100, no target = the order-book STOP verb).
    if (w_.planning()) w_.plan_clear_unit(c.gang, c.unit);
    w_.orders().clear(c.unit);
    w_.clear_accountant_post(c.unit);   // 0x4C0E00
    return fire(CmdId::StopUnit, done());
}

// 0x487EF0 cases 14-16, the single-player
// arm - applied at once, a dead man (0x38000000) skipped by the core verbs.
CmdResult SimCommands::watch_cancel_order(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::WatchCancelOrder, c);
    note(c);
    return fire(CmdId::WatchCancelOrder,
                w_.orders().cancel_current(c.unit) ? done() : refused());
}

CmdResult SimCommands::watch_wait_continue(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::WatchWaitContinue, c);
    note(c);
    // Case 15: a current kind-0x1E order -> 0x4DC2E0 (release), else
    // 0x4DC130 (the hold).
    const core::OrderQueue* q = w_.orders().queue(c.unit);
    const core::Order* cur = q ? q->current() : nullptr;
    const bool ok = (cur && cur->kind == core::OrderKind::GuardPosition)
                        ? w_.orders().release_hold(c.unit)
                        : w_.orders().wait_hold(c.unit);
    return fire(CmdId::WatchWaitContinue, ok ? done() : refused());
}

CmdResult SimCommands::watch_leave_vehicle(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::WatchLeaveVehicle, c);
    note(c);
    // Case 16: only while his current order rides a car (sub-goal type 10;
    // the recode's `aboard` on a bound car), then 0x4DC320 -> 0x4DC130.
    const auto& all = w_.entities().all();
    const core::OrderQueue* q = w_.orders().queue(c.unit);
    const bool riding = c.unit < all.size() && all[c.unit].aboard &&
                        all[c.unit].vehicle_index1 != 0 && q &&
                        q->has_current();
    const bool ok = riding && w_.orders().wait_hold(c.unit);
    return fire(CmdId::WatchLeaveVehicle, ok ? done() : refused());
}

CmdResult SimCommands::watch_scatter_mark(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::WatchScatterMark, c);
    note(c);
    return fire(CmdId::WatchScatterMark,
                w_.set_watch_scatter(c.unit, true) ? done() : refused());
}

CmdResult SimCommands::watch_scatter_clear(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::WatchScatterClear, c);
    note(c);
    return fire(CmdId::WatchScatterClear,
                w_.set_watch_scatter(c.unit, false) ? done() : refused());
}

CmdResult SimCommands::plan_remove(const PlanRemoveCmd& c) {
    if (diverting()) return divert_(CmdId::PlanRemove, c);
    note(c);
    CmdResult r;
    r.ok = w_.plan_remove(c.gang, c.entry);
    r.refusal = w_.last_cancel_refusal();   // 0x5BA630: the re-run's voiced code
    return fire(CmdId::PlanRemove, r);
}

CmdResult SimCommands::plan_book_dup(const IssueOrderCmd& c) {
    if (diverting()) return divert_(CmdId::PlanBookDup, c);
    note(c);
    CmdResult r;
    if (!w_.planning()) return fire(CmdId::PlanBookDup, r);
    const std::size_t idx = w_.plan_book_raw(c.gang, c.unit, c.order);
    if (idx == SIZE_MAX) return fire(CmdId::PlanBookDup, r);
    w_.plan_group_time(c.gang, c.unit);   // 0x5B9C00 L139: the verdict is dropped
    r.ok = true;
    r.amount = static_cast<std::int64_t>(idx);
    return fire(CmdId::PlanBookDup, r);
}

CmdResult SimCommands::plan_gate_booked(const PlanRemoveCmd& c) {
    if (diverting()) return divert_(CmdId::PlanGateBooked, c);
    note(c);
    CmdResult r;
    core::Order trimmed;
    const int rc = w_.plan_gate_booked(c.gang, c.entry, &trimmed);
    r.ok = rc == core::kRefusalNone;
    r.refusal = rc;
    if (rc == core::kRefusalOnlyThisMuch) r.area = trimmed.area;
    return fire(CmdId::PlanGateBooked, r);
}

// ---- the roster verbs ------------------------------------------------------------

CmdResult SimCommands::set_pay(const SetPayCmd& c) {
    if (diverting()) return divert_(CmdId::PayGangster, c);
    note(c);
    auto& all = w_.entities_mutable().all_mutable();
    if (c.unit >= all.size()) return fire(CmdId::PayGangster, refused());
    core::Entity& me = all[c.unit];
    const CmdId id = me.raw_tag == 29 ? CmdId::PayHood : CmdId::PayGangster;
    me.wage = static_cast<std::uint16_t>(c.wage);
    CmdResult r = done();
    r.amount = me.wage;
    return fire(id, r);
}

// The retail widget-410 commit (Order_SetManagerWage 0x686220 SP path ->
// Person_SetWagePaid 0x4633B0 = person+0x7E). The weekly wage bill
// (Gang_ComputeWeeklyWageBill 0x6D3B20 = gang_finance's e.wage sum)
// consumes the field on the next payroll; nothing else to plumb.
CmdResult SimCommands::set_manager_wage(const SetManagerWageCmd& c) {
    if (diverting()) return divert_(CmdId::SetManagerWage, c);
    note(c);
    auto& all = w_.entities_mutable().all_mutable();
    if (c.unit >= all.size()) return fire(CmdId::SetManagerWage, refused());
    core::Entity& e = all[c.unit];
    e.wage = static_cast<std::uint16_t>(std::clamp(c.wage, 1, 999));
    CmdResult r = done();
    r.amount = e.wage;
    return fire(CmdId::SetManagerWage, r);
}

// Promote commit (GangPage_Promote*Confirm 0x5EDA60/0x5EDB40 YES): the
// wage through the same entity field the manager-wage page commits
// (person +0x7E = Entity::wage) and the 29 -> 28 retag (the AI/meetings
// promotion convention). The pool-hood drop is retail cmd 9, the team-row
// drop cmd 6.
CmdResult SimCommands::promote(const PromoteCmd& c) {
    if (diverting()) return divert_(CmdId::PromoteMember, c);
    note(c);
    // The rule is core::World::promote_member; the CmdId (pool
    // hood vs team member) is classified off the pre-commit entity.
    if (!w_.human_member_live(c.unit))
        return fire(CmdId::PromotePoolHood, refused());
    const CmdId id = w_.entities().all()[c.unit].crew_leader_index1 == 0
                         ? CmdId::PromotePoolHood
                         : CmdId::PromoteMember;
    return fire(id, w_.promote_member(c.unit, c.wage) ? done() : refused());
}

// Assign a pool hood to a lieutenant's team (GangPage_AssignHoodToTeam
// 0x67ED30): unlink from the pool, attach to the leader — gate team
// members < 9.
CmdResult SimCommands::assign_team(const AssignTeamCmd& c) {
    if (diverting()) return divert_(CmdId::AssignTeam, c);
    note(c);
    const int r = w_.assign_to_team(c.unit, c.leader);   // rule
    if (r == core::World::kTeamFull)
        return fire(CmdId::AssignTeam, refused("team full (9)"));
    return fire(CmdId::AssignTeam, r == 0 ? done() : refused());
}

// Demote a lieutenant back to the pool (GangPage_DemoteLieutenant 0x67D340,
// local 0x67D3D0): the team disperses and the lieutenant rebuilds as a plain
// hood (the recode keeps the entity and flips the tag — the meetings-
// demotion pattern).
CmdResult SimCommands::demote_lieutenant(const DemoteCmd& c) {
    if (diverting()) return divert_(CmdId::DemoteLieutenant, c);
    note(c);
    const int wage = w_.demote_lieutenant(c.unit);   // rule
    if (wage < 0) return fire(CmdId::DemoteLieutenant, refused());
    CmdResult r = done();
    r.amount = wage;
    return fire(CmdId::DemoteLieutenant, r);
}

// Demote a team member to the pool (GangPage_DemoteMemberToPool 0x67E330,
// local 0x67E3F0): detach the leader ref, back into the unassigned pool.
CmdResult SimCommands::demote_member(const DemoteCmd& c) {
    if (diverting()) return divert_(CmdId::DemoteMember, c);
    note(c);
    return fire(CmdId::DemoteMember,   // rule
                w_.demote_team_member(c.unit) ? done() : refused());
}

// The hire verbs' silent stale-row guard - a drop or a
// confirm can outlive the next Begin's release of the list (0x6D6860
// @0x6D6A28): no such listed man = no hire, no refusal voice.
bool SimCommands::hire_row_open(int row) const {
    if (row < 0) return false;
    const std::vector<std::size_t> listed = w_.human_listed(issuer());
    return std::find(listed.begin(), listed.end(), static_cast<std::size_t>(row)) !=
           listed.end();
}

// The personnel page's 155 + the spine drop: net cmd 26 (0x6813A0 -> 0x681460).
CmdResult SimCommands::hire_to_pool(const HireCmd& c) {
    if (diverting()) return divert_(CmdId::HireToPool, c);
    note(c);
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row), core::World::ListedHire::Pool,
                        SIZE_MAX, issuer()))
        return fire(CmdId::HireToPool, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    return fire(CmdId::HireToPool, r);
}

CmdResult SimCommands::toggle_lieutenant_area(const LieutenantAreaCmd& c) {
    if (diverting()) return divert_(CmdId::LieutenantArea, c);
    note(c);
    const int n = w_.toggle_lieutenant_area(c.lieutenant, c.bc0, c.br0, c.bc1, c.br1);
    CmdResult r = n > 0 ? done() : refused();
    r.amount = n;
    return fire(CmdId::LieutenantArea, r);
}

CmdResult SimCommands::hire_all_to_pool() {
    if (diverting()) return divert_(CmdId::HireAllToPool, {});
    note();
    const int n = w_.hire_listed_all_to_pool(issuer());   // cmd 47 0x681980 (core)
    CmdResult r = n > 0 ? done() : refused();
    r.amount = n;
    return fire(CmdId::HireAllToPool, r);
}

// Tab drop / 157 (PersonnelPage_HireAsLieutenantConfirm 0x5EDC40 YES): net
// cmd 16 (0x680DC0 -> 0x680E40): the hood rebuilt as a 0x284 class-31 record,
// whose 0x460A20 quote is the "$50 extra" (base 100 for 50).
CmdResult SimCommands::hire_as_lieutenant(const HireCmd& c) {
    if (diverting()) return divert_(CmdId::HireAsLieutenant, c);
    note(c);
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row),
                        core::World::ListedHire::Lieutenant, SIZE_MAX, issuer()))
        return fire(CmdId::HireAsLieutenant, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    r.amount = w_.entities().all()[r.entity].wage;
    return fire(CmdId::HireAsLieutenant, r);
}

// Band drop / 159 (PersonnelPage_HireAsMemberConfirm 0x5EDE80): net cmd 15
// (0x6808C0 -> 0x680980) into the leader's team (0x48DE90); gate team
// members < 9 (the 159 ladder, +5254 = 2 on a full team).
CmdResult SimCommands::hire_as_member(const HireAsMemberCmd& c) {
    if (diverting()) return divert_(CmdId::HireAsMember, c);
    note(c);
    const auto& all = w_.entities().all();
    if (c.leader >= all.size()) return fire(CmdId::HireAsMember, refused());
    // (group D): 0x6808C0 / 0x680980 take the gang page's
    // selected tab (page +0x158 + 0x214 * +0x13C), a man of the command's +0xFC list
    // (0x5FF5E0 @0x5FF644-@0x5FF66F), whose 0x284 team method 0x48DE90 takes the hire: never the
    // boss (class 30; was: any tag 28 / 31 man).
    if (!core::is_command_tab(w_, all[c.leader].gang, c.leader))
        return fire(CmdId::HireAsMember, refused());
    if (ui::team_size(all, c.leader) >= 9)
        return fire(CmdId::HireAsMember, refused("team full (9)"));
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row), core::World::ListedHire::Team,
                        c.leader, issuer()))
        return fire(CmdId::HireAsMember, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    return fire(CmdId::HireAsMember, r);
}

CmdResult SimCommands::dismiss(const DismissCmd& c) {
    if (diverting()) return divert_(CmdId::Dismiss, c);
    note(c);
    // The Sack 0x67C390 tests no life: the dead,
    // not-yet-delisted tab holder is released now (orders cancelled, off the gang lists, his
    // tab rebuilt away, 0x5FF5E0). A dead man with no tab stays refused (CHOICE, named).
    {
        const auto& all = w_.entities().all();
        if (c.unit < all.size() && all[c.unit].kind == core::EntityKind::Person &&
            !all[c.unit].alive && (all[c.unit].delisted || !w_.human_member_tab(c.unit)))
            return fire(CmdId::Dismiss, refused());
    }
    w_.dismiss(c.unit);
    return fire(CmdId::Dismiss, done());
}

// The card KILL commit (the retail 'f' dialog verb).
CmdResult SimCommands::kill_member(const KillMemberCmd& c) {
    if (diverting()) return divert_(CmdId::KillMember, c);
    note(c);
    if (!w_.card_kill(c.unit)) return fire(CmdId::KillMember, refused());
    // Retail's ordered execution (0x680730 local branch -> 0x680810 / 0x67C7B0) is
    // voice-only: the management book's one voice, ManDie / WomenDie by the victim's +0x28 bit
    // 0, flat, wherever the camera is, dropped while the book's voice handle is busy.
    // Only on the PC of the player who ordered it.
    if (snd_ && issuer() == w_.local_gang() && c.unit < w_.entities().all().size())
        snd_->play_book_voice(
            death_rel_path(snd_->voice_female(w_.entities().all()[c.unit], c.unit)));
    return fire(CmdId::KillMember, done());
}

// ---- lawyer / accountant / diplomacy -----------------------------------------------

CmdResult SimCommands::bribe_official(const BribeOfficialCmd& c) {
    if (diverting()) return divert_(CmdId::BribeOfficial, c);
    note(c);
    // (lane LAW2): books the lawyer's kind-41 order; the price is paid at his answer.
    const int q = w_.bribe_official_quote(c.gang, c.target, c.official_index1);
    int refusal = core::kRefusalNone;
    if (w_.bribe_official(c.gang, c.target, c.official_index1, &refusal)) {
        CmdResult r = done();
        r.amount = q;
        return fire(CmdId::BribeOfficial, r);
    }
    // Retail prints nothing (0x5BBEE0 is voice only; OrderFailed.xtx is dead): the 0x760880
    // verdict (-7 cash / -1 time) rides the result, a structural failure books nothing silently.
    return fire(CmdId::BribeOfficial, refused({}, refusal));
}

CmdResult SimCommands::employ_police(const GangCmd& c) {
    if (diverting()) return divert_(CmdId::EmployPolice, c);
    note(c);
    const int q = w_.employ_police_quote(c.gang);
    if (w_.employ_police(c.gang)) {
        CmdResult r = done();
        r.amount = q;
        return fire(CmdId::EmployPolice, r);
    }
    return fire(CmdId::EmployPolice, refused());   // No recode text
}

CmdResult SimCommands::go_straight(const GangCmd& c) {
    if (diverting()) return divert_(CmdId::GoStraight, c);
    note(c);
    CmdResult r;
    r.ok = w_.politics_go_straight(c.gang);
    // The lawyer's 0x760880 case 0x27 reason (0x761B00 -7/-11).
    if (!r.ok) r.refusal = w_.lawyer_order_refusal(c.gang, core::OrderKind::GoStraight);
    return fire(CmdId::GoStraight, r);
}

CmdResult SimCommands::resume_crime(const GangCmd& c) {
    if (diverting()) return divert_(CmdId::ResumeCrime, c);
    note(c);
    w_.politics_resume_crime(c.gang);
    return fire(CmdId::ResumeCrime, done());
}

CmdResult SimCommands::run_for_office(const GangCmd& c) {
    if (diverting()) return divert_(CmdId::RunForOffice, c);
    note(c);
    CmdResult r;
    r.ok = w_.politics_run_for_office(c.gang);
    // 0x760880 case 0x28 (-9 silent / -1 / -8 / -7).
    if (!r.ok) r.refusal = w_.lawyer_order_refusal(c.gang, core::OrderKind::RunForOffice);
    return fire(CmdId::RunForOffice, r);
}

CmdResult SimCommands::withdraw_campaign(const GangCmd& c) {
    if (diverting()) return divert_(CmdId::WithdrawCampaign, c);
    note(c);
    w_.politics_withdraw_campaign(c.gang);
    return fire(CmdId::WithdrawCampaign, done());
}

CmdResult SimCommands::set_evade_tax(const SetEvadeTaxCmd& c) {
    if (diverting()) return divert_(CmdId::SetEvadeTax, c);
    note(c);
    w_.politics_set_evade_tax(c.gang, c.on);
    return fire(CmdId::SetEvadeTax, done());
}

CmdResult SimCommands::payroll_dismiss(const StopUnitCmd& c) {
    if (diverting()) return divert_(CmdId::PayrollDismiss, c);
    note(c);
    return fire(CmdId::PayrollDismiss,
                w_.politics_payroll_dismiss(c.gang, c.unit) ? done() : refused());
}

// The snitch purchase 0x751820. No refusals (the UI gates by the Accept state, as
// retail's does): the cash is taken without a check and without a ledger post.
CmdResult SimCommands::snitch_buy(const SnitchBuyCmd& c) {
    if (diverting()) return divert_(CmdId::SnitchBuy, c);
    note(c);
    const int named = w_.snitch_buy(c.gang, c.spy_entity, c.mask, c.price,
                                    {c.table[0], c.table[1], c.table[2]});
    if (named < 0) return fire(CmdId::SnitchBuy, refused("No such buyer."));
    CmdResult r = done();
    r.amount = named;
    return fire(CmdId::SnitchBuy, r);
}

CmdResult SimCommands::set_prisoner_read_cursor(const SetPrisonerCursorCmd& c) {
    if (diverting()) return divert_(CmdId::SetPrisonerCursor, c);
    note(c);
    CmdResult r;
    r.ok = w_.step_prisoner_read_cursor(c.abduction, c.delta);
    return fire(CmdId::SetPrisonerCursor, r);
}

CmdResult SimCommands::set_prisoner_action(const SetPrisonerActionCmd& c) {
    if (diverting()) return divert_(CmdId::SetPrisonerAction, c);
    note(c);
    CmdResult r;
    std::size_t captive1 = 0;
    if (c.abduction < w_.orders().abductions().size())
        captive1 = w_.orders().abductions()[c.abduction].captive_index1;
    r.ok = w_.set_prisoner_action(c.abduction, c.action, c.gang);
    // The book's voice (+0x33EC) at the prisoner screen. Kill 0x682BB0:
    // Man/WomenDie; beat 0x682980: Man/WomenKillAssault when the prisoner's life
    // state is non-zero after the beating (progress >= 16 killed him), else Man/WomenAssault.
    // By his +0x28 bit 0. The street AssaultPerson order voices nothing.
    if (r.ok && snd_ && issuer() == w_.local_gang() && captive1 != 0 && captive1 <= w_.entities().all().size() &&
        (c.action == core::kPrisonerKill || c.action == core::kPrisonerAssault)) {
        const core::Entity& v = w_.entities().all()[captive1 - 1];
        const bool fem = snd_->voice_female(v, captive1 - 1);
        snd_->play_book_voice(c.action == core::kPrisonerKill
                                  ? death_rel_path(fem)
                                  : assault_rel_path(fem, !v.alive));
    }
    return fire(CmdId::SetPrisonerAction, r);
}

CmdResult SimCommands::set_stance(const SetStanceCmd& c) {
    if (diverting()) return divert_(CmdId::SetStance, c);
    note(c);
    w_.set_player_stance(c.gang, c.rival, c.stance);
    return fire(CmdId::SetStance, done());
}

// ---- the building panel --------------------------------------------------------------

// 'd' widget 100: Commence / Cease Trading (0x6B3DE0 case 'd' -> 0x407112(x, y, on) ->
// 0x686300's local arm).
CmdResult SimCommands::set_trading(const CellToggleCmd& c) {
    if (diverting()) return divert_(CmdId::SetTrading, c);
    note(c);
    return fire(CmdId::SetTrading,   // rule
                w_.set_trading(c.fc, c.fr, c.on) ? done() : refused());
}

CmdResult SimCommands::book_shutdown(const CellGangCmd& c) {
    if (diverting()) return divert_(CmdId::BookShutdown, c);
    note(c);
    const WorldQueries q(w_, nullptr, nullptr, c.gang);   // The issuer's gates, never this PC's
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    if (!cc) return fire(CmdId::BookShutdown, refused());
    const auto r = w_.book_shutdown(cc->fine_col, cc->fine_row, c.gang);
    if (r == core::World::DisposalRefusal::Ok)
        return fire(CmdId::BookShutdown, done());
    return fire(CmdId::BookShutdown,
                refused(q.biz_action_gates(fc, fr).shut_deny));
}

CmdResult SimCommands::book_sale(const CellGangCmd& c) {
    if (diverting()) return divert_(CmdId::BookSale, c);
    note(c);
    const WorldQueries q(w_, nullptr, nullptr, c.gang);   // The issuer's gates, never this PC's
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    if (!cc) return fire(CmdId::BookSale, refused());
    const int v = w_.cell_quote_value(cc->fine_col, cc->fine_row);   // The confirm's quote
    const auto r = w_.book_sale(cc->fine_col, cc->fine_row, c.gang);
    if (r == core::World::DisposalRefusal::Ok) {
        CmdResult ok = done();
        ok.amount = v;
        return fire(CmdId::BookSale, ok);
    }
    return fire(CmdId::BookSale, refused(q.biz_action_gates(fc, fr).sell_deny));
}

CmdResult SimCommands::sack_manager(const CellGangCmd& c) {
    if (diverting()) return divert_(CmdId::SackManager, c);
    note(c);
    const WorldQueries q(w_, nullptr, nullptr, c.gang);   // The issuer's gates, never this PC's
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    const std::size_t mi = q.biz_manager(fc, fr);
    if (cc && mi != SIZE_MAX &&
        w_.sack_manager(cc->fine_col, cc->fine_row, c.gang)) {
        CmdResult r = done();
        r.entity = mi;
        return fire(CmdId::SackManager, r);
    }
    return fire(CmdId::SackManager, refused("No one of yours to sack here."));
}

// ---- resources ---------------------------------------------------------------------------

// Each emitter carries {person, kind/row, price}
// to its applier (World::res_apply).
CmdResult SimCommands::give_weapon(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::GiveWeapon, c);
    note(c);
    return fire(CmdId::GiveWeapon,
                w_.res_apply(27, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::take_weapon(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::TakeWeapon, c);
    note(c);
    return fire(CmdId::TakeWeapon,
                w_.res_apply(28, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::buy_weapon(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::BuyWeapon, c);
    note(c);
    if (w_.res_apply(29, c.person + 1, c.item, c.price))
        return fire(CmdId::BuyWeapon, done());
    return fire(CmdId::BuyWeapon,
                refused("Not enough money.", core::kRefusalNotEnoughMoney));
}
CmdResult SimCommands::sell_weapon(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::SellWeapon, c);
    note(c);
    return fire(CmdId::SellWeapon,
                w_.res_apply(30, c.person + 1, c.item, c.price) ? done()
                                                                : refused());
}
CmdResult SimCommands::give_vehicle(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::GiveVehicle, c);
    note(c);
    return fire(CmdId::GiveVehicle,
                w_.res_apply(31, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::take_vehicle(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::TakeVehicle, c);
    note(c);
    return fire(CmdId::TakeVehicle,
                w_.res_apply(32, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::buy_vehicle(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::BuyVehicle, c);
    note(c);
    if (w_.res_apply(33, c.person + 1, c.item, c.price))
        return fire(CmdId::BuyVehicle, done());
    return fire(CmdId::BuyVehicle,
                refused("Not enough money.", core::kRefusalNotEnoughMoney));
}
CmdResult SimCommands::sell_vehicle(const ResourceCmd& c) {
    if (diverting()) return divert_(CmdId::SellVehicle, c);
    note(c);
    return fire(CmdId::SellVehicle,
                w_.res_apply(34, c.person + 1, c.item, c.price) ? done()
                                                                : refused());
}

// ---- the clock / the week ------------------------------------------------------------------

CmdResult SimCommands::set_speed(const SetSpeedCmd& c) {
    if (diverting()) return divert_(CmdId::SetSpeed, c);
    note(c);
    w_.scheduler().set_speed_level(c.level);
    return fire(CmdId::SetSpeed, done());
}

CmdResult SimCommands::set_paused(const SetPausedCmd& c) {
    if (diverting()) return divert_(c.paused ? CmdId::Pause : CmdId::Unpause, c);
    note(c);
    w_.scheduler().set_paused(c.paused);
    return fire(c.paused ? CmdId::Pause : CmdId::Unpause, done());
}

CmdResult SimCommands::begin_working_week() {
    if (diverting()) return divert_(CmdId::BeginWeek, {});
    note();
    w_.begin_working_week();
    return fire(CmdId::BeginWeek, done());
}

CmdResult SimCommands::enter_planning() {
    if (diverting()) return divert_(CmdId::EnterPlanning, {});
    note();
    w_.enter_planning();
    return fire(CmdId::EnterPlanning, done());
}

// ---- session knobs + presentation toggles -------------------------------------------------

// R8: the Change Details gang colour reaches the session (GangDef::
// colour_index) — the human gang's slot.
CmdResult SimCommands::set_gang_colour(const SetGangColourCmd& c) {
    if (diverting()) return divert_(CmdId::SetGangColour, c);
    note(c);
    w_.set_human_gang_colour(c.colour, issuer());   // rule
    return fire(CmdId::SetGangColour, done());
}

// The reader's second toggle row: the generation mutes write the sim-side
// build gates (inbox+146..151).
CmdResult SimCommands::toggle_gen_mute(const ToggleGenMuteCmd& c) {
    note(c);
    return fire(CmdId::ToggleGenMute,   // rule
                w_.toggle_gen_mute(c.slot) ? done() : refused());
}

CmdResult SimCommands::set_economy_strength(const SetValueCmd& c) {
    if (diverting()) return divert_(CmdId::SetEconomyStrength, c);
    note(c);
    w_.set_economy_strength(c.value);
    return fire(CmdId::SetEconomyStrength, done());
}

CmdResult SimCommands::set_opponents_ai(const SetValueCmd& c) {
    if (diverting()) return divert_(CmdId::SetOpponentsAi, c);
    note(c);
    w_.set_opponents_ai(c.value);
    return fire(CmdId::SetOpponentsAi, done());
}

CmdResult SimCommands::set_human_gang_name(const SetHumanGangNameCmd& c) {
    if (diverting()) return divert_(CmdId::SetHumanGangName, c);
    note(c);
    w_.set_human_gang_name(c.name, issuer());
    return fire(CmdId::SetHumanGangName, done());
}

CmdResult SimCommands::set_team_name(const SetTeamNameCmd& c) {
    if (diverting()) return divert_(CmdId::SetTeamName, c);
    note(c);
    return fire(CmdId::SetTeamName, w_.set_team_name(c.unit, c.name) ? done() : refused());
}

CmdResult SimCommands::set_career_stamp(const SetCareerStampCmd& c) {
    if (diverting()) return divert_(CmdId::SetCareerStamp, c);
    note(c);
    w_.set_career_stamp(c.stamp);
    return fire(CmdId::SetCareerStamp, done());
}

CmdResult SimCommands::set_planning_enabled(const SetPlanningEnabledCmd& c) {
    if (diverting()) return divert_(CmdId::SetPlanningEnabled, c);
    note(c);
    w_.set_planning_enabled(c.on);
    return fire(CmdId::SetPlanningEnabled, done());
}

// "I LOVE HANSON" (0x62D850 cheat table): the treasury set outright.
CmdResult SimCommands::cheat_cash(const CheatCashCmd& c) {
    if (diverting()) return divert_(CmdId::CheatCash, c);
    note(c);
    w_.debug_set_gang_cash(c.gang, c.cash);
    return fire(CmdId::CheatCash, done());
}

// ---- QA-only verbs (moved verbatim from the --qa-script executor) ----------------

CmdResult SimCommands::qa_issue_order_now(const IssueOrderCmd& c) {
    if (diverting()) return divert_(CmdId::QaIssueOrderNow, c);
    note(c);
    w_.orders().clear(c.unit);
    w_.orders().assign(c.unit, c.order);
    return fire(CmdId::QaIssueOrderNow, done());
}

CmdResult SimCommands::qa_stock_armory(const BuyArmoryCmd& c) {
    if (diverting()) return divert_(CmdId::QaStockArmory, c);
    note(c);
    return fire(CmdId::QaStockArmory,
                w_.buy_armory(c.gang, c.slot) ? done() : refused());
}

CmdResult SimCommands::qa_plant_works(const CellCmd& c) {
    if (diverting()) return divert_(CmdId::QaPlantWorks, c);
    note(c);
    core::Cell* wcell =
        w_.grid() ? const_cast<core::CityGrid*>(w_.grid())
                        ->at_mutable(c.fc, c.fr)
                  : nullptr;
    if (wcell && (wcell->master_col != 0xFFFF ||
                  wcell->master_row != 0xFFFF))
        wcell = const_cast<core::CityGrid*>(w_.grid())
                    ->at_mutable(wcell->master_col, wcell->master_row);
    if (!wcell) return fire(CmdId::QaPlantWorks, refused());
    wcell->works_state = 4;
    wcell->works_weeks = 3;
    // Mirror the real state-4 build path — the ground-only
    // under-works mask drives the 537 slab cap.
    core::set_under_works_mask(*wcell, /*rebuild=*/false);
    return fire(CmdId::QaPlantWorks, done());
}

}  // namespace goc::game
