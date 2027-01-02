#include "core/police/justice.h"

#include <algorithm>
#include <cstdlib>

#include "core/combat/combat.h"         // los_clear (0x609200)
#include "core/entity/crew_list.h"      // The +0x114 crew list
#include "core/entity/person_class.h"
#include "core/map/ring_walk.h"         // 0x60AD60
#include "core/orders/group_time.h"      // retail_list_sort (docket sort)
#include "core/police/payroll.h"         // on_payroll_of
#include "core/sim/gang.h"
#include "core/sim/keeper_attitudes.h"   // keeper_is_class15
#include "core/sim/sim_log.h"

namespace goc::core {
namespace {

// Debug tracing of the pipeline stages (crime filed -> witnesses -> suspect
// linked -> solved -> in-court -> verdict), for QA starvation forensics.
// Gated on GOC_JUS_DEBUG; lines ride the "[sim]" channel (which needs
// GOC_SIM_DEBUG / GOC_SIM_LOG_FILE), so unit tests stay quiet by default.
bool jus_trace_enabled() {
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_JUS_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_JUS_DEBUG") != nullptr;
#endif
    }();
    return on && sim_log_enabled();
}

#define JUS_TRACE(...)                          \
    do {                                        \
        if (jus_trace_enabled()) sim_log(__VA_ARGS__); \
    } while (0)

bool is_police(const Entity& e) { return e.raw_tag >= 17 && e.raw_tag <= 20; }

// White-collar / racket crime rows (04 §6.3: kind in {37, 41, 44..58}) —
// the informant channel that arms FBI op records on conviction.
bool is_financial_kind(int kind) {
    return kind == 37 || kind == 41 || (kind >= 44 && kind <= 58);
}

// Entity::cop_kills holds the person's +0xA0 low byte — bits 0-4
// the cop-killer counter, bits 5-7 the 0x460300 8-week decay sub-counter.
// The filing's +2 replaces the low 5 bits with those of (byte + 2) — it
// WRAPS (`v ^ ((u8)v ^ (u8)(v+2)) & 0x1F`, 0x4DB700 case 26); the
// delete-time -1 only steps a nonzero count (0x56D5E0).
void cop_kills_add2(Entity& e) {
    const unsigned v = e.cop_kills;
    e.cop_kills = static_cast<std::uint8_t>((v & 0xE0u) | ((v + 2u) & 0x1Fu));
}
void cop_kills_sub1(Entity& e) {
    const unsigned v = e.cop_kills;
    if ((v & 0x1Fu) == 0) return;
    e.cop_kills = static_cast<std::uint8_t>((v & 0xE0u) | ((v - 1u) & 0x1Fu));
}

constexpr int kMaxWitnesses = 6;
constexpr int kJurorTarget = 12;

// 0x4BF160 — the accountant's positive evasion-ring slots, the FBI's
// "evasion weeks" (0x4BF140, any slot > 0, is evasion_weeks() > 0).
int evasion_weeks(const Entity& e) {
    int n = 0;
    for (const std::int32_t v : e.evasion_ring)
        if (v > 0) ++n;
    return n;
}

}  // namespace

void JusticeSystem::clear() {
    crimes_.clear();
    court_cases_.clear();
    alerts_.clear();
    next_serial_ = 1;
    filed_since_tick_ = 0;
    witnessed_since_tick_ = 0;
    gang_crimes_week_.fill(0);
    fbi_ = FbiState{};
    // The week's press arrests and the queued chief strikes are
    // session state as well (one World is reused from game to game). The
    // chiefs' posts are scene data that World::load sets ahead of this call;
    // they are not touched here.
    news_arrests_.clear();
    fbi_custody_.clear();
    police_commands_.clear();
    chief_hits_ = 0;
    detail_clock_ = 0;
}

data::CrimeRow JusticeSystem::row_for(int order_type) const {
    data::CrimeRow rowdef;
    if (crimes_table_ && order_type >= 0 &&
        static_cast<std::size_t>(order_type) < crimes_table_->size())
        rowdef = (*crimes_table_)[static_cast<std::size_t>(order_type)];
    return rowdef;
}

CrimeEvent* JusticeSystem::find_by_serial(std::uint32_t serial) {
    for (CrimeEvent& c : crimes_)
        if (c.serial == serial) return &c;
    return nullptr;
}

int JusticeSystem::official_skill(std::uint32_t entity_id) {
    // Stable 64..191 roll from the id (stand-in for the person +0x70 byte).
    std::uint32_t h = entity_id * 2654435761u;
    h ^= h >> 16;
    return 64 + static_cast<int>(h % 128u);
}

std::uint32_t JusticeSystem::file_tipped_crime(int order_type,
                                               EntityStore& entities,
                                               std::size_t perp_index,
                                               std::uint32_t victim_index1,
                                               std::uint16_t col,
                                               std::uint16_t row,
                                               const CityGrid* grid, IRng& rng) {
    const std::uint32_t serial = file_crime(order_type, entities, perp_index,
                                            victim_index1, col, row, grid, rng);
    if (CrimeEvent* c = serial != 0 ? find_by_serial(serial) : nullptr) {
        c->suspicion += 5;
        c->tip_age = 1;
    }
    return serial;
}

void JusticeSystem::age_news_tips() {
    for (CrimeEvent& c : crimes_) {
        if (c.tip_age == 0) continue;
        c.tip_age = c.tip_age >= 8 ? std::uint8_t{0}
                                   : static_cast<std::uint8_t>(c.tip_age + 1);
    }
}

std::uint32_t JusticeSystem::file_crime(int order_type, EntityStore& entities,
                                        std::size_t perp_index,
                                        std::uint32_t victim_index1,
                                        std::uint16_t col, std::uint16_t row,
                                        const CityGrid* grid, IRng& rng) {
    auto& all = entities.all_mutable();
    if (perp_index >= all.size()) return 0;
    Entity& perp = all[perp_index];
    const Entity* victim =
        (victim_index1 > 0 && victim_index1 <= all.size())
            ? &all[victim_index1 - 1]
            : nullptr;
    const std::uint32_t perp1 = static_cast<std::uint32_t>(perp_index) + 1;
    // The perpetrator's +0x114 team list (0x4DB700 @0x4DB71D / @0x4DB7C4 / @0x4DB8DD /
    // @0x4DB96D): his crew list (crew_list: the one list the challenge
    // forward and the crew holds walk too; the +0xBC back-links, not the +0xC0 team). Retail's
    // walk tests no gang.
    std::vector<char> team(all.size() + 1, 0);
    for (const std::uint32_t m1 : crew_list(all, perp1)) team[m1] = 1;
    const auto on_team = [&](const Entity& m) {
        return team[static_cast<std::size_t>(&m - all.data()) + 1] != 0;
    };

    // (0x4DB700 head): no crime when the victim IS the perpetrator
    // (`if (this == a3) return 0`) or sits on his team list (the +0x114 walk
    // returns 0 on a match — a dead teammate is still listed at filing).
    if (victim_index1 == perp1) return 0;
    if (victim && on_team(*victim)) return 0;

    // Victim-suppression (p4 §5.3.1): extort(0x12)/intimidate(0x13)/
    // assault(0x18)/smash-up(0x1B) against a business owner/runner (tag 28)
    // file no crime.
    if ((order_type == 0x12 || order_type == 0x13 || order_type == 0x18 ||
         order_type == 0x1B) &&
        victim && victim->raw_tag == 28)
        return 0;

    // FU1 (Graphs Crimes, 0x4DB700 @0x4DB86E-@0x4DB884): past the head's
    // returns, a filing of kind 21 or 23..28 adds 1 to the criminal's employer's +0x834
    // (`inc dword [eax+834h]`, eax = this+0x74). A gang man with an employer (not a
    // mobile-list unit, Entity::no_employer; not the command person, raw_tag 31, whose
    // +0x74 is never written). 0x43B370 copies it into the stats ring's field 4.
    if ((order_type == 21 || (order_type >= 23 && order_type <= 28)) && perp.gang >= 0 &&
        perp.gang < kMaxGangs && !perp.no_employer && perp.raw_tag != 31 &&
        perp.kind == EntityKind::Person)
        ++gang_crimes_week_[static_cast<std::size_t>(perp.gang)];

    const data::CrimeRow rowdef = row_for(order_type);

    CrimeEvent ev;
    ev.serial = next_serial_++;
    ev.order_type = static_cast<std::uint8_t>(order_type);
    ev.state = CrimeState::Pending;
    ev.owner = 0;   // street filings land on the police docket
    ev.suspicion = rowdef.suspicion;
    ev.grace = rowdef.investigation > 0 ? rowdef.investigation : 4;
    ev.gang = perp.gang >= 0 ? perp.gang : 15;
    ev.col = col;
    ev.row = row;
    ev.victim_index1 = victim_index1;

    // Cop-killer counter (0x4DB700 case 26, BEFORE the filing):
    // murder of a police/FBI victim (classes 17..20) adds +2 to the low-5
    // count of the perpetrator AND every team member (wrapping, no clamp);
    // the police docket's delete pass gives each suspect -1 back and the
    // person weekly decays it -1 every 8 weeks (0x460300).
    if (order_type == 26 && victim && is_police(*victim)) {
        ev.cop_victim = true;
        cop_kills_add2(perp);
        for (Entity& m : all)
            if (m.alive && on_team(m)) cop_kills_add2(m);
    }

    // Suspect heat (0x4DB700 @0x4DB88A-0x4DB95B): the Crime row's
    // suspicion byte counts ONLY above 59 — `cmp eax,3Bh; jle` skips the
    // add outright, so bribe/extort/intimidate (20), raid/assault (40),
    // the rackets (20) and evade-tax (10) heat nobody; kidnap/smash-up
    // (60), bomb/torch (80) and ambush/kill (100) do. A police victim
    // (tag 17/18 — the FBI classes 19/20 are NOT halved) halves it, a
    // gang victim (tag 28/29/31) tenths it. The 16-bit add (`add
    // [esi+7Ch],ax`, wraps) lands on the perpetrator AND on every member
    // of his team list +0x114 — the persons whose +0xBC crew-head
    // backref (head_index1) names him. Persons shed a tenth of it
    // weekly (0x460300 step 5 — World::run_weekly_person_upkeep).
    int s = rowdef.suspicion;
    if (s > 59) {
        if (victim) {
            // The jumptable @0x4DB8C3 takes cases 28 / 29 / 31 to
            // the tenth (0x4DB8D1); class 30, the boss (raw_tag 31 here), is a
            // default case (0x4DB8D9) and heats the full byte.
            const int vcls = person_class(*victim, victim_index1, &commands_);
            if (vcls == 17 || vcls == 18)
                s /= 2;
            else if (field_class(vcls))
                s /= 10;
        }
        perp.suspicion = static_cast<std::int16_t>(perp.suspicion + s);
        for (Entity& m : all) {
            if (!m.alive || !on_team(m)) continue;
            m.suspicion = static_cast<std::int16_t>(m.suspicion + s);
        }
    }
    // The perpetrator, then every team member, are suspects
    // (0x723A10 addSuspect, cap 10).
    ev.suspects.push_back(perp1);
    for (std::size_t i = 0; i < all.size() && ev.suspects.size() < 10; ++i)
        if (all[i].alive && on_team(all[i]))
            ev.suspects.push_back(static_cast<std::uint32_t>(i) + 1);

    // The witness sweep, retail's 0x60AD60 ring walk with the visitor
    // 0x4DBD10 (witness_sweep, below). It replaces the hashed stand-in (radius 5 / 3 round the
    // crime cell, an id hash for the attitude, any gangless filing witnessed).
    // No cell under the criminal (@0x4DBA85) returns the crime as it is: no shed, no trim.
    const bool on_cell = witness_sweep(ev, entities, perp, grid, rng);
    // Stealth shedding then the cap (0x4DB700 tail): drop
    // nWitness*stealth/64 witnesses, then keep removing while more than 4
    // remain — BOTH at random (`list[rand % n]`), and every removal cuts
    // the value by a fifth (0x723BB0 `+0x24 += +0x24 / -5`). The trim used
    // to pop the last-swept witnesses with no value effect.
    const auto remove_random = [&] {
        // 0x723BB0 on the picked person (strike_witness_723BB0: his first slot, the value
        // cut, his witness mark cleared).
        const std::uint32_t w1 = ev.witnesses[rng.below(
            static_cast<std::uint32_t>(ev.witnesses.size()))];
        (void)strike_witness_723BB0(ev, w1, &all);
    };
    if (on_cell && !ev.witnesses.empty()) {
        int shed = static_cast<int>(ev.witnesses.size()) *
                   static_cast<int>(perp.stealth) / 64;
        for (; shed > 0 && !ev.witnesses.empty(); --shed) remove_random();
        while (ev.witnesses.size() > 4) remove_random();
    }

    // NOTE: the wanted flag is NOT set at filing (04 §11.4). S22: nor is any
    // constable sent. The recode queued an "immediate alert" here (citing 0x7224D0) that put
    // the nearest idle constable within 12 cells on the man. 0x7224D0's one caller is
    // Projectile_Tick 0x721DD0 (the molotov's street burst, vt+0x90 = Civ16_setOnFire
    // Q10, FireSystem::street_molotov), and 0x4DB700's callees (0x724D90, 0x573880, 0x60AD60,
    // 0x606340, 0x723A10, 0x664D50 / 0x664E20 / 0x664E10, 0x6071E0, 0x5C4610, 0x712500,
    // 0x723BB0, and 0x6EFB60 per gang, the gang's news of it) send none. C10 held no gang man
    // in custody in any week of both runs.

    ++filed_since_tick_;
    if (!ev.witnesses.empty()) ++witnessed_since_tick_;
    JUS_TRACE("jus: filed #%u kind %d at (%u,%u) witnesses %zu suspect "
              "tag-%u g%d",
              ev.serial, order_type, col, row, ev.witnesses.size(),
              perp.raw_tag, perp.gang);
    crimes_.push_back(std::move(ev));
    return crimes_.back().serial;
}

// (lane gapmisc r3): the jury pool. 0x723FC0 case 4 (LABEL_31-LABEL_51) draws
// `rand(0x236) % count` over city+0x27C / +0x288 and walks the list forward (wrapping) to the first
// object whose +0x24 bit 0x8000 is clear; the list is the class-15 keepers (the 0x5A1580 M ctor's
// class byte 15, appended by the shop and kitchen builders; 0x5A3A70 unlinks a dying keeper).
// The recode keeps no object for a keeper: its record is the cell's occupier bytes, so the pool is the
// cells World::keeper_crime_drift walks (a business master or a soup kitchen whose occupier is no
// gang's, Cell::occupied), in grid order - REDUCTION (named): retail's order is the list's, the
// keepers' creation order, which the recode does not keep; the draw is uniform either way.
// Entries are grid cell index + 1; the hostility read is the keeper's Cell::occ_hostility (0x5A2AB0).
std::vector<std::uint32_t> JusticeSystem::juror_pool() const {
    std::vector<std::uint32_t> pool;
    if (!rig_jurors_.empty()) {
        for (std::size_t k = 0; k < rig_jurors_.size(); ++k)
            pool.push_back(kJurorRigBase + static_cast<std::uint32_t>(k) + 1u);
        return pool;
    }
    if (!grid_) return pool;
    const auto& cells = grid_->cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        const bool kitchen = c.type == 7 && grid_->charity_subkind(c.fine_col, c.fine_row) == 0;
        if (!(c.is_business() || kitchen) || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        if (!keeper_is_class15(c)) continue;
        pool.push_back(static_cast<std::uint32_t>(i) + 1u);
    }
    return pool;
}

bool JusticeSystem::juror_seated_ok(std::uint32_t ref) const {
    if (ref >= kJurorRigBase) return ref - kJurorRigBase >= 1 && ref - kJurorRigBase <= rig_jurors_.size();
    if (!grid_ || ref == 0 || ref > grid_->cells().size()) return false;
    const Cell& c = grid_->cells()[ref - 1];
    return c.occupied != 0 && keeper_is_class15(c);
}

int JusticeSystem::juror_hostility(std::uint32_t ref, int g) const {
    if (g < 0 || g >= kMaxGangs) return 0;   // 0x5A2AB0 reads 0 for g >= 4
    if (ref >= kJurorRigBase) {
        const std::uint32_t k = ref - kJurorRigBase;
        return k >= 1 && k <= rig_jurors_.size() ? rig_jurors_[k - 1][static_cast<std::size_t>(g)] : 0;
    }
    if (!grid_ || ref == 0 || ref > grid_->cells().size()) return 0;
    return grid_->cells()[ref - 1].occ_hostility[static_cast<std::size_t>(g)];
}

void JusticeSystem::rig_juror_pool(std::size_t n) {
    rig_jurors_.assign(n, per_gang<std::uint8_t>(128));
}

