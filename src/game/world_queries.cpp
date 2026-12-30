#include "game/world_queries.h"
#include "core/orders/order_display.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/economy/economy.h"
#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/police/witness.h"   // vt+0x64 value_score_person
#include "core/sim/business_rows.h"
#include "data/scenario/econ_state.h"
#include "core/sim/command_tabs.h"
#include "core/sim/person_identity.h"
#include "game/spr_font.h"
#include "present/views/gang_text.h"

namespace goc::game {

// ---- the human gang + the book roster ------------------------------------

int human_gang_idx(const core::World& w) {
    return w.local_gang();   // The one seam every page and view reads
}

std::size_t human_gang_slot(const core::World& w) {
    const int h = human_gang_idx(w);
    return h < 0 ? 0 : static_cast<std::size_t>(h);
}

const core::GangDef* local_gang_def(const core::World& w) {
    const int g = w.local_gang();
    return g < 0 ? nullptr : &w.gangs()[static_cast<std::size_t>(g)];
}

int gang_colour_row(const core::World& w, int g) {
    if (g < 0 || static_cast<std::size_t>(g) >= w.gangs().size()) return g & (kMaxGangs - 1);
    return w.gangs()[static_cast<std::size_t>(g)].colour_index & (kMaxGangs - 1);
}

present::poi::GangRows gang_rows(const core::World& w) {
    present::poi::GangRows rows = present::poi::kIdentityRows;
    for (int g = 0; g < kMaxGangs; ++g)
        rows[static_cast<std::size_t>(g)] = static_cast<std::uint8_t>(gang_colour_row(w, g));
    return rows;
}

// ---- the HoF scorer's inputs ----------------------------------

HofLiveMetrics hof_live_metrics(const core::World& w, std::size_t g) {
    HofLiveMetrics m;
    m.blocks = w.grid() ? w.grid()->claimed_blocks(static_cast<int>(g)) : 0;
    for (const core::Entity& e : w.entities().all())
        if (e.kind == core::EntityKind::Person && e.alive &&
            e.gang == static_cast<int>(g))
            ++m.members;
    m.wealth = w.gang_wealth_rating(g);
    m.base_blocks = w.hof_base_blocks(g);
    m.base_members = w.hof_base_members(g);
    m.base_wealth = w.hof_base_wealth(g);
    m.crime = w.hof_crime_composite(g);
    m.kills = w.hof_kills(g);
    return m;
}

std::uint32_t command_person_id(const core::World& w, std::size_t g) {
    const std::uint32_t b1 = w.designated_boss_index1(g);
    const auto& all = w.entities().all();
    return b1 > 0 && b1 <= all.size() ? all[b1 - 1].id : 0;
}

void hof_fill_leader(HofRecord& nr, const core::World& w, std::size_t g,
                     const core::CityGenParams::LeaderIdentity& otherwise) {
    core::CityGenParams::LeaderIdentity id;
    std::string first, nick, last;
    if (w.command_identity(g, first, nick, last, id.female, id.ethnic, id.face)) {
        id.first = first;
        id.nick = nick;
        id.last = last;
    } else {
        id = otherwise;
    }
    nr.first = id.first;
    nr.last = id.last;
    nr.nick = id.nick;
    nr.gender = static_cast<std::uint8_t>(0x80 | (id.female ? 1 : 0));   // bit 7: a live entry
    nr.ethnic = static_cast<std::uint8_t>(id.ethnic & 0xF);
    nr.face_bits = id.face | 0x8000u;
    nr.occupation = 30;   // gang leader
    nr.is_default = false;
}

std::vector<std::size_t> gang_roster(const core::World& w, std::size_t cap) {
    // U13: the roster 0x5FF5E0 walks the gang's +0xFC list
    // alone: GangCommand_Load 0x4474A0 puts the first 0x284 list there (the second on
    // +0x11C, the 0x160 owners on +0x1BC, the hoods on +0x13C / +0x15C), and the
    // promotion 0x67DC90 (@0x67DD7B) and the listed hire 0x680E40 (@0x681020) add to it
    // (the AI's builder 0x6D7080 adds to +0x11C). The boss (the 0x844 command itself)
    // and the unassigned hoods (the HOODS page's pool) are no tabs. The
    // predicate moved to core (core/sim/command_tabs.h), where the tab readers
    // 0x682980 / 0x680980 read it too.
    return core::command_tabs(w, human_gang_idx(w), cap);
}

// ---- text helpers ----------------------------------------------------------

std::vector<std::string> wrap_text(const SprFont* font,
                                   const std::string& text, int width) {
    std::vector<std::string> out;
    std::string line;
    std::size_t i = 0;
    const auto measure = [&](const std::string& t) {
        return font ? font->text_width(t, 1)
                    : static_cast<int>(t.size()) * 7;
    };
    while (i < text.size()) {
        std::size_t j = text.find(' ', i);
        if (j == std::string::npos) j = text.size();
        const std::string word = text.substr(i, j - i);
        const std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && measure(cand) > width) {
            out.push_back(line);
            line = word;
        } else {
            line = cand;
        }
        i = j + 1;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string verb_caption(const ui::BookVerb& v,
                         const std::vector<std::string>& tooltips) {
    if (v.caption < tooltips.size() && !tooltips[v.caption].empty())
        return tooltips[v.caption];
    return v.name;
}

std::string leader_initial_name(const std::string& first,
                                const std::string& last) {
    if (first.empty()) return last;
    return std::string(1, first[0]) + ". " + last;
}

// ---- person identity --------------------------------------------------------
// The person DISPLAY identity for every book/roster surface.
// Retail model (0x5FF5E0 roster refresh + 0x601760 personnel rows +
// 0x6B4BC0 manager line + 0x481000): a person carries first,
// last AND nickname; the questions and the legend print `"Nick" Surname`, the order cards
// `Forename Surname`, a message's sender `Forename "Nick" Surname` (core::person_signature).
//
// AUTHORED-CAST GUARD: the recode's one authored person identity is
// the gang display slot (scenario char[20]@+700 / boss first+last /
// the New Game leader name — scenario_load parse_gangs). The gang's
// DESIGNATED boss therefore shows that name, never a generated roll
// (Scene1's cast and the player's own leader stay authored); every
// other member shows the Names.dat identity the telegrams use.
// Successions are AI-only (run_weekly_succession skips me.human), so
// the designated arm can never freeze a renamed human header.

const data::NamesDat* WorldQueries::names() const { return names_ && w_.names() ? w_.names() : names_; }

const data::EconomicsTable* WorldQueries::econ() const {
    return econ_ && w_.economics_table() ? w_.economics_table() : econ_;
}

// T1: retail's getters over the person's own identity bytes (vt+0x70 / +0x74 /
// 0x461AF0, core::person_name_parts); the id-keyed pick only for a person without them.
std::string WorldQueries::person_name(const core::Entity& e) const {
    if (!names()) return {};
    return core::person_full_name(names(), e);
}

bool WorldQueries::person_triple(const core::Entity& e, std::string& first, std::string& nick,
                                 std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names(), e, n) || n.first.empty()) return false;
    first = n.first;
    nick = n.nick;
    sur = n.sur;
    return true;
}

