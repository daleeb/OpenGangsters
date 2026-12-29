// Read-only World queries for the app shell.
//
// The UI's lookups over the simulation — moved out of app.cpp's run() so
// they take `const core::World&` (compile-time purity: nothing here can
// write the sim) and so goc_tests can reach them. Behaviour is the app's
// verbatim (pinned by tests/test_world_queries.cpp on Scene1).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "assets/pal/palette.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/cell_info.h"
#include "game/hof.h"
#include "game/ui/verb_picker.h"
#include "present/views/poi_icons.h"

namespace goc::game {

class SprFont;

// ---- the human gang + the book roster ------------------------------------

// The player's gang: the FIRST gang flagged human, -1 when none. Every
// session-start path flags exactly one (scenario_load: i == detail.human;
// the generator: gang 0; GOCS saves rebuild the scene and never carry the
// flag), so first-match == last-match in every reachable state.
int human_gang_idx(const core::World& w);
// The same lookup with the per-gang-table fallback the book/HoF surfaces
// use: the human gang's slot, 0 when none.
std::size_t human_gang_slot(const core::World& w);
// This PC's own gang (nullptr with no human gang); compare a gang's address with it.
const core::GangDef* local_gang_def(const core::World& w);
// Gang g's colour row, game+0x214[g] (0x666AB0) =
// GangDef::colour_index (the slot's own row when g names no gang), and
// the four bytes as the map views take them.
int gang_colour_row(const core::World& w, int g);
present::poi::GangRows gang_rows(const core::World& w);

// The management-book roster (clip_rebuild_roster's query): the human
// gang's lieutenant list (U13: retail's gang +0xFC, 0x5FF5E0) - its live
// tag-28 persons less the section-15 records and the authored owners - in
// entity-store order, at most `cap` (the 8 roster tabs, ids 709-716). With
// no human gang the gang test runs against -1 exactly like the app's lookup
// did.
std::vector<std::size_t> gang_roster(const core::World& w,
                                     std::size_t cap = 8);

// ---- text helpers (no World) ----------------------------------------------

// Greedy word-wrap at 1x page px, measured with `font` (7 px per char
// without one).
std::vector<std::string> wrap_text(const SprFont* font,
                                   const std::string& text, int width);
// Orders-book verb hover caption: the Tooltips.dat row, else the table's
// fallback literal (ui/verb_picker.h).
std::string verb_caption(const ui::BookVerb& v,
                         const std::vector<std::string>& tooltips);
// The session leader display name the menu composes for a scenario start:
// first initial + surname ("L. Hothouse"), the bare surname without a
// forename (parity O7; the full nick form stays a menu/HoF surface).
std::string leader_initial_name(const std::string& first,
                                const std::string& last);

// ---- the business popup's gates + body ------------------------------------

// The Shut Down / Sell / Sack enable gates + their deny lines —
// ONE classifier feeding the draw states, the cursor states, the click
// denies AND the confirm booking (the shared-contract doctrine: the
// sim's World::disposal_gate IS the panel's enable, mirroring the retail
// populate disable rules, 0x6B10A0).
struct BizActionGates {
    // The plates' states of 0x6B10A0 (0 off, 1 on, 2 greyed): +0x120 Commence / Cease Trading, +0x121 Repair Business.
    int trade = 2, repair = 2;
    bool shut_ok = false, sell_ok = false, sack_ok = false;   // sack_ok: also Return to Base
    bool pay_ok = false;
    const char* shut_deny = "";   // Retail refuses without text
    const char* sell_deny = "";
    const char* sack_deny = "";   // Refused without text
    std::size_t manager = SIZE_MAX;
};
// One popup body row: text + ink.
struct BizLine {
    std::string text;
    assets::Rgba col;
    // A tab-aligned value (the rows' five glyphs, 0x6A3380): drawn after `text`
    // at the fifth next-16-px column.
    std::string value;
    // GAPBOOK: further runs drawn right after `text` on the same row, each in its own ink
    // ("You're paying ... " + "$wage" in palette 21 / 176 + " a week.", 0x6B1840 @0x6B3010-@0x6B30A0).
    std::vector<std::pair<std::string, assets::Rgba>> runs;
    // 0x6B51C0's rows: a text per column, each three tabs on from the last; and its pictures over this row (bit 0
    // liquor, 1 stolen goods, 2 counterfeit money).
    std::vector<std::string> cols = {};
    std::uint8_t icons = 0;
};

// The business popup's populate snapshot (0x6B10A0): +0x1A4 the works state,
// +0x1B4 trading, +0x1D4 setting up, +0x158 / +0x16C the Market ratio and its row flag. 0x6B3DE0
// refreshes it only on its triggers (works state moved; a trading business closed).
struct BizSnap {
    bool valid = false;
    std::uint32_t col = 0, row = 0;   // the cell it was taken for
    std::uint8_t works = 0;           // +0x1A4 = vt+0xC8 (works_state)
    bool trading = false;             // +0x1B4 = (vt+0x88 & 0x40) == 0
    bool setting_up = false;          // +0x1D4 = (vt+0xC8 == 4)
    bool market_row = false;          // +0x16C
    int market_ratio = 0;             // +0x158
};

// ---- the HoF scorer's inputs ------------------------------------
// HoF_ScoreAndWrite 0x667DA0's live reads for gang g: v58 = the claimed
// block count (0x6DEAE0), v59 = the gang's live members (the count),
// v60 = the 0x6DD2A0 total-wealth rating (not the treasury), the
// +1236/+1240/+1244 weekly high-water bases, the crime composite and the
// +1232 kills.
HofLiveMetrics hof_live_metrics(const core::World& w, std::size_t g);
// The gang command's person id (retail cmd+64, the HoF record's +80): the
// designated boss's entity id; 0 = no boss.
std::uint32_t command_person_id(const core::World& w, std::size_t g);
// The identity half of the record (0x667DA0): names, sex, ethnic group and face of the command itself,
// so a loaded game's leader and not the menu's. `otherwise` when the gang has no command.
void hof_fill_leader(HofRecord& nr, const core::World& w, std::size_t g,
                     const core::CityGenParams::LeaderIdentity& otherwise);

// ---- the identity / place / order / business query layer -----------------
// Bound once per process to the live world (its order queues read through
// World's const orders()) and the startup tables (Names.dat
// pools and the Economics table — both may be absent: the queries degrade
// exactly like the app's former lambdas).
class WorldQueries {
public:
    WorldQueries(const core::World& world, const data::NamesDat* names,
                 const data::EconomicsTable* econ, int viewer = -1)
        : w_(world), names_(names), econ_(econ), viewer_(viewer) {}