void JusticeSystem::reseat_legacy_jurors() {
    const std::vector<std::uint32_t> pool = juror_pool();
    std::vector<std::uint32_t> taken;
    std::vector<std::size_t> want(crimes_.size(), 0);
    for (std::size_t i = 0; i < crimes_.size(); ++i) {
        want[i] = crimes_[i].jurors.size();
        crimes_[i].jurors.clear();
    }
    for (std::size_t i = 0; i < crimes_.size(); ++i)
        for (const std::uint32_t ref : pool) {
            if (crimes_[i].jurors.size() >= want[i]) break;
            if (std::find(taken.begin(), taken.end(), ref) != taken.end()) continue;
            crimes_[i].jurors.push_back(ref);
            taken.push_back(ref);
        }
}

void JusticeSystem::rig_juror_hostility(std::uint32_t ref, int g, std::uint8_t v) {
    const std::uint32_t k = ref - kJurorRigBase;
    if (ref >= kJurorRigBase && k >= 1 && k <= rig_jurors_.size() && g >= 0 && g < kMaxGangs)
        rig_jurors_[k - 1][static_cast<std::size_t>(g)] = v;
}

// (SIMECON.1): 0x4DB700's witness sweep, @0x4DBA6B-@0x4DBB67.
// The criminal's own cell (0x402851 on his +4 / +6; GetType vt+0x20, a part answering its
// master's) picks the arm (jumptable @0x4DBAA6): types 0 and 12 sweep radius 5 round his Pos6;
// types 1 and 3..11 sweep radius 3 round a copy of his Pos6 that 0x6071E0 first moves out of
// the building (@0x4DBB25, the World's witness_door_); type 2, 13 and no cell sweep nothing.
// The ring walker 0x60AD60 (thunk 0x4023B0; the 5 x blocks map size as its bounds) calls the
// visitor at the centre, then ring by ring: (x, y + r), (x, y - r), (x + r, y), (x - r, y), for
// k = 1..r-1 the eight (x +- k, y +- r) / (x +- r, y +- k) in that order, then the corners
// (x + r, y + r), (x + r, y - r), (x - r, y + r), (x - r, y - r); a 0 return stops it.
// The visitor 0x4DBD10 (via 0x4DBCE0 with this = the criminal; ctx = {crime, radius, centre}):
//  - |x - cx| or |y - cy| over the radius -> 0 (so the walk ends at ring radius + 1); the
//    ctx +0x10 cap test (>= 6 -> 0) reads a word nothing writes, so it never stops the walk;
//  - no cell -> 1;
//  - a cell with GetType != 0 (a building, a type-12 cell too): only the centre cell itself,
//    every occupant there (cell chain 0x61EF40 / 0x61EF60) with no sight test;
//  - a type-0 cell: each occupant with a clear line from him to the centre (0x407C1B = 0x609200
//    on his +4 against ctx +8, flag 0);
//  - an occupant counts when his +0x0A tag is 16 (a civilian), his +0x64 bit 0x10000 is clear
//    and his own 0x5A2AB0(g) - 0x5A42B0(g) > 64, g = the criminal's +0x84 & 0x1F (both getters
//    read 0 for g >= 4: a gangless criminal is witnessed by nobody); then 0x40828D = 0x723AC0
//    addWitness: with fewer than 6 listed, append him, value += value / 4, his bit 0x10000 set.
// Reductions (named): the bit 0x10000 reads as "listed in some crime's witnesses" (0x723AC0
// sets it, 0x723BB0 clears it; the fire / intimidate readers' precedent); a cell's occupant
// chain is its on-map persons in EntityStore::chain_sort order. GUARD (test rigs only): with no
// grid every cell reads as a type-0 cell with a clear line.
bool JusticeSystem::witness_sweep(CrimeEvent& ev, EntityStore& entities, const Entity& perp,
                                  const CityGrid* grid, IRng& rng) const {
    const auto get_type = [&](const Cell* c) -> int {
        if (!c) return -1;
        if (c->cls == CellClass::BusinessB &&
            (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) {
            const Cell* m = grid->at(c->master_col, c->master_row);
            return m ? static_cast<int>(m->type) : static_cast<int>(c->type);
        }
        return static_cast<int>(c->type);
    };
    const auto cell_at = [&](int x, int y) -> const Cell* {
        if (!grid || x < 0 || y < 0) return nullptr;
        return grid->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    };
    int cx = perp.fine_col, cy = perp.fine_row, csx = perp.sub_x, csy = perp.sub_y;
    int radius = 5;
    if (grid) {
        const Cell* pc = cell_at(cx, cy);
        if (!pc) return false;   // @0x4DBA85: no cell, the crime returned as it is
        const int t = get_type(pc);
        if (t == 0 || t == 12) {
            radius = 5;
        } else if (t == 1 || (t >= 3 && t <= 11)) {
            radius = 3;
            if (witness_door_) witness_door_(cx, cy, csx, csy, rng);
        } else {
            return true;   // type 2 / 13: the jumptable's default case, no sweep
        }
    }
    const int g = (perp.gang >= 0 && perp.gang < kMaxGangs) ? perp.gang : -1;
    if (g < 0) return true;   // both getters read 0 for g >= 4: 0 - 0 never passes > 64

    auto& all = entities.all_mutable();
    // The +0x64 bit 0x10000 (reduction above).
    std::vector<std::uint8_t> listed(all.size() + 1, 0);
    for (const CrimeEvent& c : crimes_)
        for (std::uint32_t w1 : c.witnesses)
            if (w1 > 0 && w1 <= all.size()) listed[w1] = 1;
    for (std::uint32_t w1 : ev.witnesses)
        if (w1 > 0 && w1 <= all.size()) listed[w1] = 1;

    // The civilians on the cells of the square, per cell, in chain order.
    const std::size_t side = 2 * static_cast<std::size_t>(radius) + 1;
    const auto cell_index = [=](int dx, int dy) {
        return static_cast<std::size_t>(dy + radius) * side + (dx + radius);
    };
    std::vector<std::vector<std::size_t>> on_cell(side * side);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& w = all[i];
        if (w.kind != EntityKind::Person || !w.on_map() || w.raw_tag != 16) continue;
        const int dx = static_cast<int>(w.fine_col) - cx;
        const int dy = static_cast<int>(w.fine_row) - cy;
        if (dx < -radius || dx > radius || dy < -radius || dy > radius) continue;
        on_cell[cell_index(dx, dy)]
            .push_back(i);
    }
    for (auto& v : on_cell)
        if (v.size() > 1) entities.chain_sort(v);

    const auto visit = [&](int x, int y) -> bool {
        if (std::abs(x - cx) > radius || std::abs(y - cy) > radius) return false;
        const Cell* vc = cell_at(x, y);
        if (grid && !vc) return true;
        const bool building = grid && get_type(vc) != 0;
        if (building && (x != cx || y != cy)) return true;
        for (std::size_t i : on_cell[cell_index(x - cx, y - cy)]) {
            const Entity& w = all[i];
            const std::uint32_t w1 = static_cast<std::uint32_t>(i) + 1;
            if (listed[w1]) continue;
            if (!building && grid &&
                !los_clear(*grid, w.fine_col, w.fine_row, w.sub_x, w.sub_y, cx, cy, csx, csy))
                continue;
            const int h = w.attitude_hostility[static_cast<std::size_t>(g)];
            const int f = w.attitude_fear[static_cast<std::size_t>(g)];
            if (h - f <= 64) continue;
            if (ev.witnesses.size() >= static_cast<std::size_t>(kMaxWitnesses)) continue;
            ev.witnesses.push_back(w1);       // 0x723AC0
            ev.suspicion += ev.suspicion / 4;
            listed[w1] = 1;
        }
        return true;
    };

    // 0x60AD60 (core/map/ring_walk.h; its hit = the visitor's 0 return, which stops the walk).
    const int bw = grid ? static_cast<int>(grid->fine_width()) : 1 << 20;
    const int bh = grid ? static_cast<int>(grid->fine_height()) : 1 << 20;
    ring_walk(cx, cy, bw, bh, [&](int x, int y) { return !visit(x, y); });
    return true;
}

bool JusticeSystem::assign_investigator(std::uint32_t serial, int skill) {
    CrimeEvent* c = find_by_serial(serial);
    if (!c || c->state != CrimeState::Pending) return false;
    c->state = CrimeState::Investigating;
    c->investigator_skill = skill < 0 ? 0 : (skill > 255 ? 255 : skill);
    if (c->owner == 1) {
        // An F.B.I. crime is worked by a detail record (FbiState::details). This hook
        // drafts one that never came from the pool (the World's openers draw from the pool,
        // fbi_weekly_plan); its agent joins the pool tail when the detail disbands.
        FbiAgent a;
        a.quartet[0] = static_cast<std::uint8_t>(c->investigator_skill);
        const std::uint32_t id = fbi_.mint_detail_id();
        fbi_.details.push_back(FbiDetailRec{id, c->serial, a});
        c->investigator_index1 = id;
    }
    const data::CrimeRow rowdef = row_for(c->order_type);
    c->investigation_weeks =
        rowdef.investigation > 0 ? rowdef.investigation : 4;
    return true;
}

// 0x722DF0 `+0x28 = game[5880 + 32 * kind + 0x0F]` and
// 0x724750 `this[40] = *(dword_7C0024 + 32 * this[6] + 5895)`, the same byte.
int JusticeSystem::crime_window(int order_type) const {
    if (!crimes_table_) return 4;
    return row_for(order_type).investigation & 0xFF;
}

// 0x723DA0's switch (justice.h). Cases 0, 3-29, 31-37, 41,
// 59, 60 call 0x403E4F = 0x723FC0 (@0x723DD7); 44-57 call 0x407284 = 0x723E50 and then it
// (@0x723DE0); 58 calls it (@0x723DE7); the default (1, 2, 30, 38-40, 42, 43, above 60, `cmp
// eax, 3Ch; ja`) returns (@0x723DEE).
bool JusticeSystem::crime_kind_weekly(int order_type) {
    if (order_type < 0 || order_type > 60) return false;
    switch (order_type) {
        case 1: case 2: case 30: case 38: case 39: case 40: case 42: case 43:
            return false;
        default:
            return true;
    }
}

std::uint32_t JusticeSystem::book_press_arrest(std::uint32_t suspect_index1) {
    // The type-9 press record: the person's lowest-state crime
    // (0x578A30 / 0x4F7FC0, police docket, then FBI when the police have
    // none), once per person this week (0x438C80).
    const CrimeEvent* best = nullptr;
    for (const std::uint8_t owner : {std::uint8_t{0}, std::uint8_t{1}}) {
        for (const CrimeEvent& c : crimes_) {
            if (c.owner != owner) continue;
            if (std::find(c.suspects.begin(), c.suspects.end(), suspect_index1) ==
                c.suspects.end())
                continue;
            if (!best || static_cast<int>(c.state) < static_cast<int>(best->state))
                best = &c;
        }
        if (best) break;
    }
    const bool booked = std::any_of(
        news_arrests_.begin(), news_arrests_.end(),
        [&](const NewsArrest& a) { return a.person_index1 == suspect_index1; });
    if (best && !booked) news_arrests_.push_back({suspect_index1, best->serial});
    return best ? best->serial : 0;
}

// 0x578A30 (justice.h).
std::uint32_t JusticeSystem::police_docket_crime(std::uint32_t person_index1) const {
    const CrimeEvent* best = nullptr;
    for (const CrimeEvent& c : crimes_) {
        if (c.owner != 0) continue;
        if (std::find(c.suspects.begin(), c.suspects.end(), person_index1) == c.suspects.end())
            continue;
        if (!best || static_cast<int>(c.state) < static_cast<int>(best->state)) best = &c;
    }
    return best ? best->serial : 0;
}

// 0x4F7FC0 (justice.h).
std::uint32_t JusticeSystem::fbi_docket_crime(std::uint32_t person_index1) const {
    const CrimeEvent* best = nullptr;
    for (const CrimeEvent& c : crimes_) {
        if (c.owner != 1) continue;
        if (std::find(c.suspects.begin(), c.suspects.end(), person_index1) == c.suspects.end())
            continue;
        if (!best || static_cast<int>(c.state) < static_cast<int>(best->state)) best = &c;
    }
    return best ? best->serial : 0;
}

// 0x723A10, addSuspect (justice.h).
void JusticeSystem::add_case_suspect(std::uint32_t serial, std::uint32_t person_index1,
                                     int faction) {
    CrimeEvent* c = find_by_serial(serial);
    if (!c || c->suspects.size() >= 10) return;
    c->suspects.push_back(person_index1);
    c->gang = faction;
}

// 0x438C80 on a given crime (justice.h).
void JusticeSystem::book_press_record(std::uint32_t person_index1, std::uint32_t serial) {
    if (serial == 0) return;
    const bool booked = std::any_of(
        news_arrests_.begin(), news_arrests_.end(),
        [&](const NewsArrest& a) { return a.person_index1 == person_index1; });
    if (!booked) news_arrests_.push_back({person_index1, serial});
}

void JusticeSystem::mark_suspect_captured(std::uint32_t suspect_index1) {
    // Custody insert solves open crimes naming this suspect — including
    // duplicate crimes naming the same person (0x578A30 cross-match).
    // 0x40829C's callers book the type-9 press record first.
    (void)book_press_arrest(suspect_index1);
    int solved = 0;
    for (CrimeEvent& c : crimes_) {
        if (c.state != CrimeState::Pending &&
            c.state != CrimeState::Investigating)
            continue;
        for (std::uint32_t s1 : c.suspects) {
            if (s1 == suspect_index1) {
                c.state = CrimeState::Solved;
                c.grace = crime_window(c.order_type);   // 0x724750 at the solve
                ++solved;
                JUS_TRACE("jus: captured suspect idx1=%u solves crime #%u",
                          suspect_index1, c.serial);
                break;
            }
        }
    }
    if (solved == 0)
        JUS_TRACE("jus: captured suspect idx1=%u names NO open crime",
                  suspect_index1);
}