bool WorldQueries::person_ident(const core::Entity& e, std::string& first,
                                std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names(), e, n) || n.first.empty()) return false;
    first = n.first;
    sur = n.sur;
    return true;
}

// The citygen fallback names gangs "Surname's Team" (CLI --new-game boots
// pass no player name); the person surface strips the team suffix — the
// surname IS the rolled boss identity — so the header stays a person name
// in every mode.
std::string WorldQueries::designated_boss_name(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return {};
    const core::Entity& e = all[ent_idx];
    if (e.raw_tag != 31 || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= w_.gangs().size())
        return {};
    if (w_.designated_boss_index1(static_cast<std::size_t>(e.gang)) !=
        static_cast<std::uint32_t>(ent_idx) + 1)
        return {};
    std::string n = w_.gangs()[static_cast<std::size_t>(e.gang)].name;
    for (const char* suf : {"'s Team", "' Team"}) {
        const std::size_t sl = std::strlen(suf);
        if (n.size() > sl && n.compare(n.size() - sl, sl, suf) == 0) {
            n.resize(n.size() - sl);
            break;
        }
    }
    return n;
}

// `"Nick" Surname`: the sack and kill questions (0x5E7530, 0x5E84B0, 0x5E8D70, 0x5E5E70), the man on an open card
// (0x5B6900) and the legend's lieutenants (0x7006F0) print vt+0x12C, the nickname, in the quotes, then vt+0x74.
std::string WorldQueries::person_nick_sur(std::size_t ent_idx) const {
    // No gang-name arm for the designated boss: his command strings are on his
    // entity (World::refill_authored_command_names), so person_name_parts reads them.
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return {};
    std::string f, n, s;
    if (!person_triple(all[ent_idx], f, n, s)) return {};
    std::string out = n.empty() ? f : "\"" + n + "\"";
    if (!s.empty()) out += " " + s;
    return out;
}

// `Forename Surname`: the person an order is about (0x5B8920) and the one it was for (0x6C8710), "%s %s".
std::string WorldQueries::person_line(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    std::string f, s;
    if (ent_idx >= all.size() || !person_ident(all[ent_idx], f, s)) return {};
    return s.empty() ? f : f + " " + s;
}

// Confirm-string name slots: retail prints `"nick" surname` (the 0x7A5290
// sack string); the recode's person identity is the Names.dat roll in its
// standard quoted form. Empty pools fall back to the roster label.
std::string WorldQueries::member_label(
    std::size_t ent_idx, const std::vector<std::size_t>& roster) const {
    std::string n = person_nick_sur(ent_idx);
    if (!n.empty()) return n;
    const core::Entity& e = w_.entities().all()[ent_idx];
    int pos = 0;
    for (std::size_t i = 0; i < roster.size(); ++i)
        if (roster[i] == ent_idx) pos = static_cast<int>(i) + 1;
    return std::string((e.raw_tag == 28 && e.type_index == 31) ? "Lieutenant " : "Hood ") +
           std::to_string(pos);
}

// ---- places ------------------------------------------------------------------
// The name of the place on a cell, "" for plain ground. The order cards (0x5B7AD0 L132), the order sheet (0x6C8710
// L258), the lists of fronts and what a prisoner told (0x4AF170) print vt+248 as it is, known or not: only the name
// labels (0x708EA0, 0x754570) and the business window's title (0x6B3C90) say "Unknown", see rooftop_chip_text.
std::string WorldQueries::cell_place_name(int fc, int fr) const {
    if (!econ() || !w_.grid() || fc < 0 || fr < 0) return {};
    const auto ci = make_cell_info(*w_.grid(), *econ(), fc, fr, w_.economy());
    return ci ? ci->kind_name : std::string();
}

// 0x5268E0 (vt+0xF8 for every cell class; a part forwards to its master, 0x6B7AF0): the
// Economics record name by the cell's GetType (cell+7). The record index is the econ
// manager's group start (city[625..630] = the recode's group_starts[2, 4, 3, 5, 6, 7])
// plus the class's own sub-kind: 1 the Empty Land record, 2 the illegal record name of the
// premises' type (city+2604 + 132 * cell[0x54]; the record "15" a premises-less type 2
// reads is the illegal profit table's row count, 27 on stock, read as a C string), 3 the
// kind byte (cell[68]), 6 the warehouse, 7 charity + its sub-kind, 8 municipal + its civic
// kind (+0x44), 9 the interactive-residential start, 10 the limit record. Anything else is
// "Unknown". An index off the table (retail reads past it) reads "Unknown".
std::string WorldQueries::cell_get_name(const core::Cell& m) const {
    const core::Economy* eco = w_.economy();
    if (!econ() || !eco) return "Unknown";
    const auto& gs = eco->state().group_starts;
    const auto rec = [&](long k) -> std::string {
        return k >= 0 && static_cast<std::size_t>(k) < econ()->size()
                   ? (*econ())[static_cast<std::size_t>(k)].name
                   : std::string("Unknown");
    };
    switch (m.kind_code) {
        case 1: return rec(gs[2]);
        case 2:
            if (m.premises && m.premises->ill_type <= 14)
                return illegal_name(m.premises->ill_type);
            return std::string(1, '');
        case 3: return rec(m.biz_kind);
        case 6: return rec(gs[4]);
        case 7: return rec(gs[5] + (w_.grid() ? w_.grid()->charity_subkind(m.fine_col, m.fine_row) : 0));
        case 8: return rec(gs[6] + m.civic_kind);
        case 9: return rec(gs[7]);
        case 10: return rec(gs[3]);
        default: return "Unknown";
    }
}

