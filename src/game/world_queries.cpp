#include "game/world_queries.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/economy/economy.h"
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
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

std::size_t human_gang_slot(const core::World& w) {
    const int h = human_gang_idx(w);
    return h < 0 ? 0 : static_cast<std::size_t>(h);
}

int gang_colour_row(const core::World& w, int g) {
    if (g < 0 || static_cast<std::size_t>(g) >= w.gangs().size()) return g & 3;
    return w.gangs()[static_cast<std::size_t>(g)].colour_index & 3;
}

present::poi::GangRows gang_rows(const core::World& w) {
    present::poi::GangRows rows = present::poi::kIdentityRows;
    for (int g = 0; g < 4; ++g)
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
// last AND nickname; compact surfaces print the NICKNAME FORM
// (`Nick' Surname on book rows, `Rank "Nick" Surname` on telegram/
// manager lines). The recode's identity is the two-part Names.dat
// roll (person_name) — the forename doubles as the nickname, the
// established sack-confirm/telegram convention (world.cpp
// telegram_from) — and the double-quote wrapping is standardized
// (retail's book rows used backquotes, its sprintf surfaces quotes).
//
// AUTHORED-CAST GUARD: the recode's one authored person identity is
// the gang display slot (scenario char[20]@+700 / boss first+last /
// the New Game leader name — scenario_load parse_gangs). The gang's
// DESIGNATED boss therefore shows that name, never a generated roll
// (Scene1's cast and the player's own leader stay authored); every
// other member shows the Names.dat identity the telegrams use.
// Successions are AI-only (run_weekly_succession skips me.human), so
// the designated arm can never freeze a renamed human header.

// T1: retail's getters over the person's own identity bytes (vt+0x70 / +0x74 /
// 0x461AF0, core::person_name_parts); the id-keyed pick only for a person without them.
std::string WorldQueries::person_name(const core::Entity& e) const {
    if (!names_) return {};
    return core::person_full_name(names_, e);
}

bool WorldQueries::person_triple(const core::Entity& e, std::string& first, std::string& nick,
                                 std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names_, e, n) || n.first.empty()) return false;
    first = n.first;
    nick = n.nick;
    sur = n.sur;
    return true;
}

bool WorldQueries::person_ident(const core::Entity& e, std::string& nick,
                                std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names_, e, n) || n.first.empty()) return false;
    nick = n.first;   // the forename doubles as the nickname here (whole cell, T1)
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

// The card/confirm identity slot (retail sack string 0x7A5290
// `sack "%s" %s?`).
std::string WorldQueries::person_nick_sur(std::size_t ent_idx) const {
    // No gang-name arm for the designated boss: his command strings are on his
    // entity (World::refill_authored_command_names), so person_ident reads them.
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return {};
    std::string n, s;
    if (!person_ident(all[ent_idx], n, s)) return {};
    std::string out = "\"" + n + "\"";
    if (!s.empty()) out += " " + s;
    return out;
}

// The same rank ladder World::telegram_from prints (the header/tooltip
// surface).
std::string WorldQueries::person_rank_name(std::size_t ent_idx) const {
    const std::string ns = person_nick_sur(ent_idx);
    if (ns.empty()) return {};
    const core::Entity& e = w_.entities().all()[ent_idx];
    const char* rank = e.raw_tag == 31   ? "Boss"
                       : (e.raw_tag == 28 && e.type_index == 31) ? "Lieutenant"   // B: a class-28 head is a gangster
                       : e.raw_tag == 26 ? "Accountant"
                       : e.raw_tag == 27 ? "Lawyer"
                                         : "Gangster";
    return std::string(rank) + " " + ns;
}