// 0x668AD0, as read (the export and the bytes).
// - the bump of two random +0x1FC premises' +0x44 by 40, needs the man's
//   +0x74 employer: all three callers (0x6F9300, 0x4C0A20, 0x760170) clear +0x74
//   first, so it never runs from them and is not ported.
// - walk the police list (city+0x29C, list +0xF8) then the F.B.I. list
//   (city+0x2A0, list +0x138), each event's suspects by slot (count +0xC, array
//   +0x10). Until the man is found, and for every suspect once a new event exists
//   (v2), a suspect whose +0x84 low five bits equal the man's gets +0x84 |= 0x40
//   (wanted). The first slot that is the man (+0x40 id) takes him out (0x723A60,
//   which shifts the later slots down while the walk's index steps on, so the next
//   suspect is passed over) and then, by the event's state (+0x14 & 0x1F):
//   - 1-4: a new event of the old one's kind byte (0x573880 police / 0x4F7480 F.B.I.;
//     its ctor 0x722DF0 takes the next serial dword_7BFC4C), copied from the old one
//     by 0x722F80 (the serial +8 included, so both carry the old serial), with the
//     suspect, witness and juror counts (+0xC, +0x18, +0x38) and the +0x2C / +0x30 /
//     +0x34 detail, judge and attorney cleared, state 7. The man is its one suspect
//     (0x723A10, which also writes his faction into +0x40), and a court record for it
//     goes on city+0x6F20 (0x485890: docket = event +0x20 == 0, the serial), then
//     timer 1, verdict 2, stage 3.
//   - 5: the court records are walked (0x485B40 / 0x485BA0 / 0x485B60, each one's
//     event by 0x484640) until the one of this event; it takes stage 3, timer 1,
//     verdict 2 and the event takes state 7 (+0x14 & ~0x18 | 7). v2 is the event of
//     the last record looked at.
//   - 6, 7: nothing.
//   The appended event sits at the tail of its own list, so the walk reaches it.
// - each suspect of v2 with an employer (+0x74) loses bit 7, is released
//   from his gang (0x40819D), gets his faction bits back and leaves the reserve
//   city+0x124. The caller does that from the returned list.
// 0x460120 leaves +0x84 = 0x2000F. 0x5D1FB0 leaves those low bits alone:
// a gangless suspect starts at 15. REDUCTION: nonstock authored factions 4..14
// are not retained by the loader. The dockets are crimes_ in vector order,
// split by owner; the court record's event is found by serial (find_by_serial, as the
// court pass does); the recode's per-crime favor bytes and tip age are recode state,
// not in the 0x48-byte event, and start clear on the copy.
std::vector<std::uint32_t> JusticeSystem::held_man_released(std::uint32_t man_index1,
                                                            int faction,
                                                            EntityStore& entities) {
    auto& all = entities.all_mutable();
    const auto faction_of = [&](std::uint32_t s1) {
        if (s1 == 0 || s1 > all.size()) return -1;
        const int g = all[s1 - 1].gang;
        return (g >= 0 && g < kMaxGangs) ? g : 15;
    };
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::size_t v2 = kNone;
    for (const std::uint8_t owner : {std::uint8_t{0}, std::uint8_t{1}}) {
        for (std::size_t k = 0; k < crimes_.size(); ++k) {
            if (crimes_[k].owner != owner) continue;
            for (std::size_t j = 0; j < crimes_[k].suspects.size(); ++j) {
                const std::uint32_t s1 = crimes_[k].suspects[j];
                if (v2 != kNone || s1 != man_index1) {
                    if (faction_of(s1) == faction) all[s1 - 1].wanted = true;   // |= 0x40
                    continue;
                }
                crimes_[k].suspects.erase(crimes_[k].suspects.begin() +
                                          static_cast<std::ptrdiff_t>(j));   // 0x723A60
                const CrimeState st = crimes_[k].state;
                if (st == CrimeState::Pending || st == CrimeState::Investigating ||
                    st == CrimeState::Dropped || st == CrimeState::Solved) {
                    CrimeEvent ne = crimes_[k];   // 0x722F80
                    ++next_serial_;               // the ctor's serial; the copy overwrites it
                    ne.suspects.clear();
                    ne.witnesses.clear();
                    ne.jurors.clear();
                    ne.investigator_skill = -1;
                    ne.investigation_weeks = 0;
                    ne.investigator_index1 = 0;   // D4: +0x2C (0x668AD0 file lines 193-199)
                    ne.judge_index1 = 0;
                    ne.attorney_index1 = 0;
                    ne.state = CrimeState::Concluded;
                    ne.tip_age = 0;
                    ne.suspects.push_back(man_index1);   // 0x723A10
                    ne.gang = faction;
                    CourtCase cc;                        // 0x485890
                    cc.docket = ne.owner == 0 ? 1 : 0;
                    cc.crime_serial = ne.serial;
                    cc.timer = 1;
                    cc.verdict = 2;
                    cc.state = 3;
                    crimes_.push_back(std::move(ne));
                    court_cases_.push_back(cc);
                    v2 = crimes_.size() - 1;
                    JUS_TRACE("jus: SIM-26 held idx1=%u released, crime #%u split",
                              man_index1, crimes_[v2].serial);
                } else if (st == CrimeState::InCourt) {
                    for (CourtCase& cc : court_cases_) {
                        CrimeEvent* ev = find_by_serial(cc.crime_serial);
                        v2 = ev ? static_cast<std::size_t>(ev - crimes_.data()) : kNone;
                        if (v2 == k) {
                            cc.state = 3;
                            cc.timer = 1;
                            cc.verdict = 2;
                            crimes_[k].state = CrimeState::Concluded;
                            break;
                        }
                    }
                }
            }
        }
    }
    std::vector<std::uint32_t> employed;
    if (v2 != kNone)
        for (const std::uint32_t s1 : crimes_[v2].suspects)
            if (s1 > 0 && s1 <= all.size() && all[s1 - 1].gang >= 0) employed.push_back(s1);
    return employed;
}

int JusticeSystem::open_crimes_against(int gang) const {
    int n = 0;
    for (const CrimeEvent& c : crimes_)
        if (c.gang == gang &&
            (c.state == CrimeState::Pending ||
             c.state == CrimeState::Investigating ||
             c.state == CrimeState::Solved || c.state == CrimeState::InCourt))
            ++n;
    return n;
}

// ---- weekly sub-passes -----------------------------------------------------

// 04 §4 step 6 / §8 step 4 (shared shape): prisoners held at the stations.
//   not wanted        -> release home (gang HQ if gang, else stay put)
//   wanted, live case -> hold
//   wanted, no case   -> clear wanted+arrested, release
//   wanted accountants (tag 26) are always held and, while their evasion
//   ring holds a positive slot, draw a fresh pre-solved row-37 filing on
//   the police docket every week.
void JusticeSystem::prisoner_pass(EntityStore& entities,
                                  std::vector<GangDef>* gangs,
                                  JusticeWeekly& out) {
    auto& all = entities.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.custody) continue;
        if (e.convicted) continue;   // jailed list: awaiting world removal
        const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
        // Stage 3: a man on the F.B.I.'s list is not the police
        // pass's; the F.B.I. walk below (0x4F4340) takes him.
        if (std::find(fbi_custody_.begin(), fbi_custody_.end(), idx1) != fbi_custody_.end())
            continue;
        // (04 §4 step 6): the held lawyer's +0xEC / accountant's
        // +0xAC list head is zeroed — their cars (KIT1: the car entities on
        // their list) are on no list while in the cells.
        if (e.raw_tag == 27 || e.raw_tag == 26) unlink_held_cars(all, idx1);

        const auto release_home = [&] {
            e.custody = false;
            e.arrested = false;
            e.escort_officer = 0;
            if (gangs && e.gang >= 0 &&
                static_cast<std::size_t>(e.gang) < gangs->size()) {
                const GangDef& gd = (*gangs)[static_cast<std::size_t>(e.gang)];
                if (gd.hq_col >= 0) {
                    e.fine_col = static_cast<std::uint16_t>(gd.hq_col);
                    e.fine_row = static_cast<std::uint16_t>(gd.hq_row);
                }
            }
            ++out.releases;
        };

        if (!e.wanted) {
            JUS_TRACE("jus: prisoner idx1=%u tag-%u released (not wanted)",
                      idx1, e.raw_tag);
            release_home();
            continue;
        }
        // (0x56D5E0): an ACCOUNTANT prisoner (tag 26) has his
        // own branch. Wanted, he is HELD — never the generic "no naming
        // crime" release below — and while any slot of his evasion ring is
        // positive (0x4BF140) a FRESH tax-evasion crime (row 37) is filed
        // EVERY week (no already-filed check in retail): police docket,
        // pre-solved (state 4), value = Crime[37].suspicion x his positive
        // slots (0x4BF160), at his gang's HQ (else his own cell). The old
        // filing counted the gang's positive LEDGER lanes x 25 — an honest
        // gang's accountant was charged just because the gang earned.
        if (e.raw_tag == 26) {
            const int weeks = evasion_weeks(e);
            if (weeks > 0) {
                CrimeEvent tc;
                tc.serial = next_serial_++;
                tc.order_type = 37;
                tc.state = CrimeState::Solved;   // filed pre-solved
                tc.owner = 0;
                tc.suspicion = row_for(37).suspicion * weeks;
                // The ctor 0x722DF0(37) (@0x56DCC5) seeds
                // +0x28 with row 37's investigation byte and the branch writes only the state
                // over it; state 4 holds its arrest window on that byte (0x723FC0 case 4).
                tc.grace = crime_window(37);
                tc.gang = e.gang >= 0 ? e.gang : 15;
                tc.col = e.fine_col;
                tc.row = e.fine_row;
                if (gangs && e.gang >= 0 &&
                    static_cast<std::size_t>(e.gang) < gangs->size()) {
                    const GangDef& gd =
                        (*gangs)[static_cast<std::size_t>(e.gang)];
                    if (gd.hq_col >= 0) {
                        tc.col = static_cast<std::uint16_t>(gd.hq_col);
                        tc.row = static_cast<std::uint16_t>(gd.hq_row);
                    }
                }
                tc.suspects.push_back(idx1);
                crimes_.push_back(std::move(tc));
                ++out.tax_filings;
            }
            continue;   // held
        }
        // Wanted: hold while a crime still names them.
        // the police walk asks the POLICE docket alone (0x40466A = 0x578A30 @0x56DE51, ecx =
        // the force + 0xF8 list; any state, the lowest wins); a man named only on an F.B.I.
        // crime is released and loses 0x40 (@0x56DE6E). The recode asked both dockets and
        // skipped state 6.
        const bool named = police_docket_crime(idx1) != 0;
        if (!named) {
            JUS_TRACE("jus: prisoner idx1=%u tag-%u released (no naming "
                      "crime)",
                      idx1, e.raw_tag);
            e.wanted = false;
            release_home();
            continue;
        }
        // Hold: stays in custody (re-placed at the HQ in the original).
    }
    // Lane squads r4 (5): a gang command on the station list stands on
    // the map (0x5D1E50), so he is no custody prisoner; the walk takes him with the same rules:
    // not wanted, or wanted with no police docket crime naming him -> 0x80 (and 0x40) clear, off
    // the list and home (a class 30 has no +0x74: his own +720, the gang's HQ); wanted and named
    // -> he stays listed and held. A dead man leaves the list.
    std::vector<std::uint32_t> keep;
    for (const std::uint32_t idx1 : police_commands_) {
        if (idx1 == 0 || idx1 > all.size()) continue;
        Entity& e = all[idx1 - 1];
        if (!e.alive) continue;
        if (e.wanted && police_docket_crime(idx1) != 0) {
            keep.push_back(idx1);
            continue;
        }
        e.wanted = false;
        e.arrested = false;
        e.held_standing = false;
        e.held_by1 = 0;
        if (gangs && e.gang >= 0 && static_cast<std::size_t>(e.gang) < gangs->size()) {
            const GangDef& gd = (*gangs)[static_cast<std::size_t>(e.gang)];
            if (gd.hq_col >= 0) {
                e.fine_col = static_cast<std::uint16_t>(gd.hq_col);
                e.fine_row = static_cast<std::uint16_t>(gd.hq_row);
            }
        }
        out.fbi_sent_home.push_back(idx1);   // the World re-seats a set-down man (vt+4)
        ++out.releases;
        JUS_TRACE("jus: police-held command idx1=%u released", idx1);
    }
    police_commands_ = std::move(keep);
}

// Stage 3 (O4) + the F.B.I. weekly 0x4F4340's
// custody walk over its +0xB0 list (station +0x110), after its +0xD0 records and the
// details' weeklies (+0x70 / +0x90, vt+0x50: 0x580360), before the crime loop. EVERY listed man
// is walked, in list order, with no life-state test anywhere (a dead man and a live
// convict take the same arms; only the set-down is refused for a removed man, whom the recode
// cannot tell from a dead one - `!alive` men are not moved: named residue):
//  - his goal +0x54 is deleted (the order's slot-0 dtor 0x56BBA0: the pending queue
//    +0x88 survives; the World's half: JusticeWeekly::fbi_walked -> OrderSystem::delete_current);
//    class 27's +0xEC and class 26's +0xAC list heads are zeroed;
//  - class 26 (@0x4F4740): not wanted (+0x84 & 0x40 clear) -> 0x80 clear, a move to the
//    employer's +720 only when he has one (no employer: no move), off the list; wanted -> 0x4BF140
//    (a ring slot > 0): a fresh F.B.I. row-37 crime every week (0x722DF0(37), +0x20 := 1, the
//    suspect 0x723A10, +0x24 := Crime[37] suspicion byte x 0x4BF160, the Pos6 the employer's
//    +720 or his home +0x3E / +0x3F, state 4) and the set-down at the station +0x110; he stays
//    listed with both bits. A wanted man with an empty ring: nothing at all (LABEL_96);
//  - the others: wanted and a crime on the F.B.I. docket naming him (0x402DA6 =
//    0x4F7FC0, ANY state: the court's state-6 event still names him until the crime loop) ->
//    vt+4(station): he stays listed with both bits; wanted, none -> 0x40 and 0x80 clear and the
//    move home; not wanted -> 0x80 clear and the move home; the move is vt+4(+0x74 + 720), a
//    class 30 with no +0x74 his own +720 (the gang's HQ either way), a man of no gang keeps his
//    place (LABEL_95); then off the list (0x4066C2).
// The station set-down 0x5D1E50: a gang command stands ON THE MAP at the F.B.I. post (no custody,
// held_standing stays: his orders go on from there); any other man takes the recode's custody
// (owns that representation) with his position := the post. Residue (named): the walk
// still clears held_by1 / escort_officer of a released man (retail writes neither): the recode's
// hold_detail_crew gate reads held_by1 as "held by a detail" and the upkeep reads the
// escort link; drops both readers.
void JusticeSystem::fbi_custody_walk(EntityStore& entities, std::vector<GangDef>* gangs,
                                     JusticeWeekly& out) {
    auto& all = entities.all_mutable();
    std::vector<std::uint32_t> keep;
    const ChiefPost post = chief_posts_[1];
    const auto employer_hq = [&](const Entity& e, int& col, int& row) {
        if (!gangs || e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs->size()) return false;
        const GangDef& gd = (*gangs)[static_cast<std::size_t>(e.gang)];
        if (gd.hq_col < 0 || gd.hq_row < 0) return false;
        col = gd.hq_col;
        row = gd.hq_row;
        return true;
    };
    // 0x5D1E50 at the station point (+0x110 = city+9206): the position words and the sub bytes.
    const auto station = [&](Entity& e, std::uint32_t idx1, bool on_map) {
        if (!e.alive || post.col < 0) return;
        e.fine_col = static_cast<std::uint16_t>(post.col);
        e.fine_row = static_cast<std::uint16_t>(post.row);
        e.sub_x = static_cast<std::uint8_t>(post.sub_x);
        e.sub_y = static_cast<std::uint8_t>(post.sub_y);
        if (on_map) out.fbi_stationed.push_back(idx1);
    };
    const auto release = [&](Entity& e, std::uint32_t idx1, bool move_home) {
        e.arrested = false;
        e.custody = false;
        e.held_standing = false;
        e.held_by1 = 0;
        e.escort_officer = 0;
        int hc = 0, hr = 0;
        if (move_home && e.alive && employer_hq(e, hc, hr)) {
            e.fine_col = static_cast<std::uint16_t>(hc);
            e.fine_row = static_cast<std::uint16_t>(hr);
            out.fbi_sent_home.push_back(idx1);
        }
        ++out.releases;
        JUS_TRACE("jus: fbi prisoner idx1=%u released%s", idx1, move_home ? " home" : "");
    };
    for (const std::uint32_t idx1 : fbi_custody_) {
        if (idx1 == 0 || idx1 > all.size()) continue;
        Entity& e = all[idx1 - 1];
        if (e.kind != EntityKind::Person) continue;
        out.fbi_walked.push_back(idx1);
        if (e.raw_tag == 27 || e.raw_tag == 26) unlink_held_cars(all, idx1);
        if (e.raw_tag == 26) {
            if (!e.wanted) {
                release(e, idx1, /*move_home=*/true);   // no employer: employer_hq refuses
                continue;
            }
            const int weeks = evasion_weeks(e);   // 0x4BF140 / 0x4BF160
            if (weeks > 0) {
                CrimeEvent tc;
                tc.serial = next_serial_++;
                tc.order_type = 37;
                tc.owner = 1;                        // +0x20 := 1, the F.B.I. docket
                tc.state = CrimeState::Solved;       // state 4 (@0x4F4830-@0x4F483F)
                tc.suspicion = row_for(37).suspicion * weeks;
                tc.grace = crime_window(37);
                tc.gang = e.gang >= 0 ? e.gang : 15;
                int hc = 0, hr = 0;
                if (employer_hq(e, hc, hr)) {
                    tc.col = static_cast<std::uint16_t>(hc);
                    tc.row = static_cast<std::uint16_t>(hr);
                } else {
                    tc.col = e.home_col;
                    tc.row = e.home_row;
                }
                tc.suspects.push_back(idx1);
                crimes_.push_back(std::move(tc));
                ++out.tax_filings;
                e.custody = true;
                station(e, idx1, /*on_map=*/false);
            }
            keep.push_back(idx1);
            continue;
        }
        const bool named = fbi_docket_crime(idx1) != 0;   // 0x4F7FC0: any state
        if (e.wanted) {
            if (named) {
                if (is_gang_command(e, idx1, &commands_)) {
                    e.custody = false;
                    station(e, idx1, /*on_map=*/true);
                } else {
                    e.custody = true;
                    e.held_standing = false;
                    station(e, idx1, /*on_map=*/false);
                }
                keep.push_back(idx1);
                JUS_TRACE("jus: fbi prisoner idx1=%u held (named on the F.B.I. docket)", idx1);
                continue;
            }
            e.wanted = false;
        }
        release(e, idx1, /*move_home=*/true);
    }
    fbi_custody_ = std::move(keep);
}