// 0x754570: the chip text by GetType of the cell under the pointer.
std::string WorldQueries::rooftop_chip_text(const core::Cell& m) const {
    const int human = viewer();
    switch (m.kind_code) {
        case 1:   // a block-centre Lot the gang does not know reads "Unknown"
            if (m.fine_col % 5 == 2 && m.fine_row % 5 == 2 && !m.known_to(human))
                return "Unknown";
            return cell_get_name(m);
        case 2: return m.known_to(human) ? cell_get_name(m) : "Unknown";
        case 3: case 6: case 7: case 8: case 9: case 10: return cell_get_name(m);
        case 12: return "Alley";
        default: return "Unknown";
    }
}

std::string WorldQueries::place_label(int fc, int fr) const {
    std::string nm = cell_place_name(fc, fr);
    if (!nm.empty()) return nm;
    return w_.location_text(fc, fr);
}

std::string WorldQueries::buy_card_label(int fc, int fr) const {
    // 0x5B7AD0 149-153: the Buy card names a type-1 Lot
    // independently of the general Clipboard and map names.
    const auto* grid = w_.grid();
    const auto* cell = grid && fc >= 0 && fr >= 0
                           ? grid->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr))
                           : nullptr;
    return cell && cell->type == 1 ? "Free site" : place_label(fc, fr);
}

// The retail job-card cost row (Property_QuoteOrderPrice 0x5271C0 by
// branch: type-3 business / type-6 warehouse / type-7 charity). The
// confirm stamps this on Order.money; the settle debits exactly it.
std::int32_t WorldQueries::buy_quote_at(int fc, int fr) const {
    if (!w_.grid() || !w_.economy()) return 0;
    const core::Cell* bc = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                         static_cast<std::uint32_t>(fr));
    if (bc && (bc->master_col != 0xFFFF || bc->master_row != 0xFFFF))
        bc = w_.grid()->at(bc->master_col, bc->master_row);
    if (!bc) return 0;
    std::int32_t q = 0;
    switch (core::buy_stage_class(*w_.grid(), fc, fr)) {
        case core::BuyTarget::Kitchen:
            q = w_.economy()->quote_order_money(7, 0, bc->land_value);
            break;
        case core::BuyTarget::Warehouse:
            q = w_.economy()->quote_order_money(6, 0, bc->land_value);
            break;
        case core::BuyTarget::Business:
        case core::BuyTarget::ClosedShell:
            // (lane ORD7): 0x5271C0's type-3 arm has no kind-128 test (Engineers).
            if (bc->type == 3 || bc->biz_kind != 0x80)
                q = w_.economy()->quote_order_money(3, bc->biz_kind,
                                                    bc->land_value);
            break;
        case core::BuyTarget::Lot:
            // U12 item 4: a Lot on the Buy card (the +0xFC mask holds Lots):
            // the settle's own Lot price, vt+0xE0 on a Lot = 0x527530, 6 *
            // ELC[band] / 5 (OrderSystem::settle_buy).
            q = w_.economy()->quote_empty_land(bc->land_value);
            break;
        default:
            break;
    }
    return q > 0 ? q : 0;
}

// U9.4: retail reads the cell at the picked person's home tile
// (+62 / +63) and 0x55EC80 takes its block's land value (block +104); the
// recode's Donate target is the cell itself (the KnownBuilding stage), whose
// land_value is that block byte.
std::int32_t WorldQueries::donate_quote_at(int fc, int fr) const {
    if (!w_.grid()) return 0;
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
    return c ? core::Economy::quote_corner_lot(c->land_value) : 0;
}

std::int32_t WorldQueries::bribe_quote_for(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    const int g = viewer();
    if (ent_idx >= all.size() || g < 0) return 0;
    const int q = core::value_score_person(all[ent_idx], static_cast<std::uint32_t>(ent_idx) + 1,
                                           g, &w_.justice(), w_.constants(), &all);
    return q > 0 ? q : 0;
}

std::int32_t WorldQueries::bribe_quote_for_place(std::uint8_t place, std::uint8_t org, int fc,
                                                 int fr) const {
    const int g = viewer();
    if (g < 0 || g > 3) return 0;
    if (place == core::Order::kTargetKeeper) {
        const core::CityGrid* grid = w_.grid();
        if (!grid || fc < 0 || fr < 0) return 0;
        const core::Cell* c = grid->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
        if (c && c->master_col != 0xFFFF && c->master_row != 0xFFFF)
            c = grid->at(c->master_col, c->master_row);
        if (!c) return 0;
        const int q = core::value_score_keeper(*c, g, w_.constants());
        return q > 0 ? q : 0;
    }
    if (place == core::Order::kTargetOrg) {
        const auto& orgs = w_.newspaper_orgs();
        if (org >= orgs.size()) return 0;
        const auto G = static_cast<std::size_t>(g);
        const int res = ((static_cast<int>(orgs[org].hostility[G]) -
                          static_cast<int>(orgs[org].fear[G]) + 256) >> 1) & 0xFF;
        return data::constant_or(w_.constants(), 116, 2000) +
               data::constant_or(w_.constants(), 117, 2000) * res / 255;
    }
    return 0;
}