// Confirm-string name slots: retail prints `"nick" surname` (the 0x7A5290
// sack string); the recode's person identity is the Names.dat roll in its
// standard quoted form. Empty pools fall back to the roster label.
std::string WorldQueries::member_label(
    std::size_t ent_idx, const std::vector<std::size_t>& roster) const {
    const std::string n = person_nick_sur(ent_idx);
    if (!n.empty()) return n;
    const core::Entity& e = w_.entities().all()[ent_idx];
    int pos = 0;
    for (std::size_t i = 0; i < roster.size(); ++i)
        if (roster[i] == ent_idx) pos = static_cast<int>(i) + 1;
    return std::string((e.raw_tag == 28 && e.type_index == 31) ? "Lieutenant " : "Hood ") +
           std::to_string(pos);
}

// ---- places ------------------------------------------------------------------
// Knownness-gated display name for a cell target (the vtbl+248 name behind
// the vt+0x90 gate — the same rule order_status_text applies inline).
// Shared by the plan rolodex rows + job-card target readouts (§3.10: the rolodex
// shows "details of any target").
std::string WorldQueries::cell_place_name(int fc, int fr) const {
    if (!econ_ || !w_.grid() || fc < 0 || fr < 0) return {};
    std::string nm;
    if (auto ci = make_cell_info(*w_.grid(), *econ_, fc, fr, w_.economy()))
        nm = ci->kind_name;
    if (nm.empty()) return {};
    const core::Cell* kc = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                         static_cast<std::uint32_t>(fr));
    if (kc) kc = game::resolve_master(*w_.grid(), *kc);
    const int human = human_gang_idx(w_);
    if (kc && (kc->is_business() || kc->type == 2 || kc->type == 4) &&
        !kc->known_to(human) &&
        !(human >= 0 &&
          (kc->racket_gang == human || kc->runner_gang == human ||
           (kc->premises && kc->premises->owner_gang == human))))
        nm = "Unknown";
    return nm;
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
    if (!econ_ || !eco) return "Unknown";
    const auto& gs = eco->state().group_starts;
    const auto rec = [&](long k) -> std::string {
        return k >= 0 && static_cast<std::size_t>(k) < econ_->size()
                   ? (*econ_)[static_cast<std::size_t>(k)].name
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
    const int human = human_gang_idx(w_);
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
    const int g = human_gang_idx(w_);
    if (ent_idx >= all.size() || g < 0) return 0;
    const int q = core::value_score_person(all[ent_idx], static_cast<std::uint32_t>(ent_idx) + 1,
                                           g, &w_.justice(), w_.constants(), &all);
    return q > 0 ? q : 0;
}