// The 0x576B30 / 0x578500 detective draw (justice.h).
std::size_t pick_detective(const std::vector<std::size_t>& pool, std::size_t from,
                           const std::vector<Entity>& all, int gang, int R) {
    // R is the department's own 0x5A4400 toward the crime gang (0x578500
    // @0x57850F-@0x578514: ecx = this+0x48, the chief sub-object); the caller passes
    // it (chief_.res(g), 128 for g >= 4 as 0x5A4400's bl = 0 arm).
    std::size_t best = pool.size();
    int best_score = 0;
    for (std::size_t k = from; k < pool.size(); ++k) {
        if (pool[k] >= all.size()) continue;
        const Entity& o = all[pool[k]];
        int res = 128;
        if (gang >= 0 && gang < kMaxGangs) {
            const auto g = static_cast<std::size_t>(gang);
            res = (static_cast<int>(o.attitude_hostility[g]) -
                   static_cast<int>(o.attitude_fear[g]) + 256) >> 1;
        }
        const int sc = std::abs(R - res) + std::abs(R - static_cast<int>(o.police_stats[0]));
        if (best == pool.size() || sc < best_score) {
            best = k;
            best_score = sc;
        }
    }
    return best;
}

// 0x724AD0 CrimeEvent_SquealCheck: each ARRESTED suspect talks when the
// interrogator skill (the detective's +0x70 >> 3, default 16:
// the officer pick_detective drew) plus Constants #123 beats
// loyalty>>3. On talk every non-arrested suspect is flagged wanted.
// (lane LAW2): the result is the talk flag v14 unless every suspect is held
// (0x724AD0: the non-held get 0x40 whether or not they had it, the held are
// counted, and `if (count == held) return 0`). The recode returned "a non-held suspect
// was not wanted yet", which case 4's marking (court opening) made always false.
bool JusticeSystem::squeal_check(CrimeEvent& c, EntityStore& entities) {
    auto& all = entities.all_mutable();
    const int add = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCourtSquealAdd, 0));
    const int skill =
        c.investigator_skill >= 0 ? (c.investigator_skill >> 3) : 16;
    bool talked = false;
    for (std::uint32_t s1 : c.suspects) {
        if (s1 == 0 || s1 > all.size()) continue;
        const Entity& s = all[s1 - 1];
        if (!s.alive || !(s.arrested || s.custody)) continue;
        if (skill + add > (s.loyalty >> 3)) { talked = true; break; }
    }
    if (!talked) return false;
    bool all_held = true;
    for (std::uint32_t s1 : c.suspects) {
        if (s1 == 0 || s1 > all.size()) continue;
        Entity& s = all[s1 - 1];
        if (s.arrested || s.custody) continue;
        all_held = false;
        if (s.alive) s.wanted = true;
    }
    return !all_held;
}

// 0x723E50 (thunk 0x407284), the racket
// crimes' own weekly arm, which 0x723DA0 runs for kinds 44..57 (@0x723DE0) before 0x723FC0:
//  - the crime's cell (0x402851 on its +0 / +2) must be an illegal premises (GetType vt+0x20 ==
//    2) whose type byte +0x54 matches the kind: 1 -> 46, 2 -> 47, 4 -> 50, 6 -> 52, 7 -> 53,
//    8 -> 49, 9 -> 54, 0x0B -> 56, 0x0C -> 57, 0x0E -> 55; anything else (no cell,
//    another type, types 0 / 3 / 5 / 10 / 13, so kinds 44, 45, 48 and 51 always) writes
//    +0x28 := 1 and state 3 (LABEL_23);
//  - then a state-2 crime whose +0x2C is null or not alive (+0x24 & 0x38000000) goes back to
//    state 1; any other state steps +0x28 down while it is non-zero, and at 0 drops
//    ("Dropped a crime event, no more time": +0x28 := 1, state 3).
// 0x723FC0 then runs on the crime (its own case 3 / LABEL_143 step), so outside state 2 the
// byte counts down twice a weekly.
void JusticeSystem::racket_crime_weekly(CrimeEvent& c, const EntityStore& entities,
                                        JusticeWeekly& out) const {
    bool held = false;
    const Cell* cell = grid_ ? grid_->at(c.col, c.row) : nullptr;
    int type = cell ? static_cast<int>(cell->type) : -1;
    if (cell && cell->cls == CellClass::BusinessB &&
        (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF)) {
        // GetType on a part answers its master's (0x6B79A0); the +0x54 byte is the cell's own.
        const Cell* m = grid_->at(cell->master_col, cell->master_row);
        type = m ? static_cast<int>(m->type) : type;
    }
    if (type == 2 && cell->premises) {
        int want = -1;
        switch (cell->premises->ill_type) {
            case 0x01: want = 46; break;
            case 0x02: want = 47; break;
            case 0x04: want = 50; break;
            case 0x06: want = 52; break;
            case 0x07: want = 53; break;
            case 0x08: want = 49; break;
            case 0x09: want = 54; break;
            case 0x0B: want = 56; break;
            case 0x0C: want = 57; break;
            case 0x0E: want = 55; break;
            default: break;
        }
        held = want == static_cast<int>(c.order_type);
    }
    if (!held) {   // LABEL_23
        if (c.state != CrimeState::Dropped) ++out.dropped;
        c.grace = 1;
        c.state = CrimeState::Dropped;
    }
    if (c.state == CrimeState::Investigating) {
        if (investigator_lost(c, entities)) c.state = CrimeState::Pending;
    } else if ((c.grace & 0xFF) != 0) {
        c.grace = (c.grace - 1) & 0xFF;
    } else {
        JUS_TRACE("jus: crime #%u dropped, no more time", c.serial);
        ++out.dropped;
        c.grace = 1;
        c.state = CrimeState::Dropped;
    }
}

// 0x723FC0 CrimeEvent_CourtPipeline (docket-pass service for states 2/4/5).
void JusticeSystem::court_pipeline(CrimeEvent& c, EntityStore& entities,
                                   IRng& rng, JusticeWeekly& out) {
    auto& all = entities.all_mutable();

    // Prune dead/invalid suspect refs (0x724770 shape).
    c.suspects.erase(std::remove_if(c.suspects.begin(), c.suspects.end(),
                                    [&](std::uint32_t s1) {
                                        return s1 == 0 || s1 > all.size() ||
                                               !all[s1 - 1].alive;
                                    }),
                     c.suspects.end());

    // 0x723DA0 -> 0x724770, before the kind switch.
    // A witness does not hold a body. Remove one slot at a time,
    // rechecking the shifted entry and truncating each fifth separately.
    const auto gone = [&](std::uint32_t i1) {
        return !i1 || i1 > all.size() || !all[i1 - 1].alive || all[i1 - 1].burning;
    };
    for (std::size_t i = 0; i < c.witnesses.size();) {
        const auto w1 = c.witnesses[i];
        if (gone(w1)) strike_witness_723BB0(c, w1, &all);
        else ++i;
    }
    // 0x724770. +44 alone is retained by a reference count.
    // The FBI uses a separate detail ID, never a person index.
    if (!c.owner && c.investigator_index1 && gone(c.investigator_index1)) {
        c.investigator_index1 = 0;
        c.investigator_skill = -1;
    }
    if (gone(c.judge_index1)) c.judge_index1 = 0;
    if (gone(c.attorney_index1)) c.attorney_index1 = 0;
    if (c.state == CrimeState::Investigating && investigator_lost(c, entities))
        c.state = CrimeState::Pending;

    // 0x724770 @0x724836-@0x7248xx walks the jury (+0x3C, count +0x38) and removes a
    // juror whose life state (+0x24 & 0x38000000) is not normal, clearing his 0x8000 (a state-3
    // limbo object is looked up again by its +0x40 id and dropped when it is gone). A keeper whose
    // cell no longer holds one (killed, or sold and re-made: the cell then carries a new object under
    // another id) leaves the jury the same way.
    c.jurors.erase(std::remove_if(c.jurors.begin(), c.jurors.end(),
                                  [&](std::uint32_t j1) { return !juror_seated_ok(j1); }),
                   c.jurors.end());

    // The crime weekly 0x723DA0 (thunk 0x404F2A, from the
    // police weekly @0x56E36D / @0x56E249 and the F.B.I.'s @0x4F4A06 / @0x4F4B01) steps the
    // decay bits (docket_pass) and runs the 0x724770 prune (thunk 0x407013, above) for every
    // kind, then hands 0x723FC0 only the kinds of its switch (crime_kind_weekly). A crime of
    // another kind is not dropped for no perps, not stepped through its states and does not
    // count +0x28 down; of 0x724770's tail it keeps the state-2 revert with no squad (+0x2C
    // clear -> state 1). Every recode filing (file_crime's order kinds, the tax and leader
    // raids, the F.B.I. racket rows 45-60) is of a weekly kind, so live play never reaches
    // this; a save or fixture can.
    if (!crime_kind_weekly(c.order_type)) return;
    // Kinds 44-57 take 0x723E50 first (0x407284 @0x723DE0).
    if (c.order_type >= 44 && c.order_type <= 57) racket_crime_weekly(c, entities, out);

    // 0x723FC0 head (lane LAW2): a crime not dropped whose +0x44 victim is one
    // of its own suspects is dropped (+0x28 := 1, state 3), with no refund and no log line
    // (an F.B.I. append or a split can name the victim later).
    if (c.victim_index1 != 0 && c.state != CrimeState::Dropped &&
        std::find(c.suspects.begin(), c.suspects.end(), c.victim_index1) != c.suspects.end()) {
        JUS_TRACE("jus: crime #%u dropped, its victim is a suspect", c.serial);
        c.state = CrimeState::Dropped;
        c.grace = 1;
        ++out.dropped;
    }

    // No suspects left -> "Dropped a crime event, no perps".
    if (c.suspects.empty() && c.state != CrimeState::Concluded &&
        c.state != CrimeState::Dropped) {
        JUS_TRACE("jus: crime #%u dropped, no perps", c.serial);
        c.state = CrimeState::Dropped;
        c.grace = 0;   // +0x28 := 1, then the state-3 arm's `:= 1` and LABEL_143's step down
        ++out.dropped;
        return;
    }

    // One of the five identical refund sites of 0x723FC0 (@0x724343-@0x72436B,
    // @0x724418-@0x724452, @0x7244A6-@0x7244EE, @0x72460A-@0x72463F, @0x7246E5-@0x72471F):
    // +0x28 := 1, state 3, and then the refund gated ONCE on the FIRST suspect's employer
    // (+0x74 != 0); when it holds every suspect's +0x7C word takes value/2 (cdq / sub / sar:
    // C truncation toward 0; a 16-bit add, so it wraps). No per-suspect test. The dead are
    // already pruned (0x724770, above). A crime that drops twice in one pass (case 4's judge
    // and D.A. picks, case 5's) refunds twice and counts twice, as retail does.
    const auto refund_and_drop = [&] {
        c.state = CrimeState::Dropped;
        c.grace = 1;
        ++out.dropped;
        if (c.suspects.empty()) return;
        const std::uint32_t f1 = c.suspects.front();
        if (f1 == 0 || f1 > all.size() || !has_employer(all[f1 - 1], f1, &commands_)) return;
        const int half = c.suspicion / 2;
        for (std::uint32_t s1 : c.suspects) {
            if (s1 == 0 || s1 > all.size()) continue;
            Entity& s = all[s1 - 1];
            s.suspicion = static_cast<std::int16_t>(
                static_cast<std::uint16_t>(s.suspicion) + static_cast<std::uint16_t>(half));
        }
    };

    // (3): the judge / D.A. picks read and bump the caseload dwords (pick_official).
    const auto least_loaded = [&](std::uint8_t tag) -> std::uint32_t {
        return pick_official(entities, tag, c.gang);
    };

    switch (c.state) {
        case CrimeState::Investigating: {
            // Investigator missing/dead -> pending again (04 §5 state 2).
            if (investigator_lost(c, entities)) {
                c.state = CrimeState::Pending;
                break;
            }
            // A police crime's solve and its out-of-time drop
            // are its squad's (police_investigation_weekly, 0x7425E0's goal-33 arm, run ahead
            // of this pass as 0x56D5E0 runs the squads' vt+0x50 @0x56D922-@0x56DB9B before
            // its crime weekly @0x56E249); 0x723FC0 case 2 only sends the crime back to
            // state 1 when its investigator is gone (above).
            // An F.B.I. crime's solve and its out-of-time drop are its
            // detail's (fbi_investigation_weekly, 0x580360's crime arm, run by 0x4F4340 before
            // its crime loop), as the police squad's are; nothing is solved here.
            break;
        }
        case CrimeState::Dropped:
            c.grace = 1;
            break;
        case CrimeState::Solved: {
            // 0x723FC0 case 4 holds the solved crime for its
            // +0x28 window: with the byte at 0 it seats nobody and drops "couldn't arrest
            // anoyone" (the else of `if (+0x28 && jurors == 12)`, refund included); the
            // byte counts down weekly at the function's end (LABEL_143, below the switch).
            if ((c.grace & 0xFF) == 0) {
                JUS_TRACE("jus: crime #%u dropped, couldn't arrest anyone",
                          c.serial);
                refund_and_drop();
                break;
            }
            // Seat jurors up to 12 (0x723FC0 LABEL_31-LABEL_51, lane LAW2): each seat draws
            // rand % count (0x408D96(0x236), count = the pool list's +0x288) and walks the
            // list forward from there, wrapping, to the first keeper not busy (+0x24 & 0x8000,
            // set by the seat 0x723C40); a full lap of busy keepers ends the seating. The
            // pool is retail's city+0x27C, the class-15 keepers (juror_pool
            // retired the tag-16 civilians), busy = seated on this or another live case.
            // A short jury does not open court: LABEL_54's `+0x28 && jurors == 12` fails and
            // the crime drops "couldn't arrest anyone" with the refund. (The recode padded
            // the bench with default jurors, sentinel 0.)
            if (static_cast<int>(c.jurors.size()) < kJurorTarget) {
                // The pool is the class-15 keepers' cells (juror_pool).
                const std::vector<std::uint32_t> pool = juror_pool();
                const auto busy = [&](std::uint32_t idx1) {
                    if (std::find(c.jurors.begin(), c.jurors.end(), idx1) != c.jurors.end())
                        return true;
                    for (const CrimeEvent& o : crimes_) {
                        if (&o == &c) continue;
                        if (o.state != CrimeState::Solved &&
                            o.state != CrimeState::InCourt)
                            continue;
                        for (std::uint32_t j : o.jurors)
                            if (j != 0 && j == idx1) return true;
                    }
                    return false;
                };
                bool exhausted = pool.empty();
                while (static_cast<int>(c.jurors.size()) < kJurorTarget && !exhausted) {
                    const auto n = static_cast<std::uint32_t>(pool.size());
                    const std::uint32_t start = rng.below(n);
                    exhausted = true;
                    for (std::uint32_t k = 0; k < n; ++k) {
                        const std::uint32_t idx1 = pool[(start + k) % n];
                        if (busy(idx1)) continue;
                        c.jurors.push_back(idx1);
                        exhausted = false;
                        break;
                    }
                }
            }
            if (static_cast<int>(c.jurors.size()) < kJurorTarget) {
                JUS_TRACE("jus: crime #%u dropped, jury short (%zu/12)",
                          c.serial, c.jurors.size());
                refund_and_drop();
                break;
            }

            // 12 seated: every suspect goes wanted; need >= 1 arrested to
            // open court, plus a judge and a prosecuting attorney.
            int arrested = 0;
            for (std::uint32_t s1 : c.suspects) {
                if (s1 == 0 || s1 > all.size()) continue;
                Entity& s = all[s1 - 1];
                s.wanted = true;
                if (s.arrested || s.custody) ++arrested;
            }
            // Nobody held yet -> the crime waits, its
            // suspects wanted (0x723FC0 LABEL_54: `if (v21 > 0)` has no else; the drop is
            // the window's, above). The recode dropped it here the first week.
            if (arrested == 0) {
                JUS_TRACE("jus: crime #%u solved, nobody held (window %d)",
                          c.serial, c.grace);
                break;
            }
            // (0x723FC0, @0x724281-@0x724463): state := 5 first; the judge
            // is picked only while +0x30 is null, and the D.A. only while +0x34 is null,
            // whether or not the judge pick dropped the crime (@0x72436D-@0x724372 jumps to
            // the D.A. block from both arms), so two refunds are possible; the +0x28 window
            // is written last, after both picks and after a drop. LABEL_143 then steps it
            // down (below), so a case-4 drop leaves window - 1 and the state-3 countdown
            // (0x4F4340, 0x56D5E0) keeps the crime that many weeks.
            JUS_TRACE("jus: crime #%u gone to court (arrested %d)", c.serial, arrested);
            c.state = CrimeState::InCourt;   // "Crime event has gone to court"
            if (c.judge_index1 == 0) {
                c.judge_index1 = least_loaded(21);
                if (c.judge_index1 == 0) {
                    JUS_TRACE("jus: crime #%u dropped, no judges available", c.serial);
                    refund_and_drop();
                }
            }
            if (c.attorney_index1 == 0) {
                c.attorney_index1 = least_loaded(22);
                if (c.attorney_index1 == 0) {
                    JUS_TRACE("jus: crime #%u dropped, no attorneys available", c.serial);
                    refund_and_drop();
                }
            }
            // The court arm refills +0x28 from the Crime row
            // (`*(v1 + 40) = *(v13 + 32 * kind + 5895)`).
            c.grace = crime_window(c.order_type);
            // (lane LAW2): 0x723FC0 writes no hostility when court opens (the old
            // judge / juror favour bump here was a recode addition).
            if (c.state == CrimeState::InCourt) ++out.to_court;
            break;
        }
        case CrimeState::InCourt: {
            // 0x723FC0 case 5 (lane LAW2): a crime in court with no court record
            // (0x405FEC(serial)) drops "it's gone to court but isn't there" (+0x28 := 1,
            // state 3, no refund); a missing judge (+0x30) or D.A. (+0x34) is re-picked,
            // least loaded, and the crime drops "no judges / attourneys available" with the
            // refund when there is none. The record is the sync pass's (court_case_sync,
            // after the docket, as 0x484CF0 after the crime weeklies), so it exists from
            // the week after the promotion. (The recode only zeroed lost refs and re-picked
            // at the verdict.)
            bool has_record = false;
            for (const CourtCase& cc : court_cases_)
                if (cc.crime_serial == c.serial) { has_record = true; break; }
            if (!has_record) {
                JUS_TRACE("jus: crime #%u dropped, gone to court but isn't there", c.serial);
                c.state = CrimeState::Dropped;
                c.grace = 1;
                ++out.dropped;
                break;
            }
            const auto live = [&](std::uint32_t idx1) {
                return idx1 > 0 && idx1 <= all.size() && all[idx1 - 1].alive;
            };
            if (!live(c.judge_index1)) {
                c.judge_index1 = least_loaded(21);
                if (c.judge_index1 == 0) {
                    JUS_TRACE("jus: crime #%u dropped, no judges available", c.serial);
                    refund_and_drop();
                }
            }
            // LABEL_129 runs after the judge arm whether or not it dropped.
            if (!live(c.attorney_index1)) {
                c.attorney_index1 = least_loaded(22);
                if (c.attorney_index1 == 0) {
                    JUS_TRACE("jus: crime #%u dropped, no attorneys available", c.serial);
                    refund_and_drop();   // a second refund when the judge arm dropped too
                }
            }
            break;
        }
        default:
            break;
    }
    // LABEL_143, `return --*(u8 *)(this + 40)`: every state the
    // docket hands 0x723FC0 (all but 3 and 6, 0x56D5E0 @0x56E22F-@0x56E249) steps the byte
    // down, wrapping at 0 (a crime left in state 1 wraps to 255). A1: a crime dropped
    // in this very call is stepped down too (every drop writes +0x28 := 1, and a state-3 crime
    // reaches LABEL_143 through `case 3`), so it ends the pass at 0 and the docket's state-3
    // arm deletes it at the next pass; a case-4 court drop ends at window - 1 (L541 writes
    // the window after the picks). The recode left such a crime at 1, one pass late.
    c.grace = (c.grace - 1) & 0xFF;
}