// ---- orders --------------------------------------------------------------------
// ONE builder, 0x68E120 (thunk 0x408558), tab included on order lines. The
// watch band (0x4AB250) drops the leading 0x09; the Tagged Characters rows keep it.
//  - Dead: (+0x24 & 0x38000000) == 0x10000000, life state 2 only (a burning man is not "Dead").
//  - Class 0x1A..0x1F (0x712D30) with +0x84 bit 0x80: "I've been arrested!" (recode: arrested / custody;
//    the projection itself is the).
//  - A class-29 hood with +0xBC (head_index1) set reads that man's order (@0x68E1FA-@0x68E20B).
//  - No order (+0x54): "No current orders."; flags & 0x8000: "\tWaiting for hoods".
//  - Verb by kind (default "Waiting": kinds 5, 0xD, 0x20 and anything above 0x29 included). Suffix
//    arms: person (3, 0x11, 0x13, 0x18, 0x1A, 0x1D, 0x29: " F.Surname"; a null target: none), cell (1, 2, 6, 8, 0x15, 0x19, 0x1B, 0x1C: vt+248 when the
//    cell's type is 1..10), Go to (else "road"), Recruiting, Set up (0x68E6D0). Kidnapping and every
//    other kind: bare verb. Nothing counts the queued orders.
std::string WorldQueries::order_status_text(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return "No current orders.";
    const core::Entity& p0 = all[ent_idx];
    if (!p0.alive && !p0.burning) return "Dead";
    if (p0.raw_tag >= 0x1A && p0.raw_tag <= 0x1F && (p0.arrested || p0.custody))
        return "I've been arrested!";
    std::size_t who = ent_idx;
    if (p0.raw_tag == 29 && p0.head_index1 > 0 && p0.head_index1 <= all.size())
        who = p0.head_index1 - 1;
    const core::OrderQueue* q = w_.orders().queue(who);
    if (q == nullptr || !q->has_current()) return "No current orders.";
    const core::Order& o = *q->current();
    if (o.kind == core::OrderKind::GoTo && w_.orders().stop12_hold_of(who)) return "\tBeing held";
    if ((o.flags & core::kOrderHandedBack) != 0) return "\tWaiting for hoods";   // retail's 0x8000
    if (core::team_trip(o))
        return (o.flags & core::kOrderMeetWalk) != 0 ? "\tJoining team" : "\tWaiting for team";
    if (o.kind == core::OrderKind::GoTo && (o.flags & core::kOrderAutoIssued) != 0)
        return p0.flee_walk ? "\tFleeing" : "\tMoving";
    const auto k = static_cast<std::uint8_t>(o.kind);
    const char* verb = "Waiting";
    enum class Sfx { None, Person, Cell, GoTo, SetUp, Recruit } sfx = Sfx::None;
    switch (k) {
        case 0x00:
            if (o.dest_col != 0xFFFF) {
                verb = "Go to";
                sfx = Sfx::GoTo;
            }
            break;
        case 0x01: verb = "Guard"; sfx = Sfx::Cell; break;
        case 0x02: verb = "Run"; sfx = Sfx::Cell; break;
        case 0x03: verb = "Kill"; sfx = Sfx::Person; break;
        case 0x06: verb = "Buying"; sfx = Sfx::Cell; break;
        case 0x07: verb = "Collect protection"; break;
        case 0x08: verb = "Donate to"; sfx = Sfx::Cell; break;
        case 0x09: verb = "Set up"; sfx = Sfx::SetUp; break;
        case 0x0C: verb = "Exploring"; break;
        case 0x0E: verb = "Patrolling"; break;
        case 0x0F: verb = "Recruiting"; sfx = Sfx::Recruit; break;
        case 0x10: verb = "Returning to base"; break;
        case 0x11: verb = "Bribing"; sfx = Sfx::Person; break;
        case 0x12: verb = "Extorting"; break;
        case 0x13: verb = "Intimidating"; sfx = Sfx::Person; break;
        case 0x14: verb = "Kidnapping"; break;
        case 0x15: verb = "Raiding"; sfx = Sfx::Cell; break;
        case 0x17: verb = "Ambushing"; break;
        case 0x18: verb = "Assaulting"; sfx = Sfx::Person; break;
        case 0x19: verb = "Bombing"; sfx = Sfx::Cell; break;
        case 0x1A: verb = "Killing"; sfx = Sfx::Person; break;
        case 0x1B: verb = "Smashing up"; sfx = Sfx::Cell; break;
        case 0x1C: verb = "Torching"; sfx = Sfx::Cell; break;
        case 0x1D: verb = "Tailing"; sfx = Sfx::Person; break;
        case 0x1E: verb = "Waiting"; break;
        case 0x1F: verb = "Exporting goods"; break;
        case 0x24: verb = "Auditing"; break;
        case 0x25: verb = "Evading tax"; break;
        case 0x26: verb = "Employing police"; break;
        case 0x27: verb = "Going straight"; break;
        case 0x28: verb = "Running for office"; break;
        case 0x29: verb = "Bribing"; sfx = Sfx::Person; break;
        default: break;
    }
    std::string line = std::string("\t") + verb;
    const auto cell_typed = [&]() {
        if (!w_.grid() || o.dest_col == 0xFFFF) return false;
        const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(o.dest_col),
                                            static_cast<std::uint32_t>(o.dest_row));
        return c && c->type >= 1 && c->type <= 10;
    };
    switch (sfx) {
        case Sfx::Person:
            // 0x68E120: a null target ptr -> the bare verb; else "\t%s %s".
            if (o.target_index1 > 0 && o.target_index1 - 1 < all.size()) {
                core::PersonName n;
                line += " ";
                if (core::person_name_parts(names(), all[o.target_index1 - 1], n) &&
                    !n.first.empty())
                    line += std::string(1, n.first[0]) + "." + n.sur;
            }
            break;
        case Sfx::Cell:
            if (cell_typed()) line += " " + cell_vt248_name(o.dest_col, o.dest_row);
            break;
        case Sfx::GoTo:
            line += " " + (cell_typed() ? cell_vt248_name(o.dest_col, o.dest_row)
                                        : std::string("road"));
            break;
        case Sfx::SetUp:
            line += " " + setup_type_name(o.setup_mode, o.bkind);
            break;
        case Sfx::Recruit:
            // A: 0x68E120, the record's +32 byte (order +0x24): 26 an
            // accountant, 27 a lawyer, 29 a hood, any other value the bare verb.
            if (o.recruit_class == 26) line += " an accountant";
            else if (o.recruit_class == 27) line += " a lawyer";
            else if (o.recruit_class == 29) line += " a hood";
            break;
        case Sfx::None:
            break;
    }
    return line;
}