std::int32_t WorldQueries::bribe_quote_for_place(std::uint8_t place, std::uint8_t org, int fc,
                                                 int fr) const {
    const int g = human_gang_idx(w_);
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
    if ((o.flags & 0x8000u) != 0) return "\tWaiting for hoods";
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
                if (core::person_name_parts(names_, all[o.target_index1 - 1], n) &&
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
    if (!w_.grid() || !econ_) return "Unknown";
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(col),
                                        static_cast<std::uint32_t>(row));
    if (!c) return "Unknown";
    const core::Cell* m = game::resolve_master(*w_.grid(), *c);
    if (!m) m = c;
    const data::EconState* es = w_.econ_state();
    const auto rec = [&](long long i) -> std::string {
        return i >= 0 && i < static_cast<long long>(econ_->size())
                   ? (*econ_)[static_cast<std::size_t>(i)].name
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
    if (!econ_) return {};
    const data::EconState* es = w_.econ_state();
    const auto rec = [&](long long i) -> std::string {
        return i >= 0 && i < static_cast<long long>(econ_->size())
                   ? (*econ_)[static_cast<std::size_t>(i)].name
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
    const int human = human_gang_idx(w_);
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
    const int hgi = human_gang_idx(w_);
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
    const int human = human_gang_idx(w_);
    if (!cc || human < 0) return false;
    if (cc->racket_gang == human || cc->runner_gang == human) return true;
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
    if (cc->known_to(human_gang_idx(w_))) return true;
    return biz_ours(cc);
}

// The cell's occupier-manager when he is OURS to pay (1: the
// panel target = cell vt+0xA8, the tag-28 runner person; the wage page only
// operates on a business the player's own hood runs).
std::size_t WorldQueries::biz_manager(int fc, int fr) const {
    const core::Cell* cc = biz_cell(fc, fr);
    const int human = human_gang_idx(w_);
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
    const int human = human_gang_idx(w_);
    if (!cc || human < 0) return ga;
    // Retail refuses a disposal without text.
    const auto rs = w_.disposal_gate(cc->fine_col, cc->fine_row, human, false);
    const auto rl = w_.disposal_gate(cc->fine_col, cc->fine_row, human, true);
    ga.shut_ok = rs == core::World::DisposalRefusal::Ok;
    ga.sell_ok = rl == core::World::DisposalRefusal::Ok;
    ga.manager = biz_manager(fc, fr);
    ga.sack_ok = ga.manager != SIZE_MAX;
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
    s.works = cell->works_state;
    s.setting_up = cell->works_state == 4;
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
    if (cell->works_state != s.works) return true;
    return s.trading && (cell->order_flags & 0x40) != 0;
}

std::vector<BizLine> WorldQueries::biz_body_lines(const CellInfo& info,
                                                  const core::Cell* cell,
                                                  const SprFont* font,
                                                  int wrap_width,
                                                  const BizSnap* snap) const {
    using assets::Rgba;
    std::vector<BizLine> out;
    const Rgba ink{10, 10, 10, 255};
    const Rgba red{158, 23, 29, 255};   // palette 176 (loss/alert red)
    if (info.is_business && !biz_known(cell)) {
        // Neither ours nor known -> the popup body is only the
        // EXTERIOR card (0x6B1840's else arm, disasm 006B1CFD-006B1DFC):
        // empty/bankrupt enders, else the appearance tier off the trend
        // byte (+0x15C appearance in the populate — the recode's biz_trend
        // 0..15). No control/protection/profit/value/security.
        // 0x6B1840 @0x6B1D27-@0x6B1D3B prints "empty" off +0x178 = vt+0xDC, the
        // cell's vacant flag (+0x28 bit 4; 0x6B10A0 L123), not off the business kind.
        if (cell && cell->vacant) {
            out.push_back({"This business is empty.", ink});
        } else if (info.bankrupt) {
            out.push_back({"This business is bankrupt.", ink});
        } else {
            static const char* kAppear[4] = {"poor", "reasonable", "good",
                                             "excellent"};
            const int tier = cell ? std::clamp(cell->biz_trend / 4, 0, 3) : 1;
            out.push_back({std::string("Business appears to be ") +
                               kAppear[tier] + ".",
                           ink});
        }
        return out;
    }
    // 0x6B1840 @0x6B1DFD-@0x6B1E63: for any type, (type 2 || type 4 || +0x19C) with
    // the cell neither ours (+0x150) nor known (+0x154) reads "This business is empty." and
    // returns. +0x19C = 1 when the cell is vacant and not known (0x6B10A0), set
    // for every type but 8, 10 and 12 (the populate switch skips them). This replaces the
    // recode's "Just looks like a warehouse boss." for an unknown type 2 / 4 and runs before
    // the type 6 / 7 lines. The portrait suppression (+0x170 = 0) is the popup layer's.
    if (cell && cell->type != 8 && cell->type != 10 && cell->type != 12 &&
        cell->type != 13 && !biz_known(cell) &&
        (cell->type == 2 || cell->type == 4 || cell->vacant)) {
        out.push_back({"This business is empty.", ink});
        return out;
    }
    if (cell && (cell->type == 2 || cell->type == 4) && cell->premises)
        return premises_body_lines(info, cell, snap);
    if (info.is_business) {
        // GAPBOOK: 0x6B1840's known business pages (types 3 / 5 / 9 / 1).
        // Known, not ours (@0x6B1CE0..): the enders "Business appears to be empty." (+0x178 =
        // vt+0xDC, the vacant bit) / "...bankrupt." (+0x174 = vt+0xB8, the +0x34 byte), the control
        // line 0x6B4D60, Profit / Loss, Value, Security (not type 9), [Status, Market]. Ours
        //"You're paying <rank name> $<wage> a week." (+0x170, a class 0x1A..0x1F
        // controller that is not the command), the control line, the enders, the same rows, then
        // Cost (0x628D10 = +0x60) / Time (+0x35, "%i weeks") while the works state (vt+0xC8) is set.
        // The recode's "Protection: %s a week (level %d)" row is gone: 0x6B1840 has no such string.
        const int human = human_gang_idx(w_);
        const Rgba pal21{49, 24, 0, 255};   // palette 21 (game.pal)
        const bool ours = biz_ours(cell);
        const auto& all = w_.entities().all();
        const core::Entity* ctrl = nullptr;
        if (cell && cell->runner_entity > 0 && cell->runner_entity <= all.size()) {
            const core::Entity& e = all[cell->runner_entity - 1];
            if (e.kind == core::EntityKind::Person && e.alive) ctrl = &e;
        }
        const auto control_line = [&] {
            int g = -1;
            if (ctrl) {
                if (ctrl->raw_tag >= 0x1A && ctrl->raw_tag <= 0x1F) g = ctrl->gang;
            } else if (cell) {
                g = cell->runner_gang;   // the command itself (class 0x1E)
            }
            if (g < 0 || static_cast<std::size_t>(g) >= w_.gangs().size()) return;
            if (g == human)
                out.push_back({"You are in control of this place.", ink});
            else
                out.push_back({w_.gangs()[static_cast<std::size_t>(g)].name +
                                   " is in control of this place.",
                               present::gang_text_colour_row(gang_colour_row(w_, g))});   // T22 text LUT
            out.push_back({"", ink});   // 0x6B4D60's "\n\n"
        };
        const auto enders = [&]() -> bool {
            if (cell && cell->vacant) {
                out.push_back({"Business appears to be empty.", ink});
                return true;
            }
            if (cell && cell->closed_weeks != 0) {
                out.push_back({"Business appears to be bankrupt.", ink});
                return true;
            }
            return false;
        };
        if (ours && ctrl && ctrl->raw_tag >= 0x1A && ctrl->raw_tag <= 0x1F) {
            const std::size_t ci = static_cast<std::size_t>(ctrl - all.data());
            BizLine l{"You're paying " + person_rank_name(ci) + " ", ink};
            l.runs = {{std::string("$") + std::to_string(ctrl->paid_wage()),
                       ctrl->paid_wage() + 20 < ctrl->wage_demand ? red : pal21},
                      {" a week.", ink}};
            out.push_back(std::move(l));
        }
        if (!ours && enders()) return out;
        control_line();
        if (ours && enders()) return out;
        {
            // The rows are retail's "Profit:\x01 x5 %s\n" strings (0x7BC078..): the
            // value sits in the five-tab column like Status / Market.
            if (info.profit > 0)
                out.push_back({"Profit:", ink, game::format_money(info.profit)});
            else if (info.profit < 0)
                out.push_back({"Loss:", red, game::format_money(-info.profit)});
            else
                out.push_back({"Profit:", ink, "Broke even"});
            // (lane ORD7): "Value:" prints panel +0x168 = vt+0xE0 = 0x626CA0
            // (0x6B10A0; @0x6B251C / @0x6B2D17) over the live cell.
            const long long quote =
                cell ? w_.cell_quote_value(cell->fine_col, cell->fine_row) : info.value;
            out.push_back({"Value:", ink, game::format_money(quote)});
            if (info.type != 9) {
                // Panel +0x160 = the cell's vt+0xE4 0x524720 (0x6B10A0 @0x6B12CC).
                out.push_back({"Security:", ink,
                               cell ? game::security_label(w_.cell_security_524720(
                                          cell->fine_col, cell->fine_row))
                                    : info.security_text});
                // 0x6B1840 f.1155: the Security text carries an extra "\n": one blank row.
                out.push_back({"", ink});
            }
            // (0x6B1840 @0x6B2289-@0x6B2330): when the populate set +0x16C, "Status:"
            // (Setting up / Trading / Closed off the +0x1D4 / +0x1B4 snapshot) and the banded
            // "Market:". These rows read the populate snapshot, not the live cell.
            const BizSnap fresh = snap ? BizSnap{} : biz_populate(cell);
            const BizSnap& sn = snap ? *snap : fresh;
            if (sn.valid && sn.market_row) {
                out.push_back({"Status:",
                               ink,
                               sn.setting_up ? "Setting up" : sn.trading ? "Trading" : "Closed"});
                out.push_back(
                    {"Market:", ink,
                     core::Economy::market_band_name(core::Economy::market_band(sn.market_ratio))});
            }
            if (ours && cell && cell->works_state != 0) {   // vt+0xC8: Cost (+0x60) / Time (+0x35)
                out.push_back({"Cost:", ink, game::format_money(static_cast<long long>(cell->works_pool))});
                out.push_back({"Time:", ink, std::to_string(cell->works_weeks) + " weeks"});
            }
        }
    } else if (!info.type_text.empty()) {
        for (const std::string& l : wrap_text(font, info.type_text, wrap_width))
            out.push_back({l, ink});
    }
    return out;
}

// GAPBOOK: 0x6B1840's type 2 / 4 pages (an illegal premises or an HQ;
// the populate 0x6B10A0 over the premises vtable 0x781600). +0x150 ours = vt+0x5C 0x61FB40
// (biz_ours), +0x154 known = vt+0x90 (biz_known), +0x148 the controller vt+0xA8 (the runner or,
// without one, the owning gang's command), +0x164 profit vt+0x108 0x6EE4E0 = +0x5E, +0x168 value
// vt+0xE0 0x6ED570 = 0x527530 (6 x the block's empty-land quote / 5), +0x174 vt+0xB8 = the +0x34
// timer, +0x178 vt+0xDC = the vacant bit, +0x16C the Market row (not for the Office, 10).
//  - known, not ours (@0x6B23BD-@0x6B26A9): empty / bankrupt enders, the control line,
//    Profit / Loss, Value, Security, [Status, Market];
//  - ours (@0x6B2FE0-@0x6B3534): "You're paying <rank name> $<wage> a week." (the
//    controller a class 0x1A..0x1F man, not the command, not the Office; the wage red when
//    0x603030 +0x7E + 20 < +0x9A, else palette 21), the control line, the enders, Float (the
//    Office: the treasury) or Profit / Loss, Value, Security, [Status, Market, Produced /
//    Dispatched for a still (8, (v + 99) / 100) or a press (2: Produced (v + 99) / 100,
//    Dispatched v / 100)], then Cost / Time while the works state (vt+0xC8) is set.
// BizPopupWindow wraps the coloured wage runs before measuring the body.
std::vector<BizLine> WorldQueries::premises_body_lines(const CellInfo& /*info*/,
                                                       const core::Cell* cell,
                                                       const BizSnap* snap) const {
    using assets::Rgba;
    std::vector<BizLine> out;
    const Rgba ink{10, 10, 10, 255};
    const Rgba red{158, 23, 29, 255};     // palette 176
    const Rgba pal21{49, 24, 0, 255};     // palette 21 (game.pal)
    const core::CellPremises& pr = *cell->premises;
    const bool ours = biz_ours(cell);
    if (!biz_known(cell)) return out;     // ours without known: no page (both arms need +0x154)
    const int human = human_gang_idx(w_);
    const auto& all = w_.entities().all();
    const core::Entity* ctrl = nullptr;
    if (cell->runner_entity > 0 && cell->runner_entity <= all.size()) {
        const core::Entity& e = all[cell->runner_entity - 1];
        if (e.kind == core::EntityKind::Person && e.alive) ctrl = &e;
    }
    // The control line 0x6B4D60: a class 0x1A..0x1F controller's gang (+0x84 & 0x1F); without a
    // man the command (class 0x1E) of the owning gang. "\n\n": the row and a blank one.
    const auto control_line = [&] {
        int g = -1;
        if (ctrl) {
            if (ctrl->raw_tag >= 0x1A && ctrl->raw_tag <= 0x1F) g = ctrl->gang;
        } else {
            g = pr.owner_gang;
        }
        if (g < 0 || static_cast<std::size_t>(g) >= w_.gangs().size()) return;
        if (g == human)
            out.push_back({"You are in control of this place.", ink});
        else
            out.push_back({w_.gangs()[static_cast<std::size_t>(g)].name + " is in control of this place.",
                           present::gang_text_colour_row(gang_colour_row(w_, g))});
        out.push_back({"", ink});
    };
    const auto enders = [&]() -> bool {
        if (cell->vacant) {
            out.push_back({"Business appears to be empty.", ink});
            return true;
        }
        if (cell->closed_weeks != 0) {
            out.push_back({"Business appears to be bankrupt.", ink});
            return true;
        }
        return false;
    };
    const auto profit_row = [&] {
        const int p = pr.last_profit;
        if (p > 0) out.push_back({"Profit:", ink, game::format_money(p)});
        else if (p < 0) out.push_back({"Loss:", red, game::format_money(-p)});
        else out.push_back({"Profit:", ink, "Broke even"});
    };
    const BizSnap fresh = snap ? BizSnap{} : biz_populate(cell);
    const BizSnap& sn = snap ? *snap : fresh;
    const auto rest = [&](bool produce) {
        const core::Economy* eco = w_.economy();
        out.push_back({"Value:", ink, game::format_money(eco ? eco->quote_empty_land(cell->land_value) : 0)});
        // Panel +0x160 = the cell's vt+0xE4 0x524720 (0x6B10A0 @0x6B12CC).
        out.push_back({"Security:", ink,
                       game::security_label(w_.cell_security_524720(cell->fine_col,
                                                                    cell->fine_row))});
        out.push_back({"", ink});   // the "\n" the Security row carries
        if (sn.valid && sn.market_row) {
            out.push_back({"Status:", ink,
                           sn.setting_up ? "Setting up" : sn.trading ? "Trading" : "Closed"});
            out.push_back({"Market:", ink,
                           core::Economy::market_band_name(core::Economy::market_band(sn.market_ratio))});
            if (produce && pr.ill_type == 8) {
                out.push_back({"Produced:", ink, std::to_string((pr.produced + 99) / 100)});
                out.push_back({"Dispatched:", ink, std::to_string((pr.dispatched + 99) / 100)});
            }
            if (produce && pr.ill_type == 2) {
                out.push_back({"Produced:", ink, std::to_string((pr.produced + 99) / 100)});
                out.push_back({"Dispatched:", ink, std::to_string(pr.dispatched / 100)});
            }
        }
    };
    if (!ours) {
        if (enders()) return out;
        control_line();
        profit_row();
        rest(false);
        return out;
    }
    if (pr.ill_type != 10 && ctrl && ctrl->raw_tag >= 0x1A && ctrl->raw_tag <= 0x1F) {
        const std::size_t ci = static_cast<std::size_t>(ctrl - all.data());
        BizLine l{"You're paying " + person_rank_name(ci) + " ", ink};
        l.runs = {{std::string("$") + std::to_string(ctrl->paid_wage()),
                   ctrl->paid_wage() + 20 < ctrl->wage_demand ? red : pal21},
                  {" a week.", ink}};
        out.push_back(std::move(l));
    }
    control_line();
    if (enders()) return out;
    if (pr.ill_type == 10) {
        const std::int64_t cash =
            human >= 0 && static_cast<std::size_t>(human) < w_.gangs().size()
                ? w_.gangs()[static_cast<std::size_t>(human)].cash
                : 0;
        out.push_back({"Float:", ink, game::format_money(static_cast<long long>(cash))});
    } else {
        profit_row();
    }
    rest(true);
    if (pr.status != 0) {   // vt+0xC8: Cost (0x6EE4D0 = +0x70) and Time (vt+0xC0 = +0x35)
        out.push_back({"Cost:", ink, game::format_money(static_cast<long long>(pr.pool))});
        out.push_back({"Time:", ink, std::to_string(pr.count) + " weeks"});
    }
    return out;
}

}  // namespace goc::game