// Who solves a police crime. Not the cuff: the
// street arrest's station bank (the tag-18 squad's goal 32, 0x746950 case 3) appends the man
// and books the press record, and nothing else touches a crime's state. The police
// investigation former 0x576B30 gives a state-1 crime with a suspect a squad (0xCC, its +0xC0
// the crime, the crime's +0x2C the squad, state 2, a goal 33 on it; +0x28 is not written), and
// the squad's weekly 0x7425E0 (squad vtable 0x782360 + 0x50) runs, for goal 33, this arm
// (@0x742FE4-@0x74325F) over its crime, before the police weekly's crime pass:
//  - the crime's +0x2C not this squad -> state 3, +0x28 := 1 (@0x742FF2; the recode's link
//    is the investigator_skill, so never);
//  - faction = the first suspect's +0x84 & 0x1F, 15 with none (@0x743018);
//  - the squad on that faction's payroll (0x406DF7 = 0x51B2C0, @0x74303B) -> "investigator on
//    payroll", state 3 (the recode decides this at the draft: the named reduction);
//  - every witness slot j (+0x1C, count +0x18, j stepping on while a removal shifts the later
//    slots down): (squad +0x70 >> 2) + witness.0x5A2AB0(faction) (+0x18 + f) -
//    witness.0x5A42B0(faction) (+0x1C + f) > 0 (both getters 0 for f >= 4) -> 0x723BB0
//    takes him off the list (value -= value / 5) and then value := 20 * value / 100
//    (@0x743079-@0x743108);
//  - a witness left and value + rand(0x1F3) % 50 + squad +0x70 > 300 (@0x74310A-@0x743138)
//    -> "Crime solved": state 4 (@0x74317C); a murder (kind 26) whose victim (+0x44, 0x724DC0)
//    is of class 19 / 20 / 17 / 18 gives each suspect +4 on the +0xA0 low five bits,
//    wrapping (@0x743194-@0x7431EB); 0x724750 refills +0x28 (@0x7431F3); the squad's +0xC0
//    := 0 and it disbands;
//  - else with +0x28 at 0 (@0x743204) -> "no more time for investigation", state 3, +0x28
//    := 1; the squad disbands.
// The draw is made only with a witness left. The squad's +0x70 is the officer's it was
// copied from: the recode's investigator_skill. The install's EventLog.txt (a
// retail run of unrecorded provenance) agrees on the budget: extort crimes 0-3 (Crime row 18,
// investigation 2) filed in week 5 drop "no more time" at the week-8 weekly, the third after
// the filing, and no crime is solved in its eight weeks.
// Reductions (named): the squad's own life (its car, members, walk to the crime, the
// disband) is the recode's investigation-detail officer; the +0x2C test; the weekly payroll
// test (at the draft); a witness index no person holds reads the getters' 0.
void JusticeSystem::police_investigation_weekly(EntityStore& entities, JusticeWeekly& out,
                                                IRng& rng) {
    auto& all = entities.all_mutable();
    // (0x56D5E0 @0x56D922-@0x56DB9B over +0x158, list order; 0x7425E0 @0x742FE4-@0x74325F):
    // the arm runs per SQUAD. `+0xC0 == 0` -> disband. The crime's +0x2C not this squad -> state 3,
    // +0x28 := 1. The squad on the crime's faction payroll (its own flag A bit, set after a
    // lawyer employed the head; a fresh squad has it clear) -> "investigator on payroll", state 3.
    // The squad's +0x70 is its head's. A squad persists while it holds a crime outside state 3.
    for (const InvestigationSquadRef& ref : inv_squads_) {
        const auto drop = [&](CrimeEvent& cr) {
            cr.state = CrimeState::Dropped;
            cr.grace = 1;   // +0x28 := 1
            cr.investigator_skill = -1;
            ++out.dropped;
        };
        CrimeEvent* cp = ref.crime_serial != 0 ? find_by_serial(ref.crime_serial) : nullptr;
        if (cp && cp->owner != 0) cp = nullptr;
        if (!cp || ref.head_index1 == 0 || ref.head_index1 > all.size()) {
            out.investigation_disband.push_back(ref.head_index1);   // +0xC0 == 0: LABEL_178
            continue;
        }
        CrimeEvent& c = *cp;
        const Entity& head = all[ref.head_index1 - 1];
        if (c.state == CrimeState::Investigating) {
            if (c.investigator_index1 != ref.head_index1) {
                JUS_TRACE("jus: crime #%u dropped, its +0x2C is not squad %u", c.serial,
                          ref.head_index1);
                drop(c);
            } else {
                int faction = 15;
                if (!c.suspects.empty()) {
                    const std::uint32_t s1 = c.suspects.front();
                    if (s1 > 0 && s1 <= all.size()) {
                        const int g = all[s1 - 1].gang;
                        faction = (g >= 0 && g < kMaxGangs) ? g : 15;
                    }
                }
                if (on_payroll_of(head, faction)) {
                    JUS_TRACE("jus: crime #%u dropped, investigator on payroll", c.serial);
                    drop(c);
                } else {
                    const int skill = head.police_stats[0];   // the squad's +0x70
                    const int skill4 = skill >> 2;   // `shr al, 2` on the u8
                    for (std::size_t j = 0; j < c.witnesses.size();) {
                        const std::uint32_t w1 = c.witnesses[j];
                        int hostility = 0, fear = 0;
                        if (faction < kMaxGangs && w1 > 0 && w1 <= all.size()) {
                            hostility =
                                all[w1 - 1].attitude_hostility[static_cast<std::size_t>(faction)];
                            fear = all[w1 - 1].attitude_fear[static_cast<std::size_t>(faction)];
                        }
                        // The program strikes off the witness who will talk and keeps the one who is
                        // afraid, though only a man with hostility - fear > 64 becomes a witness (0x4DBD10).
                        const bool talks = skill4 + hostility - fear > 0;
                        if (talks != fix_original_bugs_) {
                            (void)strike_witness_723BB0(c, w1, &all);   // 0x723BB0
                            c.suspicion = 20 * c.suspicion / 100;      // @0x7430DD-@0x7430EE
                            if (fix_original_bugs_) continue;   // the next man stands in this slot now
                        }
                        ++j;   // after a removal too (@0x7430F1-@0x743108)
                    }
                    if (!c.witnesses.empty() &&
                        c.suspicion + static_cast<int>(rng.below(50)) + skill > 300) {
                        JUS_TRACE("jus: crime #%u solved by its squad", c.serial);
                        c.state = CrimeState::Solved;
                        if (c.order_type == 26 && c.victim_index1 > 0 &&
                            c.victim_index1 <= all.size() && is_police(all[c.victim_index1 - 1])) {
                            for (const std::uint32_t s1 : c.suspects) {
                                if (s1 == 0 || s1 > all.size()) continue;
                                Entity& s = all[s1 - 1];
                                const unsigned v = s.cop_kills;
                                s.cop_kills =
                                    static_cast<std::uint8_t>((v & 0xE0u) | ((v + 4u) & 0x1Fu));
                            }
                        }
                        c.grace = crime_window(c.order_type);
                        ++out.squad_solved;
                        out.investigation_disband.push_back(ref.head_index1);   // +0xC0 := 0
                        continue;
                    }
                    if ((c.grace & 0xFF) == 0) {
                        JUS_TRACE("jus: crime #%u dropped, no more time for investigation",
                                  c.serial);
                        drop(c);
                    }
                }
            }
        }
        // a crime still set and not in state 3 -> the squad persists.
        if (c.state == CrimeState::Dropped) out.investigation_disband.push_back(ref.head_index1);
    }
}

// (0x576B30 L38 -> 0x406979 -> 0x57E890, comparator 0x40394F -> 0x57A1E0): the police
// docket (+0xF8) is sorted in place by the table byte_79D558[crime kind +6] (kinds 32.. read 0,
// bytes 0x79D578..0x79D594), ascending: the pivot rand(0x272) % count stays in its equal class,
// the inner arms rand(0x271) (retail_list_sort). The sorted police crimes take the slots the
// police docket's crimes held in crimes_.
void JusticeSystem::sort_police_docket(IRng& rng) {
    static constexpr std::uint8_t kPriority[32] = {30, 10, 30, 0, 30, 7, 30, 8, 30, 30, 30,
                                                   30, 12, 30, 11, 30, 30, 10, 9, 11, 6, 5,
                                                   30, 1, 7, 3, 2, 8, 4, 30, 30, 12};
    std::vector<std::size_t> slots;
    for (std::size_t i = 0; i < crimes_.size(); ++i)
        if (crimes_[i].owner == 0) slots.push_back(i);
    if (slots.size() < 2) return;
    const auto prio = [&](std::size_t slot) {
        const unsigned k = crimes_[slot].order_type;
        return k < 32 ? static_cast<int>(kPriority[k]) : 0;
    };
    std::vector<std::size_t> order = slots;
    retail_list_sort(
        order,
        [&](std::size_t pivot, std::size_t e) {   // 0x57A1E0: -1 when the element's byte is greater
            const int pe = prio(e), pp = prio(pivot);
            return pe > pp ? -1 : (pe < pp ? 1 : 0);
        },
        &rng);
    std::vector<CrimeEvent> sorted;
    sorted.reserve(order.size());
    for (const std::size_t o : order) sorted.push_back(std::move(crimes_[o]));
    for (std::size_t k = 0; k < slots.size(); ++k) crimes_[slots[k]] = std::move(sorted[k]);
}

bool JusticeSystem::investigator_lost(const CrimeEvent& c, const EntityStore& entities) const {
    if (c.owner != 0) return c.investigator_skill < 0;
    // 0x723FC0 case 2: +0x2C null, or its life state (+0x24 & 0x38000000) not clear.
    if (c.investigator_index1 == 0 || c.investigator_index1 > entities.size()) return true;
    return !entities.all()[c.investigator_index1 - 1].alive;
}

// Both dockets delete a crime that sat out its state-3
// countdown through 0x40381E = 0x724DD0 ("Crime deleted": the police weekly 0x56D5E0's call
// @0x56E3DB, the F.B.I. weekly 0x4F4340's @0x4F4B69). For any state but 6 that walks the suspects (+0x10 list,
// +0x0C count) and clears +0x84 0x40 and 0x80 on each (@0x724F9A-@0x724FAE), with no test of
// another crime naming him; a later state-4 crime in the same loop marks him again (0x723FC0
// case 4). The duplicate delete (the "Duplicate crime deleted" arm) frees the record with
// 0x723040 only, and state 6 is the court's (case_delete). The 0x80 half is cleared
// too (@0x724FA9 &= ~0x40 then @0x724FAE &= ~0x80, no list unlink, no move): `arrested` and,
// for a raided command, `held_standing` (the sub-state of it). The recode's 0x80 is `arrested` OR
// `custody` (police_look.cpp held()), so a banked man's custody ends with it (free_suspect).
// Both this delete and an acquittal (0x485030 @0x485202-@0x485227) free the man although another case, solved or
// in court, names him too: a hood named in several cases walks out with the first one dropped, and the court then
// closes his trial because nobody is held. With the correction such a man stays wanted and held.
static bool wanted_elsewhere(const std::vector<CrimeEvent>& crimes, const CrimeEvent& c, std::uint32_t idx1) {
    return std::any_of(crimes.begin(), crimes.end(), [&](const CrimeEvent& o) {
        return &o != &c && (o.state == CrimeState::Solved || o.state == CrimeState::InCourt) &&
               std::find(o.suspects.begin(), o.suspects.end(), idx1) != o.suspects.end();
    });
}

void JusticeSystem::release_dropped_suspects(const CrimeEvent& c, EntityStore& entities,
                                             const std::vector<GangDef>* gangs,
                                             JusticeWeekly& out) {
    for (const std::uint32_t s1 : c.suspects)
        if (!fix_original_bugs_ || !wanted_elsewhere(crimes_, c, s1)) free_suspect(entities, s1, gangs, out);
}

void JusticeSystem::free_suspect(EntityStore& entities, std::uint32_t idx1,
                                 const std::vector<GangDef>* gangs, JusticeWeekly& out) {
    auto& all = entities.all_mutable();
    if (idx1 == 0 || idx1 > all.size()) return;
    Entity& s = all[idx1 - 1];
    s.wanted = false;
    s.arrested = false;
    s.held_standing = false;
    if (!s.custody || s.convicted) return;   // a convict of another case waits for his removal
    s.custody = false;
    s.escort_officer = 0;
    s.held_by1 = 0;
    fbi_custody_.erase(std::remove(fbi_custody_.begin(), fbi_custody_.end(), idx1), fbi_custody_.end());
    if (gangs && s.gang >= 0 && static_cast<std::size_t>(s.gang) < gangs->size()) {
        const GangDef& gd = (*gangs)[static_cast<std::size_t>(s.gang)];
        if (gd.hq_col >= 0) {
            s.fine_col = static_cast<std::uint16_t>(gd.hq_col);
            s.fine_row = static_cast<std::uint16_t>(gd.hq_row);
        }
    }
    ++out.releases;
}

// (round 11): the crime cell's test shared by the F.B.I. docket (0x4F5AE0 @0x4F5E57-
// @0x4F5E6D) and the detail's roll (0x580360 @0x580E08): the cell 0x664D50(+0, +2) must
// answer GetType (vt+0x20) == 2, then its occupier (vt+0xA8) must be non-null. Nothing reads the
// premises or its ill_type: the capture 2026-12-17 (capprobe IPREM, runs A + B: 118 tests on 19 cells,
// every one vtable 0x781600, cell+7 = 2, vt+0x20 = 2; none a front type 3 / 9) shows the cell the
// test reads is a building cell. A part forwards vt+0x20 / vt+0xA8 to its master (0x6B79A0, as the
// fire port reads them). Returns the cell whose runner is the occupier, or null (gate failed).
static const Cell* crime_building_cell_(const CityGrid* grid, const CrimeEvent& c) {
    if (!grid) return nullptr;
    const Cell* cell = grid->at(c.col, c.row);
    if (!cell) return nullptr;
    if (cell->cls == CellClass::BusinessB &&
        (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF)) {
        const Cell* m = grid->at(cell->master_col, cell->master_row);
        if (m) cell = m;
    }
    return cell->type == 2 ? cell : nullptr;
}