    // -- person identity --
    // Deterministic display name for a person entity (Names.dat pools; the
    // owner display uses the same roll). Empty when the pools are absent.
    std::string person_name(const core::Entity& e) const;
    const data::EconomicsTable* economics() const { return econ(); }
    // Forename, nickname, surname, the three rows of a person card.
    bool person_triple(const core::Entity& e, std::string& first, std::string& nick,
                       std::string& sur) const;
    // Forename and surname.
    bool person_ident(const core::Entity& e, std::string& first,
                      std::string& sur) const;
    // The authored display name when entity ent_idx IS a gang's designated
    // boss (empty otherwise), the citygen "'s Team" suffix stripped.
    std::string designated_boss_name(std::size_t ent_idx) const;
    // `"Nick" Surname`; without a nickname `Forename Surname`.
    std::string person_nick_sur(std::size_t ent_idx) const;
    // `Forename Surname`.
    std::string person_line(std::size_t ent_idx) const;
    // The confirm-string name slot: person_nick_sur, else the roster label
    // ("Lieutenant N" / "Hood N" by the 1-based roster position).
    std::string member_label(std::size_t ent_idx,
                             const std::vector<std::size_t>& roster) const;

    // -- places --
    // The name of the place on a cell, known or not (the order cards, the order sheet); "" for plain ground.
    std::string cell_place_name(int fc, int fr) const;
    // 0x5268E0, the cell's vt+0xF8 name for every class, with no
    // knowledge gate (the Clipboard's row names, the Rooftop chip's known arm). `master`
    // is the resolved master cell.
    std::string cell_get_name(const core::Cell& master) const;
    // The Rooftop child's chip text (0x754570) for the cell under the
    // pointer (resolved to its master).
    std::string rooftop_chip_text(const core::Cell& master) const;
    // The venue name when the cell has one, else the retail street-grammar
    // line (0x60C590; never raw cells — /U1).
    std::string place_label(int fc, int fr) const;
    std::string buy_card_label(int fc, int fr) const;
    // The Buy Premises purchase quote for a staged target (0 when the
    // target is outside the settlement contract).
    std::int32_t buy_quote_at(int fc, int fr) const;
    // U9.4: Donate's amount for a staged target (0x5B8920: +12612 =
    // 0x4038DC = 0x55EC80 on the target's cell, 1250 * (block LV >> 4) +
    // 2500); 0 off the grid.
    std::int32_t donate_quote_at(int fc, int fr) const;
    std::string setup_type_name(int mode, int kind) const;   // 0x68E6D0: what a Set up order builds
    // (lane ORD7): the Bribe card's price, 0x5B8920 (card kinds 13 / 25):
    // +12612 = the target's vt+0x64(city +0x505, the human gang) quote, value_score_person.
    // 0 = no target / no human gang.
    std::int32_t bribe_quote_for(std::size_t ent_idx) const;
    // (lane econ2): the same vt+0x64 for a keeper / org row (core::Order's
    // kTargetKeeper at (fc, fr): the OWNER pair, value_score_keeper; kTargetOrg `org`: 0x702F30,
    // Constants[116] + Constants[117] * (u8)0x5A4400(g) / 255).
    std::int32_t bribe_quote_for_place(std::uint8_t place, std::uint8_t org, int fc,
                                       int fr) const;