// The watch band: the same line without its leading tab (0x4AB250).
std::string WorldQueries::order_band_text(std::size_t ent_idx) const {
    std::string s = order_status_text(ent_idx);
    if (!s.empty() && s[0] == '\t') s.erase(0, 1);
    return s;
}

// vt+248 = 0x5268E0 (every cell vtable's +0xF8): the static Economics name by the cell's
// type (vt+32), NOT gated by knownness (0x68E120 calls neither vt+0x90 nor the gate):
// 1 startGrp2, 2 the illegal row (+0x54), 3 the business kind, 6 startGrp4, 7 startGrp5 + the
// charity sub-kind, 8 startGrp6 + the civic kind, 9 startGrp7, 10 startGrp3; 4, 5, other
// "Unknown".
std::string WorldQueries::cell_vt248_name(std::uint16_t col, std::uint16_t row) const {
    if (!w_.grid() || !econ()) return "Unknown";
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(col),
                                        static_cast<std::uint32_t>(row));
    if (!c) return "Unknown";
    const core::Cell* m = game::resolve_master(*w_.grid(), *c);
    if (!m) m = c;
    const data::EconState* es = w_.econ_state();
    const auto rec = [&](long long i) -> std::string {
        return i >= 0 && i < static_cast<long long>(econ()->size())
                   ? (*econ())[static_cast<std::size_t>(i)].name
                   : std::string();
    };
    const auto gs = [&](int g) -> long long { return es ? es->group_starts[static_cast<std::size_t>(g)] : -1; };
    switch (c->type) {
        case 1: return rec(gs(2));
        case 2: return m->premises ? core::illegal_row_name(m->premises->ill_type) : "";
        case 3: return rec(m->biz_kind);
        case 6: return rec(gs(4));
        case 7: {
            const int sub = w_.grid()->charity_subkind(m->fine_col, m->fine_row);
            return rec(gs(5) + (sub > 0 ? sub : 0));
        }
        case 8: return rec(gs(6) + m->civic_kind);
        case 9: return rec(gs(7));
        case 10: return rec(gs(3));
        default: return "Unknown";
    }
}

// 0x68E6D0(mode = order +0x48, kind = order +0x49): the Set up type's name.
std::string WorldQueries::setup_type_name(int mode, int kind) const {
    if (mode == 2) return core::illegal_row_name(kind);
    if (!econ()) return {};
    const data::EconState* es = w_.econ_state();
    const auto rec = [&](long long i) -> std::string {
        return i >= 0 && i < static_cast<long long>(econ()->size())
                   ? (*econ())[static_cast<std::size_t>(i)].name
                   : std::string();
    };
    const auto gs = [&](int g) -> long long { return es ? es->group_starts[static_cast<std::size_t>(g)] : -1; };
    switch (mode) {
        case 3: return rec(kind);
        case 6: return rec(gs(4) + kind);
        case 7: return rec(gs(5) + kind);
        case 8: return rec(gs(6) + kind);
        case 10: return rec(gs(3) + kind);
        default: return {};
    }
}

// Popup action plumbing: orders go to the clipboard's selected roster unit
// when valid, else the first free field unit (tags 28/29; the command is on no book list).
std::size_t WorldQueries::popup_unit(const std::vector<std::size_t>& roster,
                                     int roster_sel) const {
    const int human = viewer();
    if (human < 0) return SIZE_MAX;
    const auto& all = w_.entities().all();
    if (!roster.empty()) {
        const std::size_t sel_i = roster[static_cast<std::size_t>(
            std::clamp(roster_sel, 0, static_cast<int>(roster.size()) - 1))];
        if (sel_i < all.size() && all[sel_i].alive &&
            all[sel_i].gang == human && all[sel_i].raw_tag != 31 && !all[sel_i].arrested &&
            !all[sel_i].custody)
            return sel_i;
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        const core::Entity& e = all[i];
        if (e.kind == core::EntityKind::Person && e.alive &&
            e.gang == human &&
            (e.raw_tag == 28 || e.raw_tag == 29) &&   // Never the command (raw 31)
            !e.arrested && !e.custody)
            return i;
    }
    return SIZE_MAX;
}

// The dragged/selected person is only actionable while he is a live member
// of the human gang (retail verbs re-validate the payload person against
// the page's live list at drop time).
bool WorldQueries::live_member(std::size_t ent_idx) const {
    const int hgi = viewer();
    if (hgi < 0) return false;
    const auto& all = w_.entities().all();
    return ent_idx < all.size() && all[ent_idx].alive &&
           all[ent_idx].gang == hgi &&
           all[ent_idx].kind == core::EntityKind::Person;
}

// ---- the business popup ---------------------------------------------------------
// The strip/action set is live when the selected cell is a business the
// player can act on. Resolves the MASTER cell (multi-tile shops).
const core::Cell* WorldQueries::biz_cell(int fc, int fr) const {
    if (!w_.grid()) return nullptr;
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
    if (!c) return nullptr;
    return game::resolve_master(*w_.grid(), *c);
}

// ownership/knownness split (Round-3 §1 — the v0.13.49
// correction to WSS §8.7): OURS = the cell is OCCUPIED by the player's gang
// (vt+0x5C = Cell_IsOccupiedByPlayerGang 0x61FB40: racket marker / runner /
// premises occupier of the player gang) and picks the full action strip
// (style 7 + mode 1); KNOWN = the player's per-cell knownness bit (vt+0x90
// = Cell_IsKnownToGang, cell+0x28 nibble) and gates the INFORMATION
// surfaces — title, body intel lines, owner header, chip name (0x6B3C90 /
// 0x6B1840 / 0x754570).
bool WorldQueries::biz_ours(const core::Cell* cc) const {
    const int human = viewer();
    if (!cc || human < 0) return false;
    return cc->racket_gang == human || biz_run(cc);
}