// Who solves an F.B.I. crime. The F.B.I. opener
// 0x4F6BC0 draws a pool agent (rand(0x158) % count), copies him into a 0xC8 detail (0x585A80 over
// the person copy, class 20), gives it a goal 33 and links the crime (+0xBC / +0x2C, state 2).
// The detail's weekly 0x580360 (vt+0x50; 0x4F4340 runs its two detail lists @0x4F4618 /
// @0x4F468E before the custody walk and the crime loop) delivers a held captive first
// (OrderSystem::fbi_detail_weekly), then at LABEL_154 works its +0xBC crime:
//  - the crime's +0x2C not this detail -> +0x28 := 1, state 3 (@0x580DD2-@0x580DE6; the
//    recode's link is the investigator_skill, so never);
//  - a kind below 0x2C: value (+0x24) + detail +0x70 + rand(0x15C) % 32 > 255 (@0x580EB0-
//    @0x580ED9, `cmp eax, 0FFh; setnle`);
//  - a kind of 0x2C and up, no draw: the crime's cell (0x402851) an illegal premises
//    (vt+0x20 == 2) with an occupier (vt+0xA8) of class 28, and value + detail +0x70 + the
//    F.B.I.'s pressure (force +0x190 + 4 * the manager's +0x84 & 0x1F) > manager +0xB5 +
//    manager +0xAF + 180 (@0x580E08-@0x580EAC); a failed cell test is a failed roll;
//  - solved -> "Crime solved", state 4 (@0x580F37); a kind-26 crime whose victim (0x4013CA =
//    0x724DC0, +0x44) is of class 19 / 20 / 17 / 18 gives each suspect +4 on his +0xA0 low five
//    bits, wrapping (@0x580F42-@0x580F91); 0x401C8A = 0x724750 refills +0x28 (@0x580F99) and
//    the detail's +0xBC := 0;
//  - else with +0x28 at 0 -> "Dropped a crime event, investigation out of time", +0x28 := 1,
//    state 3 (@0x580FAA-@0x581002).
// A crime left in state 3 or solved disbands the detail (LABEL_183).
// The detail is the pool agent the opener drew (FbiState::details, list order); the
// roll reads his +0x70, kept on the crime as investigator_skill (>= 0 while a detail works it).
// The walk is the details' list order (0x4F4340 @0x4F4618), not the crimes'. A detail whose crime
// is gone, dropped by another path or past Investigating disbands (LABEL_183): the agent returns
// at the pool tail with only +0x70 / +0x73 kept (0x427F20), no immediate return at a docket
// deletion (the detail finds the crime gone at its next weekly).
// (round 11): the cell test is the capture's building cell (cell type 2 = vt+0x20,
// crime_building_cell_), no longer the recode's "premises with an ill_type".
// Reductions (named): the occupier is the cell's live runner, and a faction outside 0..31 reads
// pressure 0 (retail indexes force +0x190 by the manager's +0x84 & 0x1F, the recode keeps 4);
// the +0x2C test. CHOICE: a solved crime keeps the solver's
// investigator_skill (the court's squeal read, squeal_check, takes it as before; what retail's
// crime +0x2C holds once the detail is gone is not settled), a dropped one resets it to -1.
void JusticeSystem::fbi_investigation_weekly(EntityStore& entities, JusticeWeekly& out,
                                             IRng& rng) {
    auto& all = entities.all_mutable();
    for (std::size_t di = 0; di < fbi_.details.size();) {
        // 0x580360 @0x580380: the detail's own 0x5D1EC0 first (the home gate, one draw or more).
        if (fbi_agent_weekly_) fbi_agent_weekly_(fbi_.details[di].agent, rng);
        if (fbi_.details[di].raid) {
            // A raid detail (0x4F6ED0). 0x580360 @: each man's
            // vt+0x50 (0x5D1EC0) after the detail's own. It stays while its raid is out (its order
            // +0x54 not done); once it is done the detail disbands (@: no order): the
            // lead agent goes back at the pool tail (0x427F20, +0x70 / +0x73 kept), then each man
            // takes one more weekly (@) and follows, unchanged (+0x71 / +0x72 kept).
            // (b): a detail that still holds a goal does not wait either. After
            // the no-order test (@) 0x580360 clears the goal's work list (0x407FD1 =
            // 0x5631B0, @L453) and tests the goal's type byte (+0x10, the goal type: 10 the car, 0x15
            // the raid, 0x20 the escort, 0x1A the kill, 0x21 the investigation) against 33
            // (@L455): anything but an investigation disbands at once, the same disband as the
            // no-goal one (@: the lead copied back to the pool tail, each man's weekly and
            // back to the pool, the car and the detail deleted). A raid detail never reaches the
            // crime arm (@); round 5's "still out waits / mismatch arm" read was wrong. The
            // visible squad is the detail's agents, now gone: dissolved and retired (fbi_raid_release_).
            FbiDetailRec& rd = fbi_.details[di];
            if (fbi_agent_weekly_)
                for (FbiAgent& m : rd.men) fbi_agent_weekly_(m, rng);
            if (fbi_raid_release_) fbi_raid_release_(rd);
            FbiAgent back = rd.agent;
            fbi_agent_copy_quartet(back);
            fbi_.pool.push_back(back);
            for (FbiAgent& m : rd.men) {
                if (fbi_agent_weekly_) fbi_agent_weekly_(m, rng);
                fbi_.pool.push_back(m);
            }
            fbi_.details.erase(fbi_.details.begin() + static_cast<std::ptrdiff_t>(di));
            if (di > 0) break;   // GX10: the same list remover (0x4F4340 @0x4F4618)
            continue;
        }
        CrimeEvent* cp = find_by_serial(fbi_.details[di].crime_serial);
        // @0x580DD2-@0x580DE6: a crime whose +0x2C names another object is dropped.
        if (cp && cp->owner == 1 && cp->state == CrimeState::Investigating &&
            cp->investigator_skill >= 0 && cp->investigator_index1 != fbi_.details[di].id) {
            JUS_TRACE("jus: F.B.I. crime #%u dropped, its +0x2C is not the detail", cp->serial);
            cp->state = CrimeState::Dropped;
            cp->grace = 1;
            cp->investigator_skill = -1;
            ++out.dropped;
            cp = nullptr;
        } else if (cp && cp->owner == 1 && cp->state == CrimeState::Investigating &&
            cp->investigator_skill >= 0) {
            CrimeEvent& c = *cp;
            const int skill = c.investigator_skill & 0xFF;
            bool solved = false;
            if (c.order_type < 0x2C) {
                solved = c.suspicion + skill + static_cast<int>(rng.below(32)) > 255;
            } else if (grid_) {
                const Cell* cell = crime_building_cell_(grid_, c);
                if (cell && cell->runner_entity != 0 && cell->runner_entity <= all.size()) {
                    const Entity& mgr = all[cell->runner_entity - 1];
                    if (mgr.alive && mgr.raw_tag == 28) {
                        const int mg = mgr.gang;
                        const int press = (mg >= 0 && mg < kMaxGangs)
                                              ? fbi_.pressure[static_cast<std::size_t>(mg)]
                                              : 0;
                        solved = c.suspicion + skill + press >
                                 static_cast<int>(mgr.organisation) +
                                     static_cast<int>(mgr.business) + 180;
                    }
                }
            }
            if (solved) {
                JUS_TRACE("jus: F.B.I. crime #%u solved by its detail", c.serial);
                c.state = CrimeState::Solved;
                if (c.order_type == 26 && c.victim_index1 > 0 && c.victim_index1 <= all.size() &&
                    is_police(all[c.victim_index1 - 1])) {
                    for (const std::uint32_t s1 : c.suspects) {
                        if (s1 == 0 || s1 > all.size()) continue;
                        Entity& s = all[s1 - 1];
                        const unsigned v = s.cop_kills;
                        s.cop_kills = static_cast<std::uint8_t>((v & 0xE0u) | ((v + 4u) & 0x1Fu));
                    }
                }
                c.grace = crime_window(c.order_type);
                ++out.fbi_solved;
            } else if ((c.grace & 0xFF) == 0) {
                JUS_TRACE("jus: F.B.I. crime #%u dropped, investigation out of time", c.serial);
                c.state = CrimeState::Dropped;
                c.grace = 1;
                c.investigator_skill = -1;
                ++out.dropped;
            }
            if (c.state == CrimeState::Investigating) {   // still working it
                ++di;
                continue;
            }
        } else if (cp && cp->owner == 1 && cp->state == CrimeState::Dropped) {
            cp->investigator_skill = -1;
        }
        // LABEL_183: the detail disbands; the agent goes back at the pool tail (0x427F20).
        FbiAgent back = fbi_.details[di].agent;
        fbi_agent_copy_quartet(back);
        fbi_.pool.push_back(back);
        fbi_.details.erase(fbi_.details.begin() + static_cast<std::ptrdiff_t>(di));
        // GX10 (0x4F4340 @0x4F4618): the F.B.I. list's remover recycles the node with its next
        // pointer zeroed, and the walk reads the next node from that cached node: after a detail
        // that is not the list head dissolves the walk ends, so the later details take no weekly
        // this week. A head that dissolves leaves the new head current, and the walk goes on.
        if (di > 0) break;
    }
}

// The pool's weekly, 0x4F4340 @0x4F464F-@0x4F46CE: every pool agent's vt+0x50 = 0x5D1EC0
// in pool order, after the details' weeklies and before the custody walk.
void JusticeSystem::fbi_pool_weekly(IRng& rng) {
    if (!fbi_agent_weekly_) return;
    for (FbiAgent& a : fbi_.pool) fbi_agent_weekly_(a, rng);
}

// 04 §4 step 9 / §8 step 5: the crime docket pass for one owner.
void JusticeSystem::docket_pass(EntityStore& entities, const std::vector<GangDef>* gangs,
                                std::uint8_t owner,
                                JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();

    // The police squads' weeklies (police_investigation_weekly) and the
    // prisoner walk run before this pass, from weekly_tick, as 0x56D5E0 orders them.

    // Dedupe pending crimes: same kind, same cell, same suspect set.
    for (std::size_t i = 0; i < crimes_.size(); ++i) {
        CrimeEvent& a = crimes_[i];
        if (a.owner != owner || a.state != CrimeState::Pending) continue;
        for (std::size_t j = i + 1; j < crimes_.size(); ++j) {
            CrimeEvent& b = crimes_[j];
            if (b.owner != owner || b.state != CrimeState::Pending) continue;
            if (b.order_type != a.order_type || b.col != a.col ||
                b.row != a.row || b.suspects != a.suspects)
                continue;
            b.state = CrimeState::Deleting;   // "Duplicate crime deleted"
            b.cop_victim = false;             // dupes don't own the counter
        }
    }

    for (CrimeEvent& c : crimes_) {
        if (c.owner != owner) continue;
        switch (c.state) {
            case CrimeState::Pending:
                if (c.decay != 0) --c.decay;   // 0x723DA0 head
                court_pipeline(c, entities, rng, out);
                break;
            case CrimeState::Dropped:
                // Grace ONLY ticks here (04 §11.3): -1/week, delete at 0.
                if (c.grace > 0) { --c.grace; break; }
                c.state = CrimeState::Deleting;   // "Crime deleted"
                release_dropped_suspects(c, entities, gangs, out);
                break;
            case CrimeState::Deleting:
                break;
            default:   // Investigating / Solved / InCourt / Concluded
                if (c.decay != 0) --c.decay;   // 0x723DA0 head
                court_pipeline(c, entities, rng, out);
                break;
        }
    }

    // Physical erase of Deleting records; kind-26 crimes with a police
    // victim give every suspect their cop-killer decrement back — on the
    // POLICE docket only (0x56D5E0; the FBI docket's delete in
    // 0x4F4340 has no such step). A zero count stays 0.
    for (CrimeEvent& c : crimes_) {
        if (c.owner != owner || c.state != CrimeState::Deleting) continue;
        if (owner == 0 && c.cop_victim && c.order_type == 26)
            for (std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size()) cop_kills_sub1(all[s1 - 1]);
    }
    crimes_.erase(std::remove_if(crimes_.begin(), crimes_.end(),
                                 [owner](const CrimeEvent& c) {
                                     return c.owner == owner &&
                                            c.state == CrimeState::Deleting;
                                 }),
                  crimes_.end());
}

// The FBI gang-suspicion engine 0x4F5860 (functions/04f/004F5860.txt;
// called once per gang from 0x65FA00, after the four finance cores):
//   factor = AI ? (opp == 2 ? 14 : 10) : (opp == 0 ? 16 : opp == 2 ? 8 : 10)
//   base   = factor * legal(+0x4F0) / 10, floor 100
//   v2     = retained accountant's +0x80 (AI) or 2*+0x80/3 (human); 0 -> 1
//   rise   = (i64)(((double)(illegal(+0x4F4) / base) - (v2*0.12 + 9.88))*2.0)
// clamped 0..255 (the three doubles are exactly 0.12 / 9.88 / 2.0 at
// 0x77F3E0/E8/F0; __ftol truncates toward zero); the GangCommand's +0x7C word
// takes the rise capped at 255, and above 200 it arms the op record
// {18, Crime[18].suspicion} (city+0x1944) over any weaker op. fbi+0x190 =
// the rise. A negative illegal lane zeroes the pressure and adds nothing.
// The gang must stand (the command's alive gate) — inactive gangs are left
// untouched.
void JusticeSystem::fbi_gang_suspicion_weekly(std::vector<GangDef>& gangs,
                                              const std::vector<GangLedger>& week,
                                              const EntityStore& entities,
                                              int opponents, int ignored_percent) {
    const auto& all = entities.all();
    const int op18 = row_for(18).suspicion;
    for (std::size_t g = 0; g < gangs.size() && g < kMaxGangs; ++g) {
        GangDef& gd = gangs[g];
        if (!gd.active) continue;
        const bool ai = !gd.human;   // 0x407AF4 = the city+1532+g AI byte
        int factor = 10;
        if (ai) {
            if (opponents == 2) factor = 14;
        } else if (opponents == 0) {
            factor = 16;
        } else if (opponents == 2) {
            factor = 8;
        }
        const std::int64_t legal = g < week.size() ? week[g].legal_income : 0;
        const std::int64_t illegal =
            g < week.size() ? week[g].illegal_income : 0;
        if (illegal < 0) {
            fbi_.pressure[g] = 0;
            continue;
        }
        std::int64_t base = factor * legal / 10;
        if (base < 100) base = 100;
        base = base * ignored_percent / 100;   // a custom game can let more illegal money pass
        int v2 = 0;
        const std::uint32_t a1 = gd.accountant_index1;
        if (a1 > 0 && a1 <= all.size() && all[a1 - 1].alive &&
            all[a1 - 1].gang == static_cast<int>(g)) {
            // (lane LAW2): +0x80 Intelligence, `*(u8 *)(acct + 128)` (0x4F5860
            // L57 / L59), Entity::intelligence (was the Entity::stealth proxy).
            const int skill = all[a1 - 1].intelligence;
            v2 = ai ? skill : 2 * skill / 3;
        }
        if (v2 == 0) v2 = 1;
        const auto whole_income = illegal / base;   // retail divides before conversion
        const double r =
            (static_cast<double>(whole_income) -
             (static_cast<double>(v2) * 0.12 + 9.88)) *
            2.0;
        std::int64_t rise = static_cast<std::int64_t>(r);
        if (rise < 0) rise = 0;
        if (rise > 255) rise = 255;
        const std::int64_t word = gd.fbi_suspicion + rise;
        gd.fbi_suspicion = static_cast<std::int16_t>(word <= 255 ? word : 255);
        if (gd.fbi_suspicion > 200 && fbi_.ops[g].value < op18) {
            // "FBI suspicion high enough for prosecution of gang %d"
            fbi_.ops[g].kind = 18;
            fbi_.ops[g].value = op18;
        }
        fbi_.pressure[g] = static_cast<std::int32_t>(rise);
    }
}