    // -- orders --
    // person_order_status_text, the exact 0x68E120 line, leading '\t' on
    // order lines (the Tagged Characters rows keep it), no queued suffix.
    std::string order_status_text(std::size_t ent_idx) const;
    // The same line without its leading tab (the watch band, 0x4AB250).
    std::string order_band_text(std::size_t ent_idx) const;
    // The popup's order recipient: the book's selected roster unit when it
    // is a free field unit, else the first free one (tags 28/29/31).
    std::size_t popup_unit(const std::vector<std::size_t>& roster,
                           int roster_sel) const;
    // A live Person of the human gang (the drag verbs' payload re-check).
    bool live_member(std::size_t ent_idx) const;

    // -- the business popup (ownership / knownness split) --
    // The selected cell's MASTER cell (multi-tile shops).
    const core::Cell* biz_cell(int fc, int fr) const;
    // OURS: occupied by the player's gang (racket / runner / premises).
    bool biz_ours(const core::Cell* cc) const;
    // STRIP-01: vt+0x5C (0x61FB40, the strip's gate @0x6B14D7): one of ours runs the place. A shop
    // we only protect has no strip.
    bool biz_run(const core::Cell* cc) const;
    // The +0x150 || +0x154 intel predicate: known to the player or ours.
    bool biz_known(const core::Cell* cc) const;
    // The cell's occupier-manager when he is OURS to pay (SIZE_MAX none).
    std::size_t biz_manager(int fc, int fr) const;
    BizActionGates biz_action_gates(int fc, int fr) const;
    // Body text rows in the original §1.9 order;
    // non-businesses wrap their one-liner at `wrap_width` with `font`.

    std::vector<BizLine> biz_body_lines(const CellInfo& info,
                                        const core::Cell* cell,
                                        const SprFont* font,
                                        int wrap_width,
                                        const BizSnap* snap = nullptr) const;
    // 0x6B10A0's snapshot of `cell`, and 0x6B3DE0's re-populate triggers on it.
    BizSnap biz_populate(const core::Cell* cell) const;
    bool biz_snap_stale(const BizSnap& s, const core::Cell* cell) const;

private:
    // vt+248 = 0x5268E0 (no knownness gate) and 0x68E6D0 (Set up's type name).
    std::string cell_vt248_name(std::uint16_t col, std::uint16_t row) const;

    // The gang whose knowledge and property the answers are for; -1 the local gang.
    int viewer() const { return viewer_ >= 0 ? viewer_ : w_.local_gang(); }
    // Where this PC's tables were asked for, the playing game's serve (a custom game may bring its own).
    const data::NamesDat* names() const;
    const data::EconomicsTable* econ() const;
    const core::World& w_;
    const data::NamesDat* names_;
    const data::EconomicsTable* econ_;
    int viewer_ = -1;
};

}  // namespace goc::game