bool WorldQueries::biz_run(const core::Cell* cc) const {
    const int human = viewer();
    if (!cc || human < 0) return false;
    if (cc->runner_gang == human) return true;
    if (cc->premises && cc->premises->owner_gang == human) return true;
    if (cc->runner_entity != 0) {
        const auto& all = w_.entities().all();
        const std::size_t idx =
            static_cast<std::size_t>(cc->runner_entity - 1);
        if (idx < all.size() && all[idx].gang == human) return true;
    }
    return false;
}

// The populate's +0x150 || +0x154 intel predicate (12 body sites).
bool WorldQueries::biz_known(const core::Cell* cc) const {
    if (!cc) return false;
    if (cc->known_to(viewer())) return true;
    return biz_ours(cc);
}

// The cell's occupier-manager when he is OURS to pay (1: the
// panel target = cell vt+0xA8, the tag-28 runner person; the wage page only
// operates on a business the player's own hood runs).
std::size_t WorldQueries::biz_manager(int fc, int fr) const {
    const core::Cell* cc = biz_cell(fc, fr);
    const int human = viewer();
    if (!cc || human < 0 || cc->runner_entity == 0) return SIZE_MAX;
    const std::size_t idx = static_cast<std::size_t>(cc->runner_entity - 1);
    const auto& all = w_.entities().all();
    if (idx >= all.size()) return SIZE_MAX;
    const core::Entity& e = all[idx];
    if (e.kind != core::EntityKind::Person || !e.alive || e.gang != human)
        return SIZE_MAX;
    return idx;
}

BizActionGates WorldQueries::biz_action_gates(int fc, int fr) const {
    BizActionGates ga;
    const core::Cell* cc = biz_cell(fc, fr);
    const int human = viewer();
    if (!cc || human < 0) return ga;
    // Retail refuses a disposal without text.
    const auto rs = w_.disposal_gate(cc->fine_col, cc->fine_row, human, false);
    const auto rl = w_.disposal_gate(cc->fine_col, cc->fine_row, human, true);
    ga.shut_ok = rs == core::World::DisposalRefusal::Ok;
    ga.sell_ok = rl == core::World::DisposalRefusal::Ok;
    // B116: 0x6B10A0's states for the first two: greyed under works, in an empty place, once a Shut Down or a sale
    // is booked, and in our own headquarters, where the manager's three are greyed as well.
    const bool headquarters = cc->type == 2 && rs == core::World::DisposalRefusal::OwnHeadquarters;
    if (core::works_state_of(*cc) != 0) ga.repair = cc->works_funded ? 1 : 0;
    else if (!cc->vacant && cc->pending_disposal() == 0 && !headquarters) ga.trade = (cc->order_flags & 0x100) != 0 ? 1 : 0;
    if (headquarters) return ga;
    ga.manager = biz_manager(fc, fr);
    // 0x6B10A0 @0x6B180B: sack, Return to Base and pay are grey while the week runs (0x62ECF0: 1 from the end of a week
    // to the next Begin).
    ga.pay_ok = ga.sack_ok = ga.manager != SIZE_MAX && w_.planning();
    if (ga.sack_ok && w_.entities().all()[ga.manager].raw_tag == 31) {
        ga.sack_ok = false;   // the card-sack boss guard
        ga.sack_deny = "";    // Refused without text
    }
    return ga;
}

// Body text rows in the original §1.9 order: control
// line (gang-coloured), protection line, empty/bankrupt enders,
// Profit:/Loss: (loss red, palette 176), Value:, Security: (skipped for
// type 9). Non-businesses show their one-liner, wrapped.
// 0x6B10A0's snapshot. Types 3 / 5 / 9: +0x158 = 0x46F1F0 (the kind's CC / NP percent),
// +0x16C = 1; type 2: +0x158 = 0x4FB880 (illegal_pr of the premises' type) and +0x16C = 1
// unless the Office (10); every other type leaves +0x16C = 0. +0x1A4 = works state, +0x1D4 =
// (works == 4), +0x1B4 = (order flags & 0x40) == 0 (@0x6B1382-@0x6B1393).
BizSnap WorldQueries::biz_populate(const core::Cell* cell) const {
    BizSnap s;
    if (!cell) return s;
    s.valid = true;
    s.col = cell->fine_col;
    s.row = cell->fine_row;
    s.works = static_cast<std::uint8_t>(core::works_state_of(*cell));   // B132
    s.setting_up = s.works == 4;
    s.trading = (cell->order_flags & 0x40) == 0;
    if (cell->type == 3 || cell->type == 5 || cell->type == 9) {
        if (const core::Economy* eco = w_.economy()) {
            s.market_row = true;
            s.market_ratio = eco->demand_ratio(cell->biz_kind);
        }
    } else if (cell->type == 2 && cell->premises && cell->premises->ill_type <= 14 &&
               cell->premises->ill_type != 10) {
        if (const goc::data::EconState* es = w_.econ_state()) {
            s.market_row = true;
            s.market_ratio = es->illegal_pr(cell->premises->ill_type);
        }
    }
    return s;
}

// 0x6B3DE0 f.65-115: re-populate when the works state differs from the +0x1A4 byte, or the
// business reopens-to-closed (vt+0x88 & 0x40 while +0x1B4). A closed business that reopens keeps
// "Closed"; the Market band does not follow a week's CC / NP change. TODO: the +0x1CC
// pending flag's setter is not traced.
bool WorldQueries::biz_snap_stale(const BizSnap& s, const core::Cell* cell) const {
    if (!cell) return s.valid;
    if (!s.valid || s.col != cell->fine_col || s.row != cell->fine_row) return true;
    if (core::works_state_of(*cell) != s.works) return true;
    return s.trading && (cell->order_flags & 0x40) != 0;
}