// 0x4F5AE0 FBI_PlanWeeklyRaids: op-record consumption (leader arrests),
// accountant flagging, docket dispatch (investigations), street flagging.
void JusticeSystem::fbi_weekly_plan(EntityStore& entities,
                                    std::vector<GangDef>* gangs,
                                    JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();
    const std::size_t gang_n = gangs ? gangs->size() : 0;

    // Steps 1-2 run per gang under the GangCommand gate (0x4F5AE0:
    // the command alive and not arrested — the recode's command person is
    // the gang's tag-31 leader, alive and at large).
    for (std::size_t g = 0; g < gang_n && g < kMaxGangs; ++g) {
        std::uint32_t boss1 = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(g) || e.raw_tag != 31) continue;
            if (e.arrested || e.custody) continue;
            boss1 = static_cast<std::uint32_t>(i) + 1;
            break;
        }
        if (boss1 == 0) continue;
        const GangDef& gd = (*gangs)[g];

        // 1. Leader arrest op — an armed record whose order row carries a
        // sentence weight is consumed as a pre-solved FBI raid on the boss
        // ("Organised a raid to arrest gang leader %d for %s"); consumption
        // zeroes the whole record (kind AND value, 0x4F5AE0).
        FbiOpRecord& rec = fbi_.ops[g];
        if (rec.value > 0 && row_for(rec.kind).sentence > 0) {
            CrimeEvent ev;
            ev.serial = next_serial_++;
            ev.order_type = rec.kind;
            ev.state = CrimeState::Solved;   // pre-solved
            ev.owner = 1;                    // FBI docket
            ev.suspicion = rec.value;
            // The ctor 0x722DF0(kind) (@0x4F5C2B) seeds +0x28;
            // the raid writes +0x20, +0x24, the suspect and the state, not +0x28.
            ev.grace = crime_window(rec.kind);
            ev.gang = static_cast<int>(g);
            ev.col = static_cast<std::uint16_t>(
                gd.hq_col >= 0 ? gd.hq_col : all[boss1 - 1].fine_col);
            ev.row = static_cast<std::uint16_t>(
                gd.hq_row >= 0 ? gd.hq_row : all[boss1 - 1].fine_row);
            ev.suspects.push_back(boss1);
            all[boss1 - 1].wanted = true;
            crimes_.push_back(std::move(ev));
            rec = FbiOpRecord{};   // op consumed
            ++out.fbi_ops_consumed;
        }

        // 2. Accountant flag (0x4F5AE0): the RETAINED
        // accountant (+0x488) is flagged wanted ("Flagging accountant %d for
        // arrest") when `Crime[37].suspicion x evasion_weeks(acct) + zeal >
        // (acct+0x80 >> 1) + 150` — his 16-week ring of levy skims against
        // his skill (+0x80 Intelligence, 0x4F5AE0 L138, lane LAW2: Entity::
        // intelligence, was the Entity::stealth proxy). The old pass here
        // was a ledger-ratio roll misattributed to 0x4F6220 (which is the
        // FBI laundering/fencing raid).
        const std::uint32_t a1 = gd.accountant_index1;
        if (a1 > 0 && a1 <= all.size() && all[a1 - 1].alive &&
            all[a1 - 1].gang == static_cast<int>(g)) {
            Entity& acct = all[a1 - 1];
            const int evidence = row_for(37).suspicion * evasion_weeks(acct) +
                                 static_cast<int>(fbi_.zeal);
            if (evidence > (static_cast<int>(acct.intelligence) >> 1) + 150 &&
                !acct.wanted) {
                acct.wanted = true;
                ++out.street_wanted;
            }
        }
    }

    // 3. Docket dispatch (FBI crimes, unassigned): pending street crimes
    // (kind < 44) open an investigation when `value + zeal + (rand&0x1F) -
    // 255 > 0` (0x4F5AE0 the ZEAL byte fbi+0x04, not the
    // per-gang pressure, which only the kind >= 44 racket branch reads:
    // `value + zeal + pressure[mgrGang] > mgr+0xB5 + mgr+0xAF + 180` against
    // the tag-28 manager of the crime cell, which must be an illegal-
    // premises cell (vt+0x20 GetType == 2). That gate keeps the
    // laundering/fencing rows 0x3B/0x3C — filed on LEGAL fronts, types 3/9
    // — out of the branch; its live inputs are the 0x4F7750 racket events
    // (World::report_premises_to_fbi, rows 45..58 at an illegal
    // premises). The branch draws NO random number. Both branches open the
    // investigation through 0x4F6BC0 (the recode's stand-in: state 2,
    // interrogation skill 128, the Crime.xtx week budget; retail draws a
    // pool agent into a 0xC8 detail and leaves the crime pending when the
    // pool is empty). Solved/court crimes keep their suspects on the wanted
    // rolls (the raid squads flag every occupant — folded to suspects); the
    // state-4 raid arm for the racket rows is World::run_police_raids.
    // 0x4F6BC0. An empty pool (count +0xE4 <= 0, @0x4F6BDD) returns with nothing drawn
    // or written: the crime stays Pending and is tried again next week. Else idx = rand(0x158) %
    // count (@0x4F6BEE), the agent leaves the pool, a detail takes his +0x70 / +0x73 (0x585A80),
    // links the crime (+0xBC / +0x2C) and the crime goes to state 2.
    const auto open_investigation = [&](CrimeEvent& c) {
        if (fbi_.pool.empty()) return;
        const std::size_t idx = rng.below(static_cast<std::uint32_t>(fbi_.pool.size()));
        FbiAgent a = fbi_.pool[idx];
        fbi_.pool.erase(fbi_.pool.begin() + static_cast<std::ptrdiff_t>(idx));
        fbi_agent_copy_quartet(a);
        const std::uint32_t id = fbi_.mint_detail_id();
        fbi_.details.push_back(FbiDetailRec{id, c.serial, a});
        c.state = CrimeState::Investigating;
        c.investigator_index1 = id;            // crime +0x2C := detail (@0x4F6E60-@0x4F6E8A)
        c.investigator_skill = a.quartet[0];   // the detail's +0x70
        const data::CrimeRow rowdef = row_for(c.order_type);
        c.investigation_weeks =
            rowdef.investigation > 0 ? rowdef.investigation : 4;
    };
    // D: 0x4F5AE0: a crime in state 4..7 whose +0x2C is
    // null takes a random street detail while the F.B.I. holds any (+0xC4 > 0): rand(0x23C) %
    // count (the idx-th node of +0xB8). The link is read by nothing else; the draw is the point.
    // It runs per crime ahead of that crime's own dispatch (one loop), and again after the loop
    // with rand(0x23D) for any crime that is still null (the first pass leaves none).
    const auto link_street_detail = [&](CrimeEvent& c) {
        if (c.owner != 1 || c.investigator_index1 != 0 || fbi_.details.empty()) return;
        const int st = static_cast<int>(c.state);
        if (st < 4 || st > 7) return;
        const std::size_t idx = rng.below(static_cast<std::uint32_t>(fbi_.details.size()));
        c.investigator_index1 = fbi_.details[idx].id;
    };
    for (CrimeEvent& c : crimes_) {
        if (c.owner != 1) continue;
        link_street_detail(c);
        if (c.state == CrimeState::Pending && c.investigator_skill < 0 &&
            c.order_type < 44) {
            if (c.suspicion + static_cast<int>(fbi_.zeal) +
                    static_cast<int>(rng.below(32)) >
                255)
                open_investigation(c);
        } else if (c.state == CrimeState::Pending &&
                   c.investigator_skill < 0 && grid_) {
            // The kind >= 44 racket branch (0x4F5AE0).
            // The crime cell must be a building cell (vt+0x20 == 2) whose occupier (vt+0xA8 =
            // the stationed runner) is a tag-28 manager; then
            //   value + zeal + pressure[mgr+0x84 & 0x1F]
            //       > mgr+0xB5 Organisation + mgr+0xAF Business + 180.
            // (round 11): 0x4F5AE0 @0x4F5E57-@0x4F5E6D: the cell
            // 0x664D50(+0, +2) non-null, vt+0x20 == 2 (a building cell, per the capture), vt+0xA8
            // non-null, then the occupier's class (+10) 0x1C; no premises / ill_type is read.
            const Cell* cell = crime_building_cell_(grid_, c);
            if (!cell) continue;
            if (cell->runner_entity == 0 || cell->runner_entity > all.size())
                continue;
            const Entity& mgr = all[cell->runner_entity - 1];
            if (!mgr.alive || mgr.raw_tag != 28) continue;
            const int mg = mgr.gang;
            const int press =
                (mg >= 0 && mg < kMaxGangs) ? fbi_.pressure[static_cast<std::size_t>(mg)]
                                    : 0;
            if (c.suspicion + static_cast<int>(fbi_.zeal) + press >
                static_cast<int>(mgr.organisation) +
                    static_cast<int>(mgr.business) + 180)
                open_investigation(c);
        } else if (c.state == CrimeState::Solved && fbi_raid_dispatch_) {
            // 0x4F5AE0 @L205: `(+0x28 & 0x1F) == 4` -> 0x4F6ED0 with the crime
            // and nothing else (no kind, cell, premises or owner test), once per pass per crime, in
            // docket order, after this crime's own street-detail link above.
            fbi_raid_dispatch_(c, rng);
        }
        // (round 4): the recode's fold "a Solved / InCourt crime's suspects are
        // wanted" is retired. Retail flags the suspects at 0x723FC0 case 4 (the jury seating, above)
        // and every tag 26..31 occupant of the crime's cell at the state-4 raid (0x4F5AE0 L205 ->
        // 0x4F6ED0, World::run_police_raids / execute_police_raid).
    }

    for (CrimeEvent& c : crimes_) link_street_detail(c);   // the second pass, rand(0x23D)

    // 4. Street flagging 0x4F5AE0 (@0x4F6088-@0x4F61B4), ONE draw
    // rand(0x23E) % 4 picks the start slot; for k = 0..3 slot (start + k) % 4's command lists
    // its men (0x6D93B0: never the command, never the +0x27C pool); each listed man with
    // (+0xA0 & 0x1F) > 10 takes arrest-on-sight with no draw, any other takes ONE draw
    // rand(0x23F) % 64 - wanted or not - and `draw + 200 < (i16) +0x7C` sets wanted. Reduction
    // (named): only live men are listed (retail's dead stay on the lists until the gang weekly).
    // The men are walked in the snapshot's order (World::gang_snapshot_6d93b0:
    // the accountant, the lawyer, +0x13C, +0x15C, +0x1BC, the lieutenants' lists); a man the
    // recode lists but the snapshot lacks follows in store order.
    {
        const int start = static_cast<int>(rng.below(walk_slots_.n));
        std::vector<std::size_t> seq;
        std::vector<char> seen(all.size(), 0);
        for (int k = 0; k < walk_slots_.n; ++k) {
            const int g = (start + k) % walk_slots_.n;
            seq.clear();
            std::fill(seen.begin(), seen.end(), static_cast<char>(0));
            for (const std::uint32_t i : walk_order_[static_cast<std::size_t>(g)])
                if (i < all.size() && !seen[i]) {
                    seen[i] = 1;
                    seq.push_back(i);
                }
            for (std::size_t i = 0; i < all.size(); ++i)
                if (!seen[i]) seq.push_back(i);
            for (const std::size_t i : seq) {
                Entity& e = all[i];
                if (!e.alive || !on_gang_lists(e, g, all) ||
                    is_gang_command(e, static_cast<std::uint32_t>(i + 1), &commands_))
                    continue;
                if ((e.cop_kills & 0x1F) > 10) {   // the +0xA0 low-5 count
                    if (!e.arrest_on_sight) {
                        e.arrest_on_sight = true;
                        ++out.street_wanted;
                    }
                } else if (static_cast<int>(rng.below(64)) + 200 < e.suspicion && !e.wanted) {
                    e.wanted = true;
                    ++out.street_wanted;
                }
            }
        }
    }
}

// 0x484670 CourtCase_VerdictRoll — the exact inequality (04 §6.4):
//   caseStrength = daSkill + daHostility[g] + 2*(ceil(jurySum/n) + value)
//   defence      = retained attorney skill, else rng%40 + 80
//   guilty      <=> CASE_FOR * (defence/2 + 255 + rng%66)
//                 < CASE_AGAINST * caseStrength
// (lane LAW2): g is the first suspect's faction (+0x84 & 0x1F, @0x4846CE); jurySum
// sums each juror's 0x403468(g) = 0x5A2AB0 = person +0x18[g] (@0x4846EC-@0x48470A, the
// recode's Entity::attitude_hostility), and the D.A.'s hostility is the same getter on
// case +0x34 (@0x484759). 0x5A2AB0 returns 0 for a faction above 3, and the lawyer switch
// (gang+0x48C, @0x484777) then has no gang and draws hired counsel. The recode-only
// official_favor channel is no longer read.
int JusticeSystem::verdict_roll(CourtCase& cc, CrimeEvent& crime,
                                EntityStore& entities,
                                std::vector<GangDef>* gangs, IRng& rng) {
    auto& all = entities.all_mutable();
    if (crime.suspects.empty() || crime.state == CrimeState::Dropped) return 3;
    const std::uint32_t first1 = crime.suspects.front();
    if (first1 == 0 || first1 > all.size()) return 3;
    const int g = all[first1 - 1].gang;   // < 0 = no faction 0..3
    const auto hostility = [g](const Entity& p) {
        return (g >= 0 && g < kMaxGangs) ? static_cast<int>(p.attitude_hostility[static_cast<std::size_t>(g)])
                                  : 0;
    };

    if (crime.jurors.empty()) return 3;
    int jury_sum = 0;
    for (std::uint32_t j1 : crime.jurors) jury_sum += juror_hostility(j1, g);
    const int n = static_cast<int>(crime.jurors.size());
    const int jury_avg = (jury_sum + n - 1) / n;   // ceil

    if (crime.judge_index1 == 0 || crime.judge_index1 > all.size() ||
        !all[crime.judge_index1 - 1].alive) {
        // (Re)pick the least-loaded judge; none -> void.
        std::uint32_t best = 0;
        int best_load = 1 << 30;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& p = all[i];
            if (p.kind != EntityKind::Person || !p.alive || p.raw_tag != 21 || p.retired_judge)
                continue;
            const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
            int load = 0;
            for (const CrimeEvent& o : crimes_)
                if (o.state == CrimeState::InCourt && o.judge_index1 == idx1)
                    ++load;
            if (load < best_load) { best_load = load; best = idx1; }
        }
        crime.judge_index1 = best;
        if (best == 0) return 3;
    }
    // The roll's officer is the
    // case's PROSECUTING ATTORNEY (case+52, the tag-22 official) — retail
    // 0x484670 reads ITS +0x70 skill byte @0x48476E and ITS favor channel;
    // the old §6.4 transcription labelled that read "judge.skill". The
    // judge plays no part in the roll itself (his +0x70 block is the
    // per-gang caseload the assignment bumps). A missing attorney is
    // (re)picked at roll time (retail seeds the pick (jurySum+n-1)%n and
    // bumps the +0x74 caseload; the recode keeps its least-loaded re-pick
    // shape — the same observable class), void when the pool is empty.
    // (3): 0x484670: no D.A. -> 0x4017EE = 0x7252A0 (the D.A. list walk, least
    // caseload sum, stops at 0) and ++his +0x74 word for the crime's gang.
    if (crime.attorney_index1 == 0 || crime.attorney_index1 > all.size() ||
        !all[crime.attorney_index1 - 1].alive) {
        crime.attorney_index1 = pick_official(entities, 22, crime.gang);
        if (crime.attorney_index1 == 0) return 3;
    }
    const Entity& pros = all[crime.attorney_index1 - 1];
    // The authored/minted prosecutor skill (+0x70) rides Entity::stealth
    // for tag-22 officials (s22 authors 140..253; minted 128+rng%128;
    // the 128 field default = a neutral mid-skill for legacy-save
    // officials that predate the seeding).
    const int pros_skill = static_cast<int>(pros.stealth);
    const int case_strength =
        pros_skill + hostility(pros) + 2 * (jury_avg + crime.suspicion);

    // Defence (0x484670): the gang's retained lawyer
    // (gang+0x48C) defends with HIS +0x80 skill byte, Intelligence (lane LAW2:
    // `mov bl, [eax+80h]` @0x4847C5; Entity::intelligence, not the
    // old Entity::stealth proxy); only a gang without one draws hired counsel
    // rand%40 + 80 — the draw happens in that branch alone, before the rand%66.
    int defence = -1;
    if (gangs && g >= 0 && g < kMaxGangs && static_cast<std::size_t>(g) < gangs->size()) {
        const std::uint32_t att1 = (*gangs)[static_cast<std::size_t>(g)]
                                       .attorney_index1;
        if (att1 > 0 && att1 <= all.size() && all[att1 - 1].alive)
            defence = all[att1 - 1].intelligence;
    }
    if (defence < 0) defence = static_cast<int>(rng.below(40)) + 80;

    const int case_for = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCaseForMult, 1));
    const int case_against = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCaseAgainstMult, 1));
    const bool guilty =
        case_for * ((defence >> 1) + static_cast<int>(rng.below(66)) + 255) <
        case_against * case_strength;
    (void)cc;
    return guilty ? 2 : 1;
}