// 0x6B1840, the text beside and under the picture. ours = +0x150 = vt+0x5C 0x61FB40 (one of ours runs the place), known
// = +0x154 = vt+0x90; +0x148 is who runs it (vt+0xA8: the runner, else the gang's command), +0x178 = vt+0xDC the vacant
// bit, +0x174 = vt+0xB8 the +0x34 weeks. B116 / B120: a page per kind of place, in the original's order:
//   shop, office building, lot (3 / 9, 5, 1): not known: empty, bankrupt or how it looks (+0x15C, not a lot).
//     Known: enders, control line, Profit, Value, Security, [Status, Market], who pays whom, crates.
//     Ours: pay, control line, enders, Profit, Value, Security (not type 9), [Status, Market], [Cost, Time], crates.
//   illegal place (2 / 4): not known: "This business is empty." Known: enders, control line, Profit, Value, Security,
//     [Status, Market], crates. Ours: pay (not in an Office), control line, enders, Float or Profit, Value, Security,
//     [Status, Market, Produced, Dispatched], [Cost, Time], crates.
//   warehouse (6): known: enders, control line, Profit, "Just another warehouse boss.", crates. Ours: pay, enders,
//     control line, Profit, [Cost, Time], crates.
//   charity (7): enders, then control line and Profit for a kitchen, one line for a church or an orphanage; ours with
//     the pay before and [Cost, Time] after.
// The rows' values stand five tabs on (0x6A3380). BizPopupWindow wraps the sentences.
std::vector<BizLine> WorldQueries::biz_body_lines(const CellInfo& info,
                                                  const core::Cell* cell,
                                                  const SprFont* font,
                                                  int wrap_width,
                                                  const BizSnap* snap) const {
    using assets::Rgba;
    std::vector<BizLine> out;
    const Rgba ink{10, 10, 10, 255};
    const Rgba red{158, 23, 29, 255};   // palette 176
    const Rgba pal21{49, 24, 0, 255};   // palette 21 (game.pal)
    const int type = cell ? cell->type : 0;
    const bool shop = info.is_business || type == 1;
    const bool illegal = type == 2 || type == 4;
    const auto one_liner = [&] {
        for (const std::string& l : wrap_text(font, info.type_text, wrap_width)) out.push_back({l, ink});
    };
    // A church is a public building. Its priest is a separate record,
    // so the commercial vacancy/closure flags do not describe it.
    if (type == 7 && w_.grid() && w_.grid()->charity_subkind(cell->fine_col, cell->fine_row) == 1) {
        one_liner();
        return out;
    }
    if (!shop && !illegal && type != 6 && type != 7) {   // no page
        if (!info.type_text.empty()) one_liner();
        return out;
    }
    if (!biz_known(cell)) {
        if (cell && (illegal || cell->vacant)) {   // +0x178, +0x19C (0x6B10A0)
            out.push_back({"This business is empty.", ink});
        } else if (shop) {
            static const char* kAppear[4] = {"poor", "reasonable", "good", "excellent"};
            if (cell && cell->closed_weeks != 0)
                out.push_back({"This business is bankrupt.", ink});
            else if (type != 1)   // +0x16C
                out.push_back({std::string("Business appears to be ") +
                                   kAppear[cell ? std::clamp(cell->biz_trend / 4, 0, 3) : 1] + ".",
                               ink});
        } else if (type == 7 && cell->closed_weeks != 0) {
            out.push_back({"Business appears to be bankrupt.", ink});
        } else {
            one_liner();
        }
        return out;
    }
    const core::CellPremises* const pr = illegal && cell->premises ? &*cell->premises : nullptr;
    if (illegal && !pr) {
        if (!info.type_text.empty()) one_liner();
        return out;
    }
    const bool ours = biz_run(cell);
    const int human = viewer();
    const auto& all = w_.entities().all();
    const auto& gangs = w_.gangs();
    const auto person = [&](std::uint32_t index1) {
        return index1 > 0 && index1 <= all.size() && all[index1 - 1].kind == core::EntityKind::Person &&
                       all[index1 - 1].alive
                   ? &all[index1 - 1]
                   : nullptr;
    };
    const auto gangster = [](const core::Entity* e) { return e && e->raw_tag >= 26 && e->raw_tag <= 31; };   // 0x712D30
    const auto surname = [&](const core::Entity& e) {   // vt+0x74
        std::string first, nick, last;
        (void)person_triple(e, first, nick, last);
        return last;
    };
    const core::Entity* const runner = person(cell->runner_entity);
    const int run_gang = runner ? (gangster(runner) ? runner->gang : -1) : pr ? pr->owner_gang : cell->runner_gang;
    const bool run_by_gang = run_gang >= 0 && static_cast<std::size_t>(run_gang) < gangs.size();

    const auto pay_line = [&] {   // +0x170: not the command itself
        if (!gangster(runner) || (human >= 0 && w_.designated_boss_index1(static_cast<std::size_t>(human)) == cell->runner_entity))
            return;
        BizLine l{"You're paying " + surname(*runner) + " ", ink};
        l.runs = {{"$" + std::to_string(runner->paid_wage()),
                   runner->paid_wage() + 20 < runner->wage_demand ? red : pal21},   // 0x603030
                  {" a week.", ink}};
        out.push_back(std::move(l));
    };
    const auto control_line = [&] {   // 0x6B4D60
        if (!run_by_gang) return;
        if (run_gang == human)
            out.push_back({"You are in control of this place.", ink});
        else
            out.push_back({gangs[static_cast<std::size_t>(run_gang)].name + " is in control of this place.",
                           present::gang_text_colour_row(gang_colour_row(w_, run_gang))});
        out.push_back({"", ink});   // "\n\n"
    };
    const auto enders = [&] {
        if (cell->vacant)
            out.push_back({"Business appears to be empty.", ink});
        else if (cell->closed_weeks != 0)
            out.push_back({"Business appears to be bankrupt.", ink});
        return cell->vacant || cell->closed_weeks != 0;
    };
    const core::Economy* const eco = w_.economy();
    const auto profit_row = [&] {   // +0x164 = vt+0x108
        long long p = info.profit;
        if (pr) p = pr->last_profit;                                                        // 0x6EE4E0
        else if (type == 1) p = eco ? -eco->held_cell_cost(cell->land_value) : 0;           // 0x529480
        else if (type == 6) p = eco ? -eco->warehouse_running_cost(cell->land_value) : 0;   // 0x52D6F0
        else if (type == 7)                                                                 // 0x55F540
            p = eco ? -eco->charity_weekly_cost(0, cell->land_value, run_gang, core::works_state_of(*cell) != 0) : 0;
        if (p > 0) out.push_back({"Profit:", ink, game::format_money(p)});
        else if (p < 0) out.push_back({"Loss:", red, game::format_money(-p)});
        else out.push_back({"Profit:", ink, "Broke even"});
    };
    const BizSnap fresh = snap ? BizSnap{} : biz_populate(cell);
    const BizSnap& sn = snap ? *snap : fresh;
    const auto value_rows = [&](bool security, bool produce) {
        // +0x168 = vt+0xE0: 0x626CA0 for a shop, 0x527530 for an illegal place and a lot.
        const long long value = pr ? (eco ? eco->quote_empty_land(cell->land_value) : 0)
                                   : w_.cell_quote_value(cell->fine_col, cell->fine_row);
        out.push_back({"Value:", ink, game::format_money(value)});
        if (security) {   // +0x160 = vt+0xE4 0x524720; its text ends in "\n\n"
            out.push_back({"Security:", ink,
                           game::security_label(w_.cell_security_524720(cell->fine_col, cell->fine_row))});
            out.push_back({"", ink});
        }
        if (!sn.valid || !sn.market_row) return;   // These read the populate's snapshot, not the live cell
        out.push_back({"Status:", ink, sn.setting_up ? "Setting up" : sn.trading ? "Trading" : "Closed"});
        out.push_back({"Market:", ink,
                       core::Economy::market_band_name(core::Economy::market_band(sn.market_ratio))});
        if (!produce || (pr->ill_type != 8 && pr->ill_type != 2)) return;
        out.push_back({"Produced:", ink, std::to_string((pr->produced + 99) / 100)});
        out.push_back({"Dispatched:", ink,
                       std::to_string(pr->ill_type == 8 ? (pr->dispatched + 99) / 100 : pr->dispatched / 100)});
    };
    const auto works_rows = [&] {   // vt+0xC8: Cost (the pool) and Time (+0x35)
        if (core::works_state_of(*cell) == 0) return;
        out.push_back({"Cost:", ink, game::format_money(static_cast<long long>(pr ? pr->pool : cell->works_pool))});
        out.push_back({"Time:", ink, std::to_string(pr ? pr->count : cell->works_weeks) + " weeks"});
    };
    // 0x6B4F20: the shop pays somebody for protection (+0x1AC = vt+0xB0). Red while it owes the player.
    const auto protection_line = [&] {
        const int g = cell->racket_gang;
        if (type == 1 || g < 0 || static_cast<std::size_t>(g) >= gangs.size()) return;
        if (g != human && run_by_gang && run_gang == g) return;
        std::string who;
        if (run_by_gang) {
            const core::Entity* e = runner ? runner : person(w_.designated_boss_index1(static_cast<std::size_t>(run_gang)));
            if (e) who = surname(*e);
        } else if (const auto keeper = w_.keeper_person(*cell)) {
            who = surname(*keeper);
        }
        if (who.empty()) return;
        const std::string pays = "$" + std::to_string(static_cast<std::int16_t>(cell->biz_prot_demand)) + " a week";
        out.push_back({"", ink});
        if (g != human)
            out.push_back({who + " is paying " + gangs[static_cast<std::size_t>(g)].name + " " + pays + ".",
                           present::gang_text_colour_row(gang_colour_row(w_, g))});
        else if (cell->biz_backlog != 0)
            out.push_back({who + " is paying you " + pays + " and owes you $" + std::to_string(cell->biz_backlog) + ".", red});
        else
            out.push_back({who + " is paying you " + pays + ".", ink});
    };
    // 0x6B51C0: what is stored here and what still fits in, a picture and a column each for liquor, stolen goods and
    // counterfeit money. The pictures stand over four blank rows.
    const auto crate_rows = [&] {
        const auto* econ = w_.econ_state();
        if (!econ) return;
        const core::CratePanel p = core::crate_panel(*cell, *econ);
        BizLine icons{"", ink}, crates{"Crates:", ink}, space{"Space: ", ink}, value{"Value: ", ink};
        for (std::size_t k = 0; k < p.size(); ++k) {
            if (p[k].shown) icons.icons |= static_cast<std::uint8_t>(1u << k);
            crates.cols.push_back(p[k].shown ? std::to_string(p[k].crates) : std::string());
            space.cols.push_back(p[k].shown ? std::to_string(p[k].room) : std::string());
            value.cols.push_back(p[k].shown ? game::format_money(p[k].value) : std::string());
        }
        if (icons.icons == 0) return;
        out.push_back(std::move(icons));
        for (int k = 0; k < 3; ++k) out.push_back({"", ink});
        out.push_back(std::move(crates));
        out.push_back(std::move(space));
        out.push_back(std::move(value));
    };

    if (type == 6 || type == 7) {
        if (ours) pay_line();
        if (enders()) return out;
        const int sub = type == 7 && w_.grid() ? w_.grid()->charity_subkind(cell->fine_col, cell->fine_row) : 0;
        if (sub != 0) {
            one_liner();
        } else {
            control_line();
            profit_row();
        }
        if (ours) works_rows();
        else if (type == 6) out.push_back({"Just another warehouse boss.", ink});
        if (type == 6) crate_rows();
        return out;
    }
    if (ours) {
        if (!pr || pr->ill_type != 10) pay_line();
        control_line();
        if (enders()) return out;
        if (pr && pr->ill_type == 10)   // the Office: the gang's money
            out.push_back({"Float:", ink,
                           game::format_money(human >= 0 && static_cast<std::size_t>(human) < gangs.size()
                                                  ? static_cast<long long>(gangs[static_cast<std::size_t>(human)].cash)
                                                  : 0)});
        else
            profit_row();
        value_rows(type != 9, pr != nullptr);
        works_rows();
    } else {
        if (enders()) return out;
        control_line();
        profit_row();
        value_rows(true, false);
        if (!pr) protection_line();
    }
    crate_rows();
    return out;
}

}  // namespace goc::game