// 0x4849C0 CourtCase_Delete: the convicts named by the case are PERMANENTLY
// removed from the world (jailed-list members with the convicted marker, vt+8 at L169).
// Retail has no bail (nothing takes a convict off city+0x1A4 before this delete,
// 0x485030 / 0x4849C0 / the save loader / teardown are its only users): every live,
// convicted, non-command suspect goes.
void JusticeSystem::case_delete(CourtCase& cc, EntityStore& entities,
                                JusticeWeekly& out) {
    CrimeEvent* crime = find_by_serial(cc.crime_serial);
    if (!crime) return;
    auto& all = entities.all_mutable();
    // GL2 (0x4849C0 @0x484B9D-@0x484BA0 + 0x723A60): each visited suspect leaves the crime's array
    // by value (the tail slides down one) while the loop index keeps stepping, so every second
    // suspect is never visited: he stays on the jailed list, alive and convicted.
    // With the correction nobody is passed over.
    for (std::size_t idx = 0; idx < crime->suspects.size(); idx += fix_original_bugs_ ? 0 : 1) {
        const std::uint32_t s1 = crime->suspects[idx];
        if (s1 != 0 && s1 <= all.size()) {
            Entity& s = all[s1 - 1];
            // (lane LAW2): every jailed-list suspect goes (vt+8), held or at large; the
            // command was never put on the list (his latch only, 0x485030 LABEL_103).
            if (s.alive && s.convicted && !is_gang_command(s, s1, &commands_)) {
                if (!s.custody) out.removed_at_large.push_back(s1);
                s.alive = false;
                s.custody = false;
                s.convicted = false;
                s.wanted = false;
                s.arrested = false;
                ++out.removed;
            }
        }
        // 0x723A60: the first slot holding the value goes, the rest shift down.
        const auto at = std::find(crime->suspects.begin(), crime->suspects.end(), s1);
        if (at != crime->suspects.end()) crime->suspects.erase(at);
    }
}

// 0x484CF0 Police_WeeklyWantedRebuild + 0x485030 CourtCase_StateMachineStep:
// first step every case, then sync case records against both dockets.
void JusticeSystem::court_case_sync(EntityStore& entities,
                                    std::vector<GangDef>* gangs,
                                    JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();

    for (CourtCase& cc : court_cases_) {
        if (cc.state == 0xFF) continue;   // already closed this pass
        CrimeEvent* crime = find_by_serial(cc.crime_serial);
        if (!crime) {
            cc.state = 3;
            cc.verdict = 3;
            cc.timer = 1;
            continue;
        }
        // Abort guard (0x485030, @0x4850C8-@0x48513C; D): count through the
        // suspects until the first with +0x84 bit 0x80 set (`arrested`) and a life state other
        // than dead (0x10000000). Custody is no retail concept here - only the bit: an escorted
        // captive and a held-standing command count, a dead one does not.
        bool any_custody = false;
        for (std::uint32_t s1 : crime->suspects)
            if (s1 > 0 && s1 <= all.size() && all[s1 - 1].alive && all[s1 - 1].arrested)
                any_custody = true;
        if ((!any_custody || crime->state == CrimeState::Dropped) &&
            cc.state != 3) {
            JUS_TRACE("jus: case #%u voided (%s)", cc.crime_serial,
                      any_custody ? "crime dropped" : "nobody in custody");
            cc.state = 3;
            cc.verdict = 3;
            cc.timer = 1;
            crime->state = CrimeState::Concluded;
            continue;
        }
        switch (cc.state) {
            case 0: {   // interrogation (timer starts 4)
                bool all_arrested = true;
                for (std::uint32_t s1 : crime->suspects) {
                    if (s1 == 0 || s1 > all.size()) continue;
                    // 0x485030 (@0x48515B-@0x4851B0): every suspect has bit 0x80, with
                    // no life-state test (D): a dead suspect without it breaks the run.
                    if (!all[s1 - 1].arrested) all_arrested = false;
                }
                if (--cc.timer == 0 || all_arrested) {
                    JUS_TRACE("jus: case #%u to TRIAL (all arrested %d)",
                              cc.crime_serial, all_arrested ? 1 : 0);
                    cc.timer = 4;
                    cc.state = 1;   // to trial
                } else if (squeal_check(*crime, entities)) {
                    // "Crime solved, someone squealed" — adjourn 4 weeks
                    // (the arrest window for the newly wanted men).
                    cc.timer = 4;
                    cc.state = 2;
                    ++out.squealed;
                }
                break;
            }
            case 2:   // adjourned
                if (--cc.timer == 0) { cc.timer = 4; cc.state = 1; }
                break;
            case 1: {   // trial (4 weeks)
                if (--cc.timer) break;
                cc.timer = 1;
                cc.state = 3;
                crime->state = CrimeState::Concluded;
                cc.verdict = static_cast<std::uint8_t>(
                    verdict_roll(cc, *crime, entities, gangs, rng));
                JUS_TRACE("jus: case #%u VERDICT %s (value %d)",
                          cc.crime_serial,
                          cc.verdict == 2
                              ? "GUILTY"
                              : (cc.verdict == 1 ? "acquitted" : "void"),
                          crime->suspicion);
                // 0x485030 L177 asks for `verdict == 1` alone, so a trial that could not be held (3: no
                // juror, no judge or no D.A. left) ends as a conviction.
                if (cc.verdict == 1 || (fix_original_bugs_ && cc.verdict == 3)) {   // free + unwanted
                    for (const std::uint32_t s1 : crime->suspects)
                        if (!fix_original_bugs_ || !wanted_elsewhere(crimes_, *crime, s1))
                            free_suspect(entities, s1, gangs, out);
                    ++out.acquittals;
                } else {   // guilty, or void (3): GL1, 0x485030 L177 tests only `verdict == 1`
                    // (lane LAW2): 0x485030 case 1's guilty arm walks EVERY
                    // suspect: one with an employer (+0x74, @0x485286) goes through the
                    // informant test, loses 0x80, leaves his gang (0x40819D = 0x6D87A0,
                    // @0x485317) and joins the jailed list city+0x1A4; one without is
                    // skipped. No held (0x80) test anywhere in the loop: the crew at large
                    // is convicted with the man in the dock. LABEL_103 latches +0x4CD on
                    // any class-30 suspect (@0x48568F-@0x485694). The recode convicted only
                    // the held suspects.
                    const bool fin_biz = is_financial_kind(crime->order_type);
                    const int loyalty_add = static_cast<int>(data::constant_or(
                        constants_, data::GameConstants::kCourtLoyaltyAdd, 100));
                    const data::CrimeRow rowdef = row_for(crime->order_type);
                    for (std::uint32_t s1 : crime->suspects) {
                        if (s1 == 0 || s1 > all.size()) continue;
                        Entity& s = all[s1 - 1];
                        if (!s.alive) continue;
                        const int g = s.gang;
                        // The command object (class 30): his +0x74 has no writer (the ctors
                        // 0x6CAB20 / 0x6CBE10 leave it), so the arm skips him to LABEL_103's
                        // latch: the human command ends the game (GameOver_BossArrested
                        // 0x67C390 from 0x65FA00), an AI command's latch is the recode's
                        // `convicted` on him, which the succession reads (0x65FA00 L398).
                        if (is_gang_command(s, s1, &commands_)) {
                            const bool human_boss =
                                g >= 0 && gangs && static_cast<std::size_t>(g) < gangs->size() &&
                                (*gangs)[static_cast<std::size_t>(g)].human;
                            if (human_boss) {
                                // Sentence/10 picks prison vs chair (outcome flavor only —
                                // 04 §11.1).
                                out.human_boss_convicted = true;
                                if (g < kMaxGangs) out.human_bosses_convicted |= static_cast<std::uint8_t>(1u << g);
                                int weeks = rowdef.sentence / 10;
                                if (weeks < 1) weeks = 1;
                                if (weeks > 52) weeks = 52;
                                if (weeks > out.human_boss_sentence)
                                    out.human_boss_sentence = weeks;
                            } else {
                                s.convicted = true;
                            }
                            continue;
                        }
                        // The gate is the employer word (+0x74 == 0 -> LABEL_103,
                        // @0x485284-@0x48528B), not the gang code: a mobile-list unit
                        // (no_employer) keeps his gang code and is left untouched.
                        if (!has_employer(s, s1, &commands_)) continue;
                        // Low-loyalty convict turns informant: the FBI
                        // learns the racket (arms the op record).
                        // (0x485030): the bar is the case's
                        // PROSECUTING ATTORNEY's +0x70 skill (crime+0x34 —
                        // Entity::stealth on tag-22 officials, the byte the
                        // verdict roll reads), not the judge's id hash.
                        if (fin_biz && crime->attorney_index1 > 0 &&
                            crime->attorney_index1 <= all.size() && g < kMaxGangs) {
                            const int pros_skill =
                                all[crime->attorney_index1 - 1].stealth;
                            if (loyalty_add + s.loyalty < pros_skill &&
                                fbi_.ops[static_cast<std::size_t>(g)].value <
                                    crime->suspicion) {
                                fbi_.ops[static_cast<std::size_t>(g)] = {
                                    crime->order_type,
                                    static_cast<std::int32_t>(
                                        crime->suspicion)};
                                ++out.fbi_ops_armed;
                            }
                        }
                        // Gang_RemoveMemberForJail: 0x80 off, stripped from the gang,
                        // into the jailed list (`convicted`). A held man stays at the
                        // station; one at large stays where he is until 0x4849C0.
                        if (s.arrested || s.custody) s.custody = true;
                        s.arrested = false;
                        s.convicted = true;
                        if (defer_release_) {
                            // The World runs 0x6D87A0 (release_gang_member).
                            out.convicted_index1.push_back(s1);
                        } else {
                            // The release 0x6D87A0's costs
                            // every list person 2 loyalty when he is settled.
                            if (s.settled) gang_lists_loyalty_add(all, g, -2);
                            s.gang = -1;
                        }
                        ++out.convictions;
                    }
                }
                break;
            }
            case 3:   // verdict/closing (timer 1 = one week at verdict stage)
                // 0x485030
                // (@0x4856D5-@0x485710): with the timer still set it steps down
                // and the crime takes state 7 (+0x14 & ~0x18 | 7); only the pass
                // that finds it at 0 sets state 6 (& ~0x19 | 6) and deletes the
                // record (0x406B59 -> CourtCase_Delete 0x4849C0). A verdict's
                // timer 1 so ends two passes after the verdict, not one: the
                // recode decremented and deleted on the same pass.
                if (cc.timer > 0) {
                    --cc.timer;
                    crime->state = CrimeState::Concluded;
                } else {
                    crime->state = CrimeState::Deleting;
                    case_delete(cc, entities, out);
                    cc.state = 0xFF;   // unlinked below
                }
                break;
            default:
                break;
        }
    }
    court_cases_.erase(std::remove_if(court_cases_.begin(), court_cases_.end(),
                                      [](const CourtCase& cc) {
                                          return cc.state == 0xFF;
                                      }),
                       court_cases_.end());

    // Sync: crimes in court need a case record; dropped crimes close theirs.
    for (CrimeEvent& c : crimes_) {
        CourtCase* rec = nullptr;
        for (CourtCase& cc : court_cases_)
            if (cc.crime_serial == c.serial) { rec = &cc; break; }
        if (c.state == CrimeState::InCourt && !rec) {
            CourtCase cc;
            cc.state = 0;   // 4-week interrogation clock
            cc.timer = 4;
            cc.docket = (c.owner == 0) ? 1 : 0;
            cc.verdict = 0;
            cc.crime_serial = c.serial;
            court_cases_.push_back(cc);
        } else if (c.state == CrimeState::Dropped && rec && rec->state != 3) {
            rec->state = 3;
            rec->verdict = 3;
            rec->timer = 1;
            c.state = CrimeState::Concluded;
        }
    }
}

JusticeWeekly JusticeSystem::weekly_tick(EntityStore& entities,
                                         std::vector<GangDef>* gangs,
                                         IRng& rng) {
    JusticeWeekly out;
    out.filed = filed_since_tick_;
    out.witnessed = witnessed_since_tick_;
    filed_since_tick_ = 0;
    witnessed_since_tick_ = 0;
    // The original weekly order (02 §6 steps 25-26):
    //   PoliceForce_Weekly 0x56D5E0 -> FBI_Weekly 0x4F4340 (raid planner
    //   tail) -> Police_WeeklyWantedRebuild 0x484CF0 (court machine).
    //
    // Retail's order, which had changed to
    // docket-first while the cuff solved (mark_suspect_captured at the cuff released a
    // caught-in-the-act man, never wanted, one line before his solved crime reached court).
    // Since nothing solves at the cuff, and the order is retail's:
    //  - 0x56D5E0: the squads' weeklies (vt+0x50, @0x56D922-@0x56DB9B; the goal-33 solve), the
    //    prisoner walk over +0x70 (@0x56DC49-@0x56DEBC), then the crime loop (@0x56E249-
    //    @0x56E456). A man held but not wanted is released before his crime's case 4 marks
    //    the suspects wanted; that crime then waits inside +0x28 for a re-arrest.
    //  - 0x4F4340, after it: the details' weeklies (+0x70 / +0x90 vt+0x50, @0x4F4618 /
    //    @0x4F468E), the custody walk over +0xB0 (@0x4F4710-@0x4F493C), the crime loop
    //    (@0x4F4A06-@0x4F4B77), then the planner 0x4F5AE0 (@0x4F4C44).
    police_investigation_weekly(entities, out, rng); // 0x56D5E0 squads (0x7425E0)
    prisoner_pass(entities, gangs, out);             // 0x56D5E0 prisoner walk
    docket_pass(entities, gangs, /*owner=*/0, out, rng);   // 0x56D5E0 crime loop
    if (fbi_detail_delivery_) fbi_detail_delivery_();   // 0x580360's captive delivery (the World's half)
    fbi_investigation_weekly(entities, out, rng);    // 0x4F4340 details (0x580360)
    fbi_pool_weekly(rng);                            // 0x4F4340 @0x4F464F the pool (0x5D1EC0)
    fbi_custody_walk(entities, gangs, out);          // 0x4F4340 custody walk
    docket_pass(entities, gangs, /*owner=*/1, out, rng);   // 0x4F4340 crime loop
    fbi_weekly_plan(entities, gangs, out, rng);      // 0x4F5AE0
    court_case_sync(entities, gangs, out, rng);      // §6 (0x484CF0/0x485030)
    // End-of-pass pipeline snapshot for the always-on digest line.
    for (const CrimeEvent& c : crimes_) {
        switch (c.state) {
            case CrimeState::Pending: ++out.dk_pending; break;
            case CrimeState::Investigating: ++out.dk_investigating; break;
            case CrimeState::Solved: ++out.dk_solved; break;
            case CrimeState::InCourt: ++out.dk_in_court; break;
            default: break;
        }
    }
    out.cases_open = static_cast<int>(court_cases_.size());
    for (const Entity& e : entities.all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.custody) ++out.in_custody;
        if (e.raw_tag == 21 && !e.retired_judge) ++out.judges;
        if (e.raw_tag == 22) ++out.attorneys;
    }
    return out;
}

// (3): 0x723FC0 (judges, list city+0xE4) / (D.A.s, city+0x104):
// best := 0, least := 9999; for each official in list order, a strictly smaller sum of his four
// caseload dwords takes him; the walk stops once the least is 0 (`while (v72 && v71)`); then
// `++(+0x70 / +0x74 + 4 * crime +0x40)`. The lists are the store's officials of the tag in order
// (seeded, then the weekly top-ups appended). A +0x40 of 15 (no suspect gang) indexes past the
// four words into another field of the record (+0xAC / +0xB0): that write has no recode
// counterpart and is not modelled.
std::uint32_t JusticeSystem::pick_official(EntityStore& entities, std::uint8_t tag, int gang) {
    auto& all = entities.all_mutable();
    std::uint32_t best = 0;
    std::int64_t least = 9999;
    for (std::size_t i = 0; i < all.size() && least != 0; ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || p.raw_tag != tag || p.retired_judge) continue;
        std::int64_t sum = 0;
        for (std::uint32_t w : all_gangs(p.caseload)) sum += static_cast<std::int32_t>(w);
        if (sum < least) {
            least = sum;
            best = static_cast<std::uint32_t>(i) + 1;
        }
    }
    if (best != 0 && gang >= 0 && gang < kMaxGangs) ++all[best - 1].caseload[static_cast<std::size_t>(gang)];
    return best;
}

}  // namespace goc::core
