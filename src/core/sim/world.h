// The simulation world: owns the city grid, the entity store, the gang list, and the
// fixed-step scheduler. P2 scope = load the scenario into this model and advance time
// (weeks); entity behaviour/economy/AI arrive in P3/P4. RNG is injected for determinism.
#pragma once

#include <algorithm>
#include <array>
#include <functional>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "data/gangs.h"
#include "core/rng/draw_trace.h"
#include "core/sim/legal_node.h"
#include "core/economy/economy.h"
#include "core/economy/gang_finance.h"   // weekly_works_pass (fire hooks)
#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/reporter_patrol.h"
#include "core/move/spy_patrol.h"
#include "core/move/vehicle_aux.h"
#include "core/sim/ai_teams.h"
#include "core/sim/gang_strategy.h"
#include "core/move/driving.h"
#include "core/move/birds.h"
#include "core/move/movement.h"
#include "core/move/rail.h"
#include "core/move/traffic.h"
#include "core/orders/group_time.h"
#include "core/orders/order_system.h"
#include "core/sim/block_overlays.h"
#include "core/police/justice.h"
#include "core/police/police_squad.h"
#include "core/police/raid_squad.h"
#include "core/police/witness.h"
#include "core/rng/rng.h"
#include "core/rules/rule_tables.h"
#include "core/sim/gang.h"
#include "core/sim/gang_lists.h"
#include "core/sim/meetings.h"
#include "core/sim/team_schedule.h"
#include "core/sim/name_roll.h"
#include "core/sim/news_digest.h"
#include "core/sim/person_init.h"
#include "core/sim/sim_log.h"
#include "core/sim/telegrams.h"
#include "core/sim/top_six.h"
#include "core/sim/week_plan.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"

namespace goc::core {

struct GeneratedBoot;
struct PressOrgRoll;   // core/map/city_gen.h (lane GAPMISC r2)

// Summary of the most recent weekly economy commit (mirrors the game's Last Week
// report at a city level; per-gang treasuries are in gangs()).
struct WeeklyReport {
    std::uint32_t week = 0;
    int businesses = 0;      // legal businesses evaluated
    long gross_income = 0;   // total $ income across the city
    long running_costs = 0;  // total $ running costs
    long net = 0;            // gross_income - running_costs
    int premises = 0;             // illegal premises evaluated
    long illegal_income = 0;      // total illegal $ income (i16 semantics per premises)
    long illegal_costs = 0;       // total illegal running costs
    std::vector<long> gang_net;  // per-gang $ credited this week (indexed as gangs())
    // Per-gang ledger snapshots taken by the weekly finance pass at the levy and
    // refreshed at the rollover's end (gang+0x4F0 block: 3 income + 4 expense
    // lanes, boss levy, launder pool) — the closed week for the rollover's and the
    // AI think's readers. The accountant page reads the live block (WK1, 0x51FA90).
    std::vector<GangLedger> gang_ledgers;
};

// Person_ComputeWageDemand 0x460A20 (046/00460A20.txt;
// the weekly ratchet 0x460300 repeats it): base 100 for tags
// 26/27/31, 50 for 28/29 (else 0), plus (top - fear[g] + hostility[g] +
// mean + Intelligence) / 4 (C truncation) + 10 * stars, with the person's
// own vt+0x110 / +0x10C / +0x13C: for 28/29/31 (0x6F9620 / 0x6F95C0 /
// 0x6FA0A0) top = max(I/4, max skill), mean = (I/4 + sum skills) / 11,
// stars = #skills > 52; for 26/27 (0x461B30 / 0x461B20 / 0x463440) I/4,
// I/4, 0. g = his gang (the attitude terms are 0 for g outside 0..3).
int wage_quote(const Entity& e, int percent = 100);
// 0x4607B0 (thunk 0x404313): the same figure with the attitude terms read for
// `faction` (the man's +0x84 & 0x1F: his employer, or the gang that listed him).
int hire_value(const Entity& e, int faction, int percent = 100);
// 0x460870(class), the quote for a class byte the man does not
// hold yet: base 100 for 26 / 27 / 31, 50 for 28 / 29 (else 0), the same terms as
// 0x460A20, and when his stored demand +0x9A + 20 >= that figure it returns the demand
// instead. The promotion confirm 0x5EDB40 and apply 0x67DC90 read it with 31.
int wage_quote_for_class(const Entity& e, int cls, int percent = 100);

// Weekly stat snapshot (graphs page source; pushed after each economy commit).
// The retail Graphs section plots SEVEN series over the
// weekly ring (0x43B370 8-week window) — the per-gang samples
// join the snapshot (GOCS v22 tail; pre-v22 histories load them zeroed).
struct WeekStat {
    std::uint32_t week = 0;
    long long gross = 0;          // city gross income
    long long costs = 0;          // city running costs
    std::vector<long long> gang_cash;   // treasury per gang after the commit
    // FU1 (0x440390, 0x43B370): the series as retail stores them (GOCS v115 changed the
    // meaning of power / loyalty / crimes / suspicion / manpower; the GOCS loader converts a
    // pre-v115 history's power and loyalty, see save_state.cpp).
    std::vector<long long> gang_power;      // 0x440390's share of fields 0-2, percent
    std::vector<long long> gang_assets;     // Ring field 0, 0x6DD2A0 (gang_wealth_rating)
    std::vector<int> gang_territory;        // field 1: blocks with the gang's +0x6A+g byte
    std::vector<int> gang_manpower;         // field 2: gang +0x528 less the specialists
    std::vector<int> gang_loyalty;          // field 3: (100 * 0x43B990 mean +0x9C) >> 8
    std::vector<int> gang_crimes;           // field 4: gang +0x834 (the week's filings)
    std::vector<int> gang_suspicion;        // field 5: gang +0x7C (i16)
};

// FU1: 0x440390, the Overall Power series of one sample: per gang
// own = min(field0 / 1000, 20000) + field1 / 3 + field2 over the four gangs' sum (1 when
// not positive), 100 * own / sum, then the remainder walk that brings the four to 100
// (one point per gang from gang 0, up to four a pass). Writes s.gang_power.
void stats_power_shares(WeekStat& s, GangSlots slots);

class World : private IBusinessOps {
public:
    World();
    // Set before boot. A saved city keeps its rules even when the menu changes.
    void set_fix_original_bugs(bool enabled);
    bool fix_original_bugs() const { return fix_original_bugs_; }

    // Build the world from a decompressed scenario's sections + its section-2 grid.
    // Returns false if the map fails to parse. Section 1 (live economy state:
    // records + tables) is parsed here too — the World is economy-self-contained.
    // `save_dialect` = the container is an original savegame.
    bool load(const std::vector<goc::data::Section>& sections,
              bool save_dialect = false);

    // Install a procedurally generated city (core/map/city_gen output) and
    // run the same post-load bind tail as load(). The gangs arrive with
    // their treasuries/ledgers/depots already set by the generator.
    // `garage_seed` (GOCS v24 generation identity): per-gang stock counts
    // for the boot garage seeding — when given, finalize_load uses THESE
    // instead of extras_.gang_detail (which for a generated city is the
    // PREVIOUS scene's leftover: the 21-entity topology drift).
    // nullptr keeps the legacy semantics for pre-v24 regeneration.
    bool load_generated(CityGrid&& grid, data::EconState&& econ,
                        std::vector<GangDef>&& gangs,
                        std::vector<Entity>&& entities,
                        const VictoryInfo& victory,
                        const PerGang<int>* garage_seed = nullptr,
                        const std::array<std::array<int, 2>, 6>* civic_doors = nullptr,
                        const std::uint8_t* fbi_zeal = nullptr,    // 0x4F3EA0's byte
                        const std::vector<FbiAgent>* fbi_pool = nullptr,   // 0x4F3EA0's agents
                        // Lane GAPMISC r2: the newspaper orgs' 0x702710 init draws (step 18).
                        const std::vector<PressOrgRoll>* press_orgs = nullptr,
                        std::vector<NameRoller::Grids> name_grids = {},
                        const GeneratedBoot* boot = nullptr);

    // (GOCS v119): a scenario boots exactly its authored garage lists (0x4474A0 builds
    // v202 cars, no minimum, no cap). A scenario SAVE stamped below this version was written
    // under the staged rule (a minimum of 2 cars a gang, a cap of 10), so its positional store
    // only lines up when the boot keeps that rule: the session peeks the file's stamp and
    // hands it here BEFORE the scene loads. 0 = no file (a fresh boot, a restart): the new rule.
    static constexpr std::uint32_t kExactScenarioGarageStamp = 119;
    // A stamp that boots the staged rule (any below kExactScenarioGarageStamp), for
    // the session's retry of a v119+ file whose store was built under that rule.
    static constexpr std::uint32_t kStagedScenarioGarageStamp = kExactScenarioGarageStamp - 1;
    // Through 1.3, scenario stores retained the entire authored traffic list.
    // That choice and the garage rule are independent on a migrated save.
    void set_scenario_boot_stamp(std::uint32_t save_version, bool full_traffic = false) {
        scenario_boot_stamp_ = save_version;
        boot_full_traffic_ = full_traffic;
    }
    // Lane people2 (GOCS v215): the session hands the regeneration's flag here BEFORE
    // load_generated; true = a pre-v215 save's city, whose bootstrap kept the generator's
    // constable row 1620, quartet and pairs (a migration, not retail). load_generated clears it.
    void set_generated_pre_v215(bool pre) { generated_pre_v215_ = pre; }
    // (GOCS v238): true = a pre-v238 save's city, whose bootstrap stream had no
    // step-19 bird draws; its flocks are made on a private stream after the bootstrap (a
    // migration, not retail). load_generated clears it.
    void set_generated_pre_v238(bool pre) { generated_pre_v238_ = pre; }
    // (GOCS v259 placeholder): true = a pre-v259 save's city, whose bootstrap
    // ran no step-23 keeper init 0x468C80 (its tag-24 records are the old generator's civic
    // anchors; a migration, not retail). load_generated clears it.
    void set_generated_pre_v259(bool pre) { generated_pre_v278_ = pre; }
    void set_generated_pre_v288(bool pre) { generated_pre_v288_ = pre; }
    // (GOCS v193): true when the last scenario boot built the staged garage
    // store (a pre-v119 game continued). The writer records it in the header, so the reload
    // boots the rule the store was built under (a v193+ file); older files are probed.
    void set_city_generator_stamp(std::uint16_t stamp) { city_generator_stamp_ = stamp; }
    bool scenario_garage_staged() const { return scenario_garage_staged_; }
    // How many garage vehicles of the last v109+ load disagreed with the
    // freshly booted store (kind, class or owner by index); -1 = no probe (not a v109+ load).
    // Right rule: 0 for a file nothing has changed a car of; the wrong rule: the ~13 entities
    // of a scene whose staged and exact stores differ.
    int last_load_garage_mismatch() const { return last_load_garage_mismatch_; }

    const WeeklyReport& last_week() const { return last_week_; }
    const Economy* economy() const { return economy_ ? &*economy_ : nullptr; }
    const data::EconState* econ_state() const { return econ_state_ ? &*econ_state_ : nullptr; }

    // Advance simulation by real elapsed time (scaled by the scheduler's speed).
    // Returns the number of ticks run. Weeks advance every ticks_per_week ticks.
    // `fast`: the frame driver's wall clock for the speed-10 fast
    // path (0x729DD0) - at speed 10, unpaused, the call runs ticks back to back
    // until fast->window_seconds have passed instead of the 30 ms pacing.
    // nullptr (every headless caller) = the paced path at every speed.
    int advance(double real_dt_seconds, const FrameClock* fast = nullptr);

    const CityGrid* grid() const { return grid_ ? &*grid_ : nullptr; }
    GangSlots gang_slots() const { return grid_ ? grid_->gang_slots() : GangSlots{}; }
    const EntityStore& entities() const { return entities_; }
    // Copy the scenario command strings onto an authored boss whose entity has none.
    void refill_authored_command_names();
    const std::vector<GangDef>& gangs() const { return gangs_; }
    const VictoryInfo& victory() const { return victory_; }
    // Scenario data beyond the entity/grid model, captured faithfully at load
    // (18_scenario_files parse-gap round): section 0 global state, section-4
    // predefined territories + hood flags, section-11 quadrant plane,
    // section-14 traffic stock + type records, section-16 warrants, the
    // section-22 doors, section-23 campaign status, the section-10 shipped
    // police/FBI force, and the sections-6-9 exact gang-walk detail. Some
    // consumers are pending — the data is the contract.
    const data::ScenarioExtras& scenario_extras() const { return extras_; }
    Scheduler& scheduler() { return scheduler_; }
    const Scheduler& scheduler() const { return scheduler_; }
    // Weekly win/lose outcome (Outcome::None while the game continues).
    Outcome outcome() const { return outcome_; }

    // ---- seats (recode; retail's city+0x505 is the local gang, city+0x5FC the
    // AI bytes). GangDef::human is the SHARED rule: every peer agrees which gangs people play. The
    // local gang is this PC's VIEW only: never saved, never hashed, never read by a rule.
    bool human_gang(int g) const {
        return g >= 0 && static_cast<std::size_t>(g) < gangs_.size() &&
               gangs_[static_cast<std::size_t>(g)].human;
    }
    int first_human() const {   // -1 none
        for (std::size_t g = 0; g < gangs_.size(); ++g)
            if (gangs_[g].human) return static_cast<int>(g);
        return -1;
    }
    std::size_t human_count() const {
        std::size_t n = 0;
        for (const GangDef& g : gangs_) n += g.human ? 1u : 0u;
        return n;
    }
    bool multiplayer() const { return human_count() > 1; }
    // Name the seats people play (bit g). Session start only; false (nothing changed) for an empty
    // mask or a bit on a missing or inactive gang.
    bool set_human_gangs(std::uint8_t mask);
    // This seat gives up. Its gang stays in the city without orders, as after a defeat. The
    // match ends at once when no person is left in it. False: the seat was not playing.
    bool concede(int seat);
    // The gang this PC plays; -1 (the default) = the first human, the single-player rule.
    void set_local_gang(int g) { local_gang_ = g; }
    int local_gang() const { return human_gang(local_gang_) ? local_gang_ : first_human(); }
    // One seat's own result. Single player: outcome(). Multiplayer: None while the seat still plays.
    Outcome outcome_for(int g) const {
        if (!multiplayer() || g < 0 || g >= gang_slots()) return outcome_;
        return seat_outcome_[static_cast<std::size_t>(g)];
    }
    bool seat_out(int g) const {   // beaten: outcome_for is a loss while the match goes on
        return multiplayer() && g >= 0 && g < gang_slots() &&
               outcome_is_lose(seat_outcome_[static_cast<std::size_t>(g)]);
    }
    // (MODES-1): city+0x2EC2, the tutorial byte. Set by the session build's mode 6
    // (0x72BA90 L178) and cleared by every load (0x653560 L747); never saved (the 0x65D320
    // writer has no such byte). While set, the week-1/2 rollover latches outcome 1 with no
    // victory evaluation (0x65FA00) and the weekly autosave is skipped (0x7041E0 L36).
    bool tutorial() const { return tutorial_; }
    void set_tutorial(bool on) { tutorial_ = on; }
    // (MODES-3): the session description city[8630] - the manifest text of a scenario,
    // the section-25 string of a tutorial / loaded save, none for a New City (0x654C50 L280).
    // Present-but-empty counts as set (a non-null empty string, 0x704E30).
    const std::optional<std::string>& description() const { return description_; }
    void set_description(std::optional<std::string> d) { description_ = std::move(d); }
    // (MODES-2): 0x669210 - the start identity applied to gang g's command (forename,
    // nickname, surname, gender, ethnic, face, the three index bytes, the "F. Surname" name).
    // False when nothing applied (an empty forename, L29, or no command).
    bool apply_start_identity(std::size_t g, const std::string& first, const std::string& nick,
                              const std::string& last, bool female, int ethnic,
                              std::uint32_t face);
    // 0x65D200: gang g's command identity as the session start block holds it after a load.
    bool command_identity(std::size_t g, std::string& first, std::string& nick, std::string& last,
                          bool& female, int& ethnic, std::uint32_t& face) const;
    // ---- scenario/victory lane ----------------------------------------------
    // Designated boss of gang g (entity index + 1, 0 = none): the authored
    // sections 6-9 boss where the exact gang walk provided one, else the
    // first tag-31 in store order. The human one anchors LoseKilled; the AI
    // ones trigger the weekly succession pass. Exposed for the objectives
    // UI + tests.
    // A dead, not-yet-delisted person of the human gang: a page tab's holder until the
    // rollover. Live men are `human_member_live`.
    bool human_member_tab(std::size_t unit) const;
    // The four gangs' command slots (person_class's `cmd`).
    const PerGang<std::uint32_t>& gang_boss_indices() const { return gang_boss_index1_; }
    std::uint32_t designated_boss_index1(std::size_t g) const {
        return g < gang_boss_index1_.size() ? gang_boss_index1_[g] : 0;
    }
    // The command in the gang's city slot (city+0x1FC+4g), which an elimination through
    // the failed gates leaves in place (0x6D1410 LABEL_47: the old command survives; 0x65FA00
    // only clears the enable byte). The recode zeroes gang_boss_index1_ there, so the
    // old index is kept apart: the Diplomacy tab / card read this. GOCS v166.
    // The command's first / nickname / surname (the authored s6-9 triple while the
    // authored boss leads, else his person getters); the Most Wanted and Diplomacy cards read it.
    bool command_name_triple(std::size_t g, std::uint32_t b1, std::string& first,
                             std::string& nick, std::string& last) const;
    void debug_set_gang_elim_cmd1(std::size_t g, std::uint32_t v) {   // test hook
        if (g < gang_elim_cmd1_.size()) gang_elim_cmd1_[g] = v;
    }
    std::uint32_t gang_slot_command_index1(std::size_t g) const {
        if (g >= gang_boss_index1_.size()) return 0;
        return gang_boss_index1_[g] != 0 ? gang_boss_index1_[g] : gang_elim_cmd1_[g];
    }
    // ---- end scenario/victory lane -------------------------------------------
    // Evaluate the win/lose rules against the current stats (exposed for the
    // objectives UI + tests; advance() latches the first non-None result).
    // Non-const: a convicted human boss draws retail's chair/prison coin
    // flip from the main stream.
    Outcome evaluate_weekly_outcome();
    // The 0x6DD2A0 total-wealth rating: the weekly stats-row money
    // the victory targets, the go-straight $250k gate and the HoF wealth
    // term read — treasury + premises values + weapon power/2, staged.
    std::int64_t gang_wealth_rating(std::size_t g) const;
    std::vector<std::int64_t> gang_wealth_ratings() const;   // every gang's, in one walk over the city
    // (D): the weekly rebuild of the command lists the rating walks (0x6E0890, rollover
    // step 20, after the sale pass), and its test hook.
    void rebuild_gang_lists();
    void debug_rebuild_gang_lists() { rebuild_gang_lists(); }
    // The ordered gang lists (gang_lists.h). The sim writes them at the retail sites
    // (list_add = 0x45C670, list_remove = 0x4A1740); the const readers (the gang page's tabs)
    // only order by them (order_lt_fc). GOCS v192.
    const GangLists& gang_lists(std::size_t g) const { return gang_lists_[g & (kMaxGangs - 1)]; }
    GangLists& gang_lists_mutable(std::size_t g) { return gang_lists_[g & (kMaxGangs - 1)]; }
    const OrderedList* crew_list_of(std::uint32_t leader1) const {
        const auto it = person_lists_.find(leader1);
        return it == person_lists_.end() ? nullptr : &it->second.crew;
    }
    OrderedList& crew_list_mutable(std::uint32_t leader1) { return person_lists_[leader1].crew; }
    // The gang page's tabs in +0xFC order: entity indices, listed ones first in list order.
    void order_lt_fc(int g, std::vector<std::size_t>& tabs) const;
    // Orders a cell list's cells by the stored list (kCellList* kinds) and appends the ones it
    // has not seen (an install since the last rebuild) to it in column-major order.
    // (Const: the lists are mutable state; instantiated for Cell and const Cell in world.cpp.)
    template <class C>
    void settle_cell_list(std::size_t g, std::size_t kind, std::vector<C*>& v) const;
    // Settles every gang's person lists on today's membership in store order (a scenario start,
    // and a save older than GOCS v192, whose lists are derivable).
    void seed_gang_lists();
    // The column-major scan of 0x6E0890 into the cell lists, on the flags the last rebuild set.
    void rebuild_cell_list_order();
    // Stage 2: drains the grid's occupier-install log (CityGrid::note_occupier_install,
    // 0x525710's tail appends) into the cell lists in install order. Const so the save can call it.
    void flush_cell_installs() const;
    // Stage 2: the person-list sites (see world.cpp).
    void gl_crew_leave(std::uint32_t m1);
    void gl_to_pool(int g, std::uint32_t m1);
    void gl_to_parked(int g, std::uint32_t m1);
    void gl_unlist_person(std::uint32_t i1);
    // The gang that hosts a master cell for those lists (-1 none).
    int list_host_of(const Cell& c) const;
    // (ledger, 0x51FA90): 0x6DEB20, the illegal money the books cannot hide:
    // (illegal/base - (0.12*v2 + 9.88)) * base while the FBI's pressure on the gang
    // is positive, the same terms as JusticeSystem::fbi_gang_suspicion_weekly.
    std::int64_t gang_risky_money(std::size_t g) const;
    // 0x51FA90's Risk row: 0 None .. 4 Very High, from the FBI pressure and the
    // gang's +0x7C suspicion word.
    int gang_risk_level(std::size_t g) const;
    // Gang_ComputePowerPercentages 0x6608E0 — the per-gang power
    // share (city+0x2598.., percent) task 25 and the perceived-power read
    // consume; weekly step 38 + scenario start. GOCS v37 tail (c).
    void compute_power_share();
    // 0x6D8B80: the people on a gang's own lists (the command, the two
    // specialists, the lieutenant lists with their crews, the pool lists).
    // The section-15 tag-28 owners stand on none of them; a member held at a
    // station stays on them until the verdict; a convicted one is off. The
    // power share (0x6608E0) and the succession gates (0x6D1410) read it.
    int gang_list_strength(std::size_t g) const;
    const ReporterPatrol& reporters() const { return reporters_; }
    ReporterPatrol& reporters_mutable() { return reporters_; }
    const std::vector<NewspaperOrg>& newspaper_orgs() const {
        return newspaper_orgs_;
    }
    std::vector<NewspaperOrg>& newspaper_orgs_mutable() { return newspaper_orgs_; }   // tests
    // Lane GAPMISC: 0x6F0320's opinion spread from each org this rollover's weekly found live
    // (the rollover runs it after the priests'; public for the pins).
    void run_press_opinion_spread();
    // Lane GAPMISC r2: 0x6F0320's refill of each org's followers to 8 (main-stream 0x702710 draws).
    void run_press_refill();
    std::int32_t power_share(std::size_t g) const {
        return g < gang_slots() ? power_share_[g] : 0;
    }
    // Arson orders the player's own gang carried out since this world was built or loaded. Not saved.
    int arsons_done() const { return arsons_done_; }
    // Somebody used the money cheat in this game. In its saves.
    bool cheated() const { return cheated_; }
    void set_cheated(bool on) { cheated_ = on; }
    // Test/debug hook: mutate a gang's treasury (bankruptcy paths etc.).
    void debug_set_gang_cash(std::size_t g, std::int64_t cash) {
        if (g < gangs_.size()) gangs_[g].cash = cash;
    }
    // Test hooks: run the dead-gang pass (0x6D1410 for each AI gang)
    // on its own, and open or close a city slot's enable byte (city+0x20C+g).
    void debug_run_succession() { run_weekly_succession(); }
    void debug_set_gang_active(std::size_t g, bool on) {
        if (g < gangs_.size()) gangs_[g].active = on;
    }
    // Test/debug hook (tooling): start the calendar mid-cycle so the
    // 26-week election day is reachable inside a short scripted horizon
    // (the high-claims scenario exercises entry -> day -> outcome in ~10
    // weekly rollovers). Only the week label moves; the tick base stays,
    // so the next rollover lands a full week after the call.
    void debug_set_week(std::uint32_t w) { week_ = w; }
    // Test/debug hooks: stage the evaluator's boss-conviction
    // latch (+1229) and the go-straight counter (+1256) directly.
    void debug_set_boss_convicted(bool v, int g = -1) { boss_convicted_[seat_slot(g)] = v; }
    void debug_set_straight_weeks(int v, int g = -1) { straight_weeks_[seat_slot(g)] = v; }
    // Test/debug hooks: stage the +0x518 AI weekly budget and run
    // one gang's purchase lanes in isolation — the treasury-floor
    // regression surface (purchases must never spend into the survival
    // cushion, world.cpp kAiPurchaseFloor).
    void debug_set_gang_budget(std::size_t g, std::int64_t v) {
        if (g < gangs_.size()) gangs_[g].ledger.ai_budget = v;
    }
    void debug_set_gang_lanes(std::size_t g, std::int64_t legal, std::int64_t illegal,
                              std::int64_t wages_paid) {   // +0x4F0 / +0x4F4 / +0x4FC
        if (g >= gangs_.size()) return;
        gangs_[g].ledger.legal_income = legal;
        gangs_[g].ledger.illegal_income = illegal;
        gangs_[g].ledger.wages_paid = wages_paid;
    }
    void debug_set_gang_failed_kinds(std::size_t g, std::uint32_t mask) {   // +0x828
        if (g < gangs_.size()) gangs_[g].failed_kinds = mask;
    }
    void debug_set_gang_need_vehicles(std::size_t g, bool v) {
        if (g < gangs_.size()) gangs_[g].need_vehicles = v;
    }
    // S23: gang +0x27C, the people up for recruitment (entity index + 1, list order). An
    // AI gang's Recruit order (0x4CF0A0) appends the man it talks round; the
    // weekly hire 0x6D7080 culls the list and hires from its head, and 0x6D6070
    // empties it after the AI's turn. GOCS v64.
    const std::vector<std::uint32_t>& recruit_list(std::size_t g) const {
        static const std::vector<std::uint32_t> kNone;
        return g < recruit_lists_.size() ? recruit_lists_[g] : kNone;
    }
    void debug_list_recruit(std::size_t g, std::uint32_t index1) {
        if (g < recruit_lists_.size()) recruit_lists_[g].push_back(index1);
    }
    // Z2: as the Recruit sweep's accept lists a man (0x4CF0A0): onto gang g's
    // +0x27C and off the city's reserve city+0x124 (OrderSystem's unreserve).
    void debug_list_recruit_accepted(std::size_t g, std::uint32_t index1) {
        if (g >= recruit_lists_.size()) return;
        recruit_lists_[g].push_back(index1);
        reserve_list_.erase(std::remove(reserve_list_.begin(), reserve_list_.end(), index1),
                            reserve_list_.end());
    }
    // A test's free man to hire through the register (hire_listed):
    // a person of `tag` (26 / 27 / 29) and no gang, appended to the store (source 0xFF, a
    // runtime hire) at the human's HQ cell with fixed skills (40) and no RNG draw; a 29 carries the hood ctor's +0xB8 bit
    // (0x6F1AC0). Returns his entity index, SIZE_MAX with no human gang or no grid.
    std::size_t debug_mint_free_person(std::uint8_t tag);
    // S26: the city's reserve city+0x124, the free men the site supply 0x661160 may move
    // (entity index + 1, list order): section 5's L6 (0x434960 @0x453BC8) and every man the
    // supply mints (0x40829C). A gang's Recruit order takes its man off it (0x4CF0A0);
    // the weekly hire's cull (0x6D7080) and the end of the AI's turn
    // (0x6D6070) put a free man back. GOCS v66.
    const std::vector<std::uint32_t>& reserve_list() const { return reserve_list_; }
    const PerGang<std::vector<std::uint32_t>>& demote_grudge() const { return demote_grudge_; }
    // S26: the persons the J9 decay 0x660E60 destroyed (index + 1; World::destroy_person).
    const std::vector<std::uint32_t>& destroyed_persons() const { return destroyed_; }
    // (lane bodies, GOCS v266): the limbo bank, city +0x24 (the list 0x663A00 drains at
    // rollover step 34): the men lying dead who have not yet been deleted, entity index + 1, in the
    // order they were put on it (append-unique, 0x6F22D0). Each carries his age in
    // Entity::body_age.
    const std::vector<std::uint32_t>& limbo_list() const { return limbo_; }
    // Test hook: file the men who lie dead now (World::track_limbo).
    void debug_track_limbo() { track_limbo(); }
    // (GOCS v96): the store slot of a pre-v96 writer's ambient
    // driver block and its size (one driver per car the old seeding walked).
    std::size_t legacy_driver_slot() const { return legacy_driver_slot_; }
    std::size_t legacy_driver_count() const { return legacy_driver_cars_.size(); }
    // Test hook: give this freshly loaded World a pre-v96 writer's store, the synthetic
    // drivers in their slot, each aboard its car and bound to it, the systems re-bound
    // over the grown store. False when the scene has no block.
    bool debug_seed_legacy_drivers();
    // S27: the city's hood list city+0x64 (entity index + 1, list order): section 5's L5
    // hoods (0x45C670 @0x453AAC). Its other writers are the hood's death (0x6F22D0 L1864 /
    // L3115) and the supply's top-up to 10 (0x661160: run_hood_top_up).
    // Derived: rebuilt from the scene's L5 records, then the minted members (hood_mints).
    const std::vector<std::uint32_t>& hood_list() const { return hood_list_; }
    // The hoods the top-up minted that are still on city+0x64 (entity
    // index + 1, mint order; they follow the L5 survivors on the list). GOCS v78.
    const std::vector<std::uint32_t>& hood_mints() const { return hood_mints_; }
    // Test/debug hook: one gang's weekly hire 0x6D7080 (ai_recruit) in isolation.
    void debug_run_ai_recruit(std::size_t g) { ai_recruit(g); }
    // Test/debug hook: the recruit wave (0x6D4690 step 7) with these quota teams;
    // returns each team's lieutenant and its Recruiting orders.
    std::vector<std::pair<std::size_t, std::vector<CapturedOrder>>> debug_ai_recruit_wave(
        std::size_t g, std::size_t pool_count, const std::vector<std::size_t>& quota_men) {
        std::vector<AiTeamWeek> teams;
        ai_recruit_wave(g, pool_count, quota_men, teams);
        std::vector<std::pair<std::size_t, std::vector<CapturedOrder>>> out;
        for (const AiTeamWeek& t : teams) out.push_back({t.men.empty() ? SIZE_MAX : t.men[0], t.orders});
        return out;
    }
    // Test/debug hook (round 6): one AI team's commit as 0x6D4690 runs it
    // (muster_ai_teams: the draft, 0x48FF60 via commit_team, the arming, the release).
    // `promoted` >= 0: men[0] came off the pool through 0x6D5870 (teamsched r10: the +0xFC append).
    void debug_muster_ai_team(std::size_t g, const std::vector<std::size_t>& men,
                              std::vector<CapturedOrder> orders, int promoted = -1) {
        std::vector<AiTeamWeek> teams(1);
        teams[0].men = men;
        teams[0].orders = std::move(orders);
        teams[0].promoted = promoted;
        prepare_ai_teams(g, teams);
        commit_ai_team(g, teams.front());
        muster_ai_teams(g, std::move(teams));
    }
    // Test/debug hook: task 30 0x6760B0's Recruiting batch for gang g (the orders
    // one call plants, before the wave's cull), and 0x568160's capacity for a kind.
    std::vector<Order> debug_ai_recruit_batch(std::size_t g) {
        if (grid_) {   // S25: the Exchange door test reads through these (a moved World)
            movement_.set_grid(&*grid_);
            civilians_.set_grid(&*grid_);
        }
        return ai_recruit_batch(g);
    }
    int debug_ai_order_capacity(OrderKind k) const { return ai_order_capacity(k); }
    int debug_ai_extort_pool_cap() const { return ai_extort_pool_cap(); }
    // Run the AI week (the team binding and each team's 0x4917D0 week)
    // over a planned list with no task keys (one group, or as many as its
    // crew overflows make), the men the gang's free field units. Returns what
    // it keeps, each order bound to its man.
    std::vector<CapturedOrder> debug_ai_schedule_week(std::size_t g,
                                                      std::vector<CapturedOrder> planned);
    // Test hook: task 21 Sell Empty Land (0x691C20) for gang g, alone.
    bool debug_ai_sell_empty_land(std::size_t g) { return ai_sell_empty_land(g); }
    bool debug_ai_sell_business(std::size_t g) { return ai_sell_business_6918C0(g); }   // task 13
    // Task 41's payroll prune 0x4B4AE0 in isolation.
    void debug_ai_payroll_prune(std::size_t g) { ai_payroll_prune(g); }
    void debug_run_ai_purchases(std::size_t g) {
        if (g >= gangs_.size()) return;
        ai_buy_weapons(g);
        ai_buy_vehicles(g);
    }
    // Test/debug hook: one WeeklyAIThink pass for every AI gang
    // (the rollover's run_weekly_gang_ai, without the FBI engine ahead of it).
    void debug_run_gang_ai() { run_weekly_gang_ai(); }
    // Test hooks: the team commit's export pass on one tile, the anchors, the
    // world stream's raw state (0 = not capturable).
    void debug_export_week_start(std::size_t g, std::uint16_t col, std::uint16_t row) {
        export_week_start(g, col, row);
    }
    bool debug_export_anchor(bool docks, int& col, int& row) const {
        return export_anchor(docks, col, row);
    }
    bool imported_play() const { return rng_->imported_play(); }
    std::uint64_t debug_rng_state() const {
        std::uint64_t st = 0;
        if (!rng_ || !rng_->capture_state(st)) return 0;
        return st;
    }
    // S0: the per-actor draw trace (core/rng/draw_trace.h). Wraps the stream
    // (forwarding every call: the sim is byte-identical on or off); test / investigation only.
    void enable_draw_trace(bool on) { rng_->enable(on); }
    const std::vector<DrawEntry>* draw_trace() const {
        return rng_->enabled() ? &rng_->entries() : nullptr;
    }
    void clear_draw_trace() { rng_->clear(); }
    std::uint8_t debug_planner_crew(OrderKind k) const { return ai_planner_crew(k); }
    // The quota pass 0x6D7080 f.449-f.608 and the staff pay 0x4B4D40 alone.
    std::vector<std::size_t> debug_ai_quota_lieutenants(std::size_t g, std::vector<std::size_t>& pool) {
        return ai_quota_lieutenants(g, pool);
    }
    void debug_ai_staff_pay(std::size_t g) { ai_staff_pay(g); }
    const std::vector<std::size_t>& debug_ai_week_hot(std::size_t g) const { return ai_week_hot_[g < gang_slots() ? g : 0]; }
    // Test/debug hook: the rollover's Buy settle (0x49B700 case 6).
    void debug_settle_week_buys() { settle_week_buys(); }
    void debug_file_week_end_results() { file_week_end_results(); }   // B27, B141
    // Test/debug hook: the human men's weekly order delete.
    void debug_delete_human_week_orders() { delete_human_week_orders(); }
    // Test/debug read: gang g's last AI week, the free men the binding
    // took (0x6D4690's pool count) and the men 0x6D7080's quota made lieutenants
    // of fresh teams. Diagnostic only: not saved, rewritten by every AI week.
    const std::vector<std::size_t>& debug_ai_week_free(std::size_t g) const {
        return ai_week_free_[g < gang_slots() ? g : 0];
    }
    const std::vector<std::size_t>& debug_ai_week_quota(std::size_t g) const {
        return ai_week_quota_[g < gang_slots() ? g : 0];
    }
    // The pool count the recruit wave's gate was given (0x6D4690 v99, hot men included).
    std::size_t debug_ai_week_wave_pool(std::size_t g) const { return ai_week_wave_pool_[g < gang_slots() ? g : 0]; }
    // Test/debug read: gang g's last AI week, each order planted with the type
    // of the task that planted it (0x6751F0's creating GangTask, ecx). Diagnostic
    // only: not saved, rewritten by every AI week.
    struct AiPlantNote {
        Order order;
        std::uint8_t task = 0;
    };
    const std::vector<AiPlantNote>& debug_ai_week_plants(std::size_t g) const {
        return ai_week_plants_[g < gang_slots() ? g : 0];
    }
    // Test hook: a fixture that stages one weekly pass skips the opening plan.
    void debug_skip_opening_plan() { opening_plan_checked_ = true; }
    // WK1: how many times the AI think (0x6D6070's port, run_ai_think) has run on
    // this World (not saved; tests count the weekly plans with it).
    std::uint32_t debug_ai_think_runs() const { return ai_think_runs_; }
    // GAPBOOK: the 0x4D0010 book (accepted targeted Recruits per gang) and its rollover settle.
    PerGang<std::vector<std::uint32_t>>& debug_recruit_wage_reports() {
        return recruit_wage_reports_;
    }
    void debug_settle_recruit_wage_reports() { settle_recruit_wage_reports(); }
    // GAPBOOK: the razed-building text memo (0x668350 / 0x668A30 / 0x6686C0).
    std::size_t debug_razed_text_count() const { return razed_texts_.size(); }
    // 0x6689F0 (thunk 0x401E97): what stood on the cell before it was torn down, "" when nothing is kept.
    std::string razed_name(int fc, int fr) const {
        for (const RazedText& r : razed_texts_)
            if (fc >= 0 && fr >= 0 && r.key == ((static_cast<std::uint32_t>(fc) << 16) | static_cast<std::uint32_t>(fr))) return r.name;
        return {};
    }
    void debug_memo_razed_building(std::size_t master_index) { memo_razed_building(master_index); }
    void debug_prune_razed_texts() { prune_razed_texts(); }
    // WK1: the week planners (run_week_planners), as Begin / the unparked rollover run them.
    void debug_run_week_planners() { run_week_planners(); }
    // The 0x41A1D0 flows alone.
    void debug_run_supply_flows() { run_supply_flows(); }
    // Round 21: 0x41DFA0 on every ledger, alone (the tick runs it after the car lists).
    void debug_ledger_step() { ledger_step_41DFA0(1); }
    void debug_ledger_flush(std::size_t g) { ledger_flush_41FA80(g); }
    // The 0x6DEED0 intel block me holds on rival (rebuilt
    // by every gang-AI think; debug_rebuild_intel runs the builder alone).
    const RivalIntel& intel(std::size_t me, std::size_t rival) const {
        return intel_[me & (kMaxGangs - 1)][rival & (kMaxGangs - 1)];
    }
    void debug_rebuild_intel(std::size_t me, std::size_t rival) {
        ai_rebuild_intel(me, static_cast<int>(rival));
    }
    // Test hooks: the report moves alone, and the classifier
    // on explicit pre-fill takings; set_income_task pins a classified id.
    PerGang<std::array<std::int32_t, 2>> debug_takings_reports() {
        return run_weekly_takings_reports();
    }
    void debug_income_classifier(
        const PerGang<std::array<std::int32_t, 2>>& pre) {
        run_weekly_income_classifier(pre);
    }
    const GangStrategy& debug_strategy(std::size_t g) const { return strategies_[g & (kMaxGangs - 1)]; }
    // The 0x6761B0 scout batch with `slots` idle units of gang g.
    std::vector<Order> debug_plan_scouts(std::size_t g, int nibble, std::size_t slots) {
        std::vector<std::size_t> units(slots, 0);
        std::vector<int> per_unit(slots, 0);
        std::vector<CapturedOrder> planned;
        std::size_t u = 0;
        ai_plan_scouts(g, nibble, units, u, planned, per_unit);
        std::vector<Order> out;
        for (const CapturedOrder& c : planned) out.push_back(c.order);
        return out;
    }
    int debug_setup_host_kind(std::size_t g, int ill, std::uint32_t col, std::uint32_t row, IRng& rng) const {
        const Cell* c = grid_ ? grid_->at(col, row) : nullptr;
        return c ? ai_setup_host_kind(g, ill, *c, rng) : -1;
    }
    void debug_run_city_list_weeklies() { run_city_list_weeklies(); }
    void debug_clear_scout_marks() {
        for (OrderArea& a : all_gangs(ai_scout_marks_)) a.clear_all();
    }
    bool debug_ai_scatter_point(int& col, int& row, int r) { return ai_scatter_point(col, row, r); }
    void debug_set_income_task(std::size_t me, std::size_t rival, int task) {
        intel_[me & (kMaxGangs - 1)][rival & (kMaxGangs - 1)].income_task = task;
    }
    // Test/debug hook: one weekly population upkeep pass.
    void debug_run_weekly_population() { run_weekly_population(); }
    int debug_run_officials_top_up() { return run_officials_top_up(); }
    void debug_run_officials_caseload_reset() { run_officials_caseload_reset(); }
    std::uint32_t debug_person_id_counter() const { return person_id_counter_; }
    NameRoller& debug_names_roller() { return names_roller_; }
    PersonInitCtx debug_person_init_ctx() { return person_init_ctx(); }
    void debug_freeze_legacy_identities() { freeze_legacy_identities(); }   // W51L21C pin
    void debug_weekly_order_flag_mask() { weekly_order_flag_mask(); }
    // P3: the AI's specialist hire on its own (Recruit Lawyer 0x676D60 / Recruit Accountant
    // 0x6768D0; ai_recruit_specialist), then the batch's scan when no hire.
    void debug_ai_recruit_specialist(std::size_t g, std::uint8_t tag) {
        int dear = 0;
        if (ai_recruit_specialist(g, tag, &dear) == 2) return;
        std::vector<Order> batch;
        if (grid_) {
            movement_.set_grid(&*grid_);
            civilians_.set_grid(&*grid_);
        }
        ai_specialist_batch(g, tag, batch, nullptr);
    }
    int debug_ai_recruit_specialist_ret(std::size_t g, std::uint8_t tag, int* dear_value) {
        return ai_recruit_specialist(g, tag, dear_value);
    }
    // Test/debug hook: the 0x609CF0 site gate, no draw.
    bool debug_site_has_door(int fc, int fr) {
        if (grid_) civilians_.set_grid(&*grid_);
        return civilians_.site_gate(fc, fr, movement_, nullptr);
    }
    // Test hook: 0x584940's phase-1 gate on a raid site, its draw included.
    bool debug_raid_site_ok(int col, int row) const {
        RaidSquad sq;
        sq.target_col = static_cast<std::uint16_t>(col);
        sq.target_row = static_cast<std::uint16_t>(row);
        return raid_site_ok(sq);
    }
    // Front-end sandbox knobs (Game Options page, sub_654C50 path): applied by
    // the app AFTER load() — the scenario boot itself always resets to 100%.
    // Retail keeps ONE strength byte (city+0xA04) for the legal
    // (0x627A20) and illegal (0x6ED5C0) income, the warehouse lane and the
    // type-2 quote — the knob writes the live table copy too.
    void set_economy_strength(int pct) {
        economy_strength_ = pct;
        if (econ_state_) econ_state_->strength_pct = pct;
    }
    int economy_strength() const { return economy_strength_; }
    // ---- scenario/victory lane ----------------------------------------------
    // Menu Opponents 0..3 (Passive/Normal/Aggressive/Random) -> the section-25
    // blob byte +21 the AI systems consume (recruit caps/pool cull, succession
    // profile bands). The original copies the menu options record over the
    // blob at every scenario start, so the app applies
    // this AFTER load(), mirroring set_economy_strength. Value 3 (Random)
    // stays 3: each consumer rolls its own band (the ctor-profile model).
    void set_opponents_ai(int v) {
        victory_.opponents_ai = v < 0 ? 0 : v > 3 ? 3 : v;
    }
    int opponents_ai() const { return victory_.opponents_ai; }
    // Short-Game/menu victory override (page 8: gametype 1/2/3 +
    // targets -> VictoryInfo): applied AFTER load() like the
    // knobs above. Also the test surface for the type 1/2/3 win/lose branches.
    void set_victory(const VictoryInfo& v) { victory_ = v; }
    // ---- end scenario/victory lane -------------------------------------------
    // The watch window's write of person +0x84 bit 0x800000.
    // on: SetTarget 0x4A91C0 sets it on a class 27..31 man (tag 0x1B..0x1F) of an AI
    // gang (0x407AF4) that is not the local gang, in single player. off: the window's
    // 0x4A8C90 clears it on a gang person (0x712D30: class 26..31). False when nothing
    // changed.
    bool set_watch_scatter(std::size_t idx, bool on) {
        auto& all = entities_.all_mutable();
        if (idx >= all.size()) return false;
        Entity& e = all[idx];
        if (e.kind != EntityKind::Person) return false;
        if (on) {
            if (e.raw_tag < 0x1B || e.raw_tag > 0x1F) return false;
            if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs_.size()) return false;
            if (gangs_[static_cast<std::size_t>(e.gang)].human) return false;
        } else if (e.raw_tag < 26 || e.raw_tag > 31) {
            return false;
        }
        if (e.watch_scatter == on) return false;
        e.watch_scatter = on;
        return true;
    }
    // New Game page: rename the human gang's leader.
    void set_human_gang_name(const std::string& name, int gang = -1) {
        if (human_gang(gang)) {
            gangs_[static_cast<std::size_t>(gang)].name = name;
            return;
        }
        for (GangDef& g : gangs_)
            if (g.human) { g.name = name; break; }
    }
    // The host is German (dword_902860 == 7); the app layer reads it, the sim never.
    void set_host_german(bool g) { fire_.set_host_german(g); }
    bool host_german() const { return fire_.host_german(); }
    // Test/debug hook: run N raw sim ticks (orders + movement, no week rollover).
    void debug_run_ticks(int n);
    // Weekly fire passes for tests that drive the rollover manually.
    void debug_run_fire_week() {
        // ---- fire system ----
        FireContext fc;
        fc.grid = grid_ ? &*grid_ : nullptr;
        fc.entities = &entities_;
        fc.econ = econ_state_ ? &*econ_state_ : nullptr;
        fc.economy = economy_ ? &*economy_ : nullptr;
        fc.justice = &justice_;
        fc.gangs = &gangs_;
        fc.telemetry = &telemetry_;
        fc.before_raze = [this](std::size_t i) { memo_razed_building(i); };
        fire_.weekly_pre_works(fc, *rng_);
        if (grid_) weekly_works_pass(*grid_, gangs_, nullptr, &entities_);
        fire_.weekly_ruins_mark(fc);   // 0x527640's state-3 arm, then the raze
        fire_.weekly_ruins_raze(fc);
        fire_.weekly_post_works(fc, *rng_);
        // ---- end fire system ----
    }

    // Movement wiring (app supplies the data-side tables; core owns the system).
    void set_actions_table(const data::ActionsTable* t) {
        actions_table_ = t;
        movement_.set_actions(t);
    }
    // Combat tables for the kill/shoot executors (app-loaded XTX).
    void set_combat_tables(const data::HitDamageTables* t) { combat_tables_ = t; }
    // Crime table for the justice pipeline (suspicion/sentence/investigation)
    // and the order executors' Crime-table waits (the collect
    // sweep's CrimeTime[7]).
    void set_crime_table(const data::CrimeTable* t) {
        crime_table_ = t;
        justice_.set_crime_table(t);
        orders_.set_crime_table(t);
        meetings_.set_crime_table(t);   // U7: the crew prune (0x522EA0)
        // A custom game's week. The clock counts two units for each unit of order time (0x654C50
        // 720000 and 12000; a tick is 30).
        if (const int week = week_time(); week != week_time_) {
            week_time_ = week;
            ticks_per_week_ = 2u * static_cast<std::uint32_t>(week);
        }
    }
    // The whole week in the units of the order times, city+0x86E8.
    int week_time() const { return crime_table_ ? crime_table_->week() : data::CrimeTable::kWeek; }
    // Data\Constants.txt service (0x72AED0's 138 globals): population targets,
    // election gates/costs, bribe quotes, hire-pool attitude rolls, court
    // verdict multipliers. Consumers fall back to the stock values when absent.
    void set_constants(const data::GameConstants* c) {
        constants_ = c;
        justice_.set_constants(c);
    }
    const data::GameConstants* constants() const { return constants_; }
    // The custom game this world plays, null for a normal one. Set before a load, which reads it and
    // leaves it; a save holds it. The tables above may point into it, so the world keeps it alive.
    void set_custom(std::shared_ptr<const CustomTables> c) { custom_ = std::move(c); }
    const CustomGame* custom_game() const { return custom_ ? &custom_->game : nullptr; }
    // A setting of this game, or `stock` in a normal one.
    std::int32_t custom_value(Rule id, std::int32_t stock) const { return custom_ ? custom_->game.rules.get(id) : stock; }
    // What wages and weapons cost here, in percent of the original's.
    int wage_percent() const { return custom_value(Rule::Wages, 100); }
    int arms_percent() const { return custom_value(Rule::ArmsPrices, 100); }
    // A custom match on a ready-made map: a bit for each gang a person plays, so that load gives those the
    // player's money and the others the rivals'. 0 = the map's own player.
    void set_custom_players(std::uint8_t mask) { custom_players_ = mask; }
    // Business Suspicion.txt (150 legal kinds x 15 illegal types cover-quality
    // matrix, city-ctor load @0x651936): 0 = no cover, 1 = plausible front,
    // 2 = perfect front. Drives premises_suspicion() below.
    void set_suspicion_table(const data::IntTable* t) { suspicion_table_ = t; }
    // generation/combat tables (§9; app-loaded XTX):
    // Cart.xtx melee reactions, Character Generation.xtx archetype skill
    // rolls, Hoods.xtx predefined named hoods.
    void set_cart_table(const data::CartTable* t) { cart_table_ = t; }
    // The goal-13 exchange, on whenever both tables are loaded; off is
    // the tests' way to the one-roll path (OrderSystem::set_close_combat).
    void set_close_combat(bool on) { orders_.set_close_combat(on); }
    bool close_combat() const { return orders_.close_combat(); }
    void debug_stage_fight(std::size_t att, std::size_t def, std::uint32_t def_word) {
        orders_.debug_stage_bout(att, def, def_word, movement_, *rng_);
    }
    // Pins (lane w51left): a lone goal-13 record on i, and one goal-13 update of i.
    void debug_stage_lone_fight(std::size_t i, std::uint32_t word) {
        orders_.debug_stage_lone_bout(i, word, movement_, *rng_);
    }
    void debug_fight_update(std::size_t i) { orders_.debug_bout_update(i, movement_, *rng_); }
    // carry r14 pins: 0x466240 on i against an opponent word, and the goal-13 pop.
    bool debug_fight_sidestep(std::size_t i, std::uint32_t opp_word) {
        return orders_.debug_bout_sidestep(i, opp_word, movement_, *rng_);
    }
    void debug_fight_pop(std::size_t i) { orders_.debug_bout_pop(i, movement_, *rng_); }
    void debug_fight_notify19(std::size_t i) { orders_.debug_bout_notify19(i, movement_, *rng_); }
    // A pins: the person's vt+0xB8 (0x4E1C90 for 28 / 31, else 0x5DE580).
    void debug_beaten_react(std::size_t i) { orders_.debug_beaten_react(i, movement_, *rng_); }
    // C / D pins: target.vt+0xA8(attacker) as the Assault calls it.
    int debug_bout_target_reacts(std::size_t target, std::size_t attacker) {
        return orders_.bout_target_reacts(target, attacker, movement_, *rng_);
    }
    void set_chargen_table(const data::CharGenTable* t) { chargen_table_ = t; }
    void set_hoods_table(const data::HoodsTable* t) { hoods_table_ = t; }
    const data::HoodsTable* hoods_table() const { return hoods_table_; }
    // The 40 predefined-hood used flags (Hoods.xtx +0x00 runtime byte; the
    // save section-4 hood_used round-trip — seeded at scenario load, marked
    // by hires, serialized in the GOCS v26 tail).
    const std::array<std::uint8_t, 40>& hoods_used() const {
        return hoods_used_;
    }
    // ---- the paper's +1260 milestone lead ------------------------
    // 0x596640 runs MOBSTER TAKES CONTROL (0x59BE10), the wealth ladder
    // (0x59C1B0), the weekly-take ladder (0x59C6B0) and the army ladder
    // (0x59CB10) in that order, each only while the front-page lead slot
    // (+15336 headline / +15340 sub-line / +15308 photo subject) is empty;
    // each latches the newly crossed tiers into gang+1260 and prints the gang
    // with the highest. Built once per rollover; the app's front page reads
    // it (an empty headline = none of these fired this week).
    // The event-book generators run AHEAD of the milestones in
    // 0x596640 order: BROKE! 0x59D0B0 over the cat-20 records, LOCAL
    // WARLORD DEAD! 0x59CE50 over cat 19 (a successor seizes the empire),
    // LOCAL WARLORD DEAD! 0x59A510 over the cat-6 deaths of a gang command
    // (record byte0 bit 7). LUCKY'S IN TOWN! 0x59BAF0 then reads the four
    // recruit lists in run_weekly_news_milestones.
    struct NewsLead {
        std::string headline;               // +15336
        std::string subline;                // +15340
        std::uint32_t subject_index1 = 0;   // +15308: the boss (photo)
        // A photo subject that was a rolled recruitment-pool candidate
        // had no entity: its name keyed the PERSONNEL portrait seed.
        // LUCKY'S IN TOWN! names the listed person by index, so the
        // sim no longer writes this; the field stays (GOCS v53 tail).
        std::string subject_name;
        std::uint32_t week = 0;
        // VICTIMS OF HATE! 0x59D310 only: the first eight cat-6 records'
        // portraits (+15348.. / their subjects +15380..), index1 each.
        std::vector<std::uint32_t> photos;
        bool empty() const { return headline.empty(); }
    };
    const NewsLead& news_lead() const { return news_lead_; }
    // The two generators 0x596640 runs AFTER the app-side
    // campaign / race / MAYOR SLAMS block — VICTIMS OF HATE! 0x59D310
    // (@0x596FB0: >= 8 cat-6 records and an empty slot) and the era
    // fallback 0x59D4A0 (@0x597E65: an empty slot) — built only when
    // news_lead() is empty. The front page takes it only when its own
    // retail generators between the two runs left the slot empty too.
    const NewsLead& news_late_lead() const { return news_late_lead_; }
    // 0x59D4A0's text for a paper built at `week` (city+0x2594): week 0 =
    // GANG WARFARE COMES TO TOWN!; otherwise one of eight era stories.
    // Retail picks with the CRT `rand() & 7`: draws it on the sim
    // stream at the rollover (news_late_lead() then carries the story);
    // this week-hash pick only serves a paper with no rollover behind it.
    static NewsLead news_era_lead(std::uint32_t week);
    // 0x59D4A0's text for pick 0..7 (`rand() & 7`), week != 0.
    static NewsLead news_era_story(std::uint32_t week, std::uint32_t pick);
    // The paper's week digest, rolled at the end of every rollover
    // and rebased at every load / session build (the only feed: the app and
    // the session tick read this one).
    const NewsDigest& news_digest() const { return news_digest_.digest(); }
    // 0x596640's lead slot +0x3BE8 is still empty when the era
    // fallback's turn comes (@0x597E65): no election result, milestone
    // lead, campaign pair, race begin, ROTTEN TO THE CORE!, MAYOR SLAMS THE
    // MOB or VICTIMS OF HATE! claimed it.
    bool news_front_slot_free() const;
    // The front page's lead-slot ladder in 0x596640's program
    // order (the one composer: headline, sub-line, photo subject, photo
    // grid). Pure; `d` is a digest, normally news_digest().
    NewsLead compose_front_page(const NewsDigest& d) const;
    // The selection the rollover made, frozen for the printed week
    // (retail builds the paper once, at 0x596640; GOCS v55 tail). Empty =
    // no rollover stored one (the opening paper, a pre-v55 load): the paper
    // composes from the digest instead.
    const NewsLead& news_front_page() const { return news_front_page_; }
    // 0x599520's trigger + target: -2 no declaration, -1 a story with no
    // named gang (strict argmax of the mayor hostility channel), else g.
    int news_crackdown_target() const;
    // 0x59B9C0: the lawyers' employed-police books summed, > 100.
    bool news_fbi_dismissal() const;
    // The first gang (city[127+g] order) with a type-15 / type-17 record
    // this week, or -1.
    static int news_camp_lead_gang(const NewsDigest& d);
    // The paper's person name: the designated boss's gang-derived identity,
    // else `"nick" surname` from retail's getters (T1; person_name_parts).
    std::string news_person_nick_sur(std::size_t ent_idx) const;
    // / (8): a lieutenant's allocated area, his +0x164 BitGrid
    // over the blocks (0x756FE0's mask-8 tint; GOCS v55 tail). Null = none.
    const std::vector<std::uint8_t>* lieutenant_area(std::uint32_t index1) const;
    // 0x755FF0's +0x200 & 8 arm over a block rect: toggle, skipping blocks
    // in another lieutenant's grid (@0x7561BD) and blocks unknown to the
    // gang (block+106+g == 0). Returns the blocks toggled.
    int toggle_lieutenant_area(std::uint32_t index1, int bc0, int br0, int bc1,
                               int br1);
    // 0x5954E0's L2 line (R7 settled: vt+252 = 0x526A40 reads the
    // Economics.xtx row's five name columns: 0 "A X", 1 "the X", 2 "at the
    // X", 3 "of the X", 4 "on the X"). Empty off a lot.
    std::string news_context_line(int fine_col, int fine_row, int style) const;
    // 0x5955D0 0x5954E0 the redirect of an unknown type-2 cell to its
    // link tile; and 0x596640 L1022's direct vt+0xFC (no redirect).
    bool news_redirect_point(int& fc, int& fr) const;
    std::string news_cell_name(int fine_col, int fine_row, int style) const;
    // 0x595F70 the crime text ("crimes against the community" for
    // a null crime and every unlisted kind).
    std::string news_crime_text(const CrimeEvent* crime) const;
    // The lawyer page's Legal Proceedings list for gang g (0x6C6D00 + 0x6C70A0): the
    // police docket, then the F.B.I. docket, then the court list (core/sim/news_sections).
    std::vector<LegalNode> lawyer_legal_nodes(std::size_t g) const;
    // 0x596160, the crime text of a Legal Proceedings line (no L1 suffix, no null check).
    std::string lawyer_crime_text(const CrimeEvent* crime) const;
    // 0x595CC0 on a person (entity index + 1): `First `Nick' Last` for classes 26-31,
    // else `First Last`; with_nick = false is the pager rows' "%s %s" (0x6C8570, first + surname).
    std::string lawyer_person_name(std::uint32_t index1, bool with_nick = true) const;
    // The closed week's rows c + d (Law cat 2, ahead of g / l) and
    // k (Crimes cat 1), built at the rollover (GOCS v55).
    const std::vector<std::string>& news_law_lines() const {
        const SeatPaper* p = local_paper();
        return p ? p->law : news_law_lines_;
    }
    const std::vector<std::string>& news_crime_lines() const {
        const SeatPaper* p = local_paper();
        return p ? p->crime : news_crime_lines_;
    }
    // The closed week's press records + the row-o press-office
    // mask (0x596640): blocks in the 11x11 window of a block whose
    // centre is a type-7 lot run by a gang other than the human's (0x411E80)
    // print no bid / set-up stories.
    const std::vector<OrderSystem::NewsEvent>& news_closed_events() const {
        return orders_.news_closed_events();
    }
    bool news_press_masked(int fine_col, int fine_row) const;
    void rebase_news_digest() const { news_digest_.rebase(*this); }
    // (rows b + h): the closed week's
    // Deaths section (Press_AddNewsItem cat 6) as 0x596640 prints it — the
    // header "The following people lost their lives in the previous week",
    // then 0x59A510 per type-6 record, gang commands first (pass 1, record
    // byte0 bit 7), then everyone else (pass 2). Built at the rollover from
    // the week's death book (core/sim/news_sections.cpp); the book itself
    // is cleared weekly (retail 0x437D70, at Begin). GOCS v42.
    const std::vector<std::string>& news_death_lines() const {
        const SeatPaper* p = local_paper();
        return p ? p->death : news_death_lines_;
    }
    // The weekly top-6 most-wanted table city+0x1E4 (core/sim/
    // top_six.*), rebuilt at rollover step 39 (0x5C4C20); the live slots in
    // rank order (index1 each) as 0x6635D0 leaves them. GOCS v50.
    std::vector<std::uint32_t> top_six() const {
        return top_six_live(top_six_, entities_.all());
    }
    const TopSix& top_six_table() const { return top_six_; }
    void rebuild_top_six();
    // The 0x596490 recase (lower every capital but a word's first; the
    // leading word keeps its capital only when its first two chars are
    // capitals; word breaks are space . , -) and the 0x5955D0 location L1
    // (the street composer, recased, a leading "the " -> "at the ").
    static std::string news_recase(std::string s);
    std::string news_location_l1(int fine_col, int fine_row) const;
    std::string news_chief_name(std::int32_t roll) const;   // j
    // The persons embedded in the mayor org and the F.B.I. department
    // (city[169]+72, city[168]+72; rows 0x4FE990). Authored in section 5's
    // tail and section 10's head walk, rolled at citygen. Their names go through the
    // one getter every person uses (vt+0x70 / +0x74 = 0x5A3A10 / 0x5A3A40 over
    // Names.dat, 0x58DEC0). `bribed` is +0x24 bits 16-19 per gang (0x5A3B50, 0x5A3C10).
    // The police force's embedded person (city+0x29C + 0x48, class 33) is the
    // third, kOfficialPoliceChief. His identity is chief_person_ (GOCS v191); his `bribed` is
    // PoliceChief::bribed (the +0x24 bits 16-19 the kind-41 bribe's vt+0x34 0x5A3B50 writes and
    // the Clipboard's vt+0x3C 0x5A3C10 reads), filled into the copy official_person returns.
    // face_bits / sprite_row are his +0x24 face word and +0x0C appearance row (the chief only).
    struct OfficialPerson {
        std::uint16_t ethnic = 0, first = 0, second = 0;
        std::uint8_t female = 0;
        std::uint8_t bribed = 0;
        std::uint32_t face_bits = 0;
        std::uint16_t sprite_row = 0;
    };
    static constexpr int kOfficialMayor = 0, kOfficialFbiHead = 1, kOfficialPoliceChief = 2;
    OfficialPerson official_person(int which) const {
        if (which == kOfficialPoliceChief) {
            OfficialPerson p = chief_person_;
            p.bribed = chief_.bribed;
            return p;
        }
        return official_persons_[which == kOfficialMayor ? 0u : 1u];
    }
    // The mayor of the city's first day, whoever sits in City Hall now: he has no entity of his own, and in the week
    // after he lost his office the lawyer's Election Campaign report still shows him (0x4BD310 keeps his pointer in
    // the race record until the next refresh 0x4BD090).
    const OfficialPerson& first_mayor() const { return first_mayor_; }
    // false when the pools are not loaded.
    bool official_name(int which, std::string& first, std::string& surname) const;
    void debug_set_official_bribed(int which, std::uint8_t mask) {
        if (which == kOfficialPoliceChief) chief_.bribed = mask;
        else official_persons_[which == kOfficialMayor ? 0u : 1u].bribed = mask;
    }
    // Where he stands; col -1 in a generated city, which carries no section 2. The chief's is the
    // Police HQ post city+9200 (0x56D040 @0x56D0DC SetPos), JusticeSystem::chief_post(0).
    struct OfficialPost { int col = -1, row = -1; std::uint8_t sub_x = 48, sub_y = 48; };
    OfficialPost official_post(int which) const {
        if (which == kOfficialPoliceChief) {
            const auto& cp = justice_.chief_post(0);
            return {cp.col, cp.row, static_cast<std::uint8_t>(cp.sub_x),
                    static_cast<std::uint8_t>(cp.sub_y)};
        }
        return official_post_[which == kOfficialMayor ? 0u : 1u];
    }
    CivicMoods civic_moods() const;   // Empty without Fix original bugs
    // The Courthouse post (city+9218): section 2's fourth Pos6 of the bank, or the
    // generator's door; col -1 when neither is known.
    OfficialPost courthouse_post() const { return courthouse_post_; }
    // (lane police2): the mayor person's home +0x3E / +0x3F, the kind-41 bribe's
    // dest (0x75F940 phase 0); col -1 when none is known.
    void mayor_home(int& col, int& row) const;
    // (lane police2): the consenting squad's investigation drop (0x74A090).
    void employ_police_drop(std::size_t lawyer, std::size_t head);
    void replace_chief(int which);                          // 0 police, 1 F.B.I.
    // The generators' person name: "%s `%s' %s" for the gang types
    // 28/29/31 and the command (0x43AB60 detail+0xC bit 0x8000), else
    // "%s %s" (0x59A510). T1: the triple is retail's getters (vt+0x70 / +0x74 and
    // the nickname nicks[+0x70]); the forename stands in for the nickname only without one.
    std::string news_person_name(std::uint32_t index1) const;
    // The retail "%s %s" of 0x596640 row m (0x597171-0x597197): vt+0x70(15) and
    // vt+0x74(15), a literal space even when the surname is empty.
    std::string news_person_name_plain(std::uint32_t index1) const;
    // City Hall's own person (game+0x2A4 + 0x48), first name and surname. The city's first mayor is the one person
    // the paper names who has no index1.
    std::string city_hall_name() const;
    // The class-24 (priest) record on the city +0x4 list: the one predicate the
    // 0x4692D0 spread (0x660B70), the drift walk and the paper's row m (0x596FEF) all use.
    static bool is_class24_record(const Entity& e) {
        return e.kind == EntityKind::Building && e.raw_tag == 24 && e.alive;
    }
    // City[127+g]'s printed name (the campaign / poll stories): the
    // command's news_person_name, else the gang name.
    std::string news_command_display_name(std::size_t g) const;
    std::uint32_t news_latch(std::size_t g) const {
        return g < gang_slots() ? news_latch_[g] : 0;
    }
    // Test/debug hook: pre-latch milestone bits (isolate one generator).
    void debug_set_news_latch(std::size_t g, std::uint32_t bits) {
        if (g < gang_slots()) news_latch_[g] = bits;
    }
    // Test/debug hook: a person dies by `cause` (0 explosion /
    // 1 fire / 2 other) through the same count_kill the death sites use.
    void debug_kill_person(std::uint32_t index1, std::uint8_t cause) {
        auto& all = entities_.all_mutable();
        if (index1 == 0 || index1 > all.size() || !all[index1 - 1].alive)
            return;
        all[index1 - 1].alive = false;
        all[index1 - 1].action = 13;
        telemetry_.count_kill(index1, cause, all[index1 - 1].fine_col,
                              all[index1 - 1].fine_row);
    }
    // Test/debug hooks: one order-system tick, a raw armory write,
    // the dispatch arming and the death gun sweep.
    void debug_tick_orders() {
        reanchor_systems();
        orders_.set_person_update(true);   // S32: one call = one person update
        orders_.tick(movement_, entities_, *rng_, 1);
    }
    void debug_set_armory(std::size_t g, int slot, std::int32_t v) {
        if (slot >= 0 && slot < kArmorySlots &&
            armories_.size() >= (g + 1) * kArmorySlots)
            armories_[g * kArmorySlots + static_cast<std::size_t>(slot)] = v;
    }
    void debug_arm_dispatched(std::size_t g,
                              const std::vector<CapturedOrder>& planned) {
        arm_dispatched_members(g, planned);
    }
    // The last 0x6DBFE0 hand-out of gang g (not saved; the soak's rule pin):
    // the node count, the guns counted (10 / 3 / 1 / 2 / 9 locals), the top-scored node (the
    // list's last after the ascending sort) and the code it took.
    struct AiArmProbe {
        std::uint32_t week = 0;
        std::size_t nodes = 0;
        long long long_guns = 0;   // the 10 / 3 / 1 / 2 counts
        long long pistols = 0;     // the 9 count
        int top_score = 0;
        std::uint8_t top_code = 0;
        bool valid = false;
    };
    const AiArmProbe& debug_last_ai_arming(std::size_t g) const { return arm_probe_[g & (kMaxGangs - 1)]; }
    // The Die's gun destruction for one man (entity index + 1); the tests stage the death
    // flags themselves and call this where the old sweep ran.
    void debug_die_weapon(std::uint32_t index1) { die_weapon(index1 - 1); }
    // Test/debug hook: the 0x460300 person weekly pass alone.
    void debug_run_weekly_person_upkeep() { run_weekly_person_upkeep(); }
    void debug_run_weekly_election() { run_weekly_election(); }
    void debug_election_begin_race() { election_begin_race(false); }     // pins
    void debug_election_resolve() { election_resolve(); }                // pins
    void debug_release_gang_member(std::size_t i) { release_gang_member(i, true); }
    std::uint32_t debug_election_draw_official() { return election_draw_official(); }
    std::uint32_t debug_mint_official(bool drafted) { return mint_official(drafted); }
    void debug_set_fbi_suspicion(std::size_t g, int v) {
        gangs_[g].fbi_suspicion = static_cast<std::int16_t>(v);
    }
    void debug_set_reset_reach(std::size_t i, std::uint8_t n) {
        if (reset_reach_.size() <= i) reset_reach_.resize(i + 1, 0);
        reset_reach_[i] = n;
    }
    void debug_police_force_blend() { police_force_toward_chief(); }
    // 0x5A4400 on election principal `slot` (1 = A, 2 = B) toward gang k.
    int election_principal_res(int slot, std::size_t k) const;
    void debug_run_weekly_entity_sweep() { run_weekly_entity_sweep(); }
    void debug_drain_body_tiles() { drain_body_tiles(); }
    void debug_week_cleanup_bodies() { week_cleanup_bodies(); }   // B
    // Test hook (B): a live person drops dead where he stands and his fall
    // ends at once as a 0x5D2740 death's (the body listed on its cell, his marker made).
    bool debug_drop_body(std::uint32_t index1) {
        auto& all = entities_.all_mutable();
        if (index1 == 0 || index1 > all.size() || !all[index1 - 1].alive) return false;
        movement_.cancel_goto(index1 - 1);
        all[index1 - 1].alive = false;
        all[index1 - 1].falling = false;
        all[index1 - 1].action = 13;
        movement_.body_fall_end(all, index1 - 1, true, *rng_);
        return all[index1 - 1].marker1 != 0;
    }
    // Test/debug hook: the rollover's week step + the paper.
    void debug_news_at_rollover() {
        ++week_;
        run_weekly_news_milestones();
        run_weekly_news_deaths();
    }
    // Test/debug hook: the rollover's closing paper step alone.
    void debug_close_front_page() { close_front_page(); }
    void debug_go_straight_effects(std::size_t g) { go_straight_effects(g); }   // gapai test hook
    // QA hook: the late lead as a rollover builds it (the
    // --dump-clipboard newsphotos stage's VICTIMS OF HATE!).
    void debug_set_news_late_lead(const NewsLead& l) { news_late_lead_ = l; }
    // ---- the HoF scorer feeds (0x667DA0 inputs) --------------------
    // The crime composite is `+1248 + +1264 + +1268` = the
    // weekly HIGH-WATER of legal + illegal income (raised at the finance
    // core's tail) + the CURRENT week's two lanes. Retail zeroes
    // the +0x4F0..+0x510 block every week (0x6D6860 @0x6D6AA2 / 0x6D6070
    // @0x6D624A, both run from the post-rollover driver 0x7669D0
    // E1 corrected), so there is no lifetime sum; the recode's live ledger
    // is that current week (seeded from the s6-9 ledger rows on a retail
    // import, which therefore count once, not twice).
    std::int64_t hof_crime_composite(std::size_t g) const {
        if (g >= gang_slots()) return 0;
        std::int64_t v = hof_base_[g][4];
        if (g < gangs_.size())
            v += gangs_[g].ledger.legal_income +
                 gangs_[g].ledger.illegal_income;
        return v;
    }
    // Kills = the authored +1232 base, as retail: (the user's ruling
    // 2026-11-27) - the gang command's +0x4D0 has no in-play writer (ctor
    // 0x6CAB20 @0x6CB39D, the stream loads 0x4474A0 @0x44770D / 0x6CCD60 @0x6CCF61 and the
    // HoF read 0x667DA0 @0x6680A4 only), so the recode's session credit is gone.
    std::int32_t hof_kills(std::size_t g) const {
        if (g >= gang_slots()) return 0;
        return hof_base_[g][0];
    }
    // The +1236/+1240/+1244 fields the scorer ADDS to the live metrics —
    // weekly HIGH-WATER marks (blocks / members / wealth rating,
    // raised at the finance core's tail; seeded from the authored s6-9
    // record, persisted in the GOCS v28 tail (b)). +1248 (the crime one)
    // rides hof_crime_composite above.
    std::int32_t hof_base_blocks(std::size_t g) const {
        return g < gang_slots() ? hof_base_[g][1] : 0;
    }
    std::int32_t hof_base_members(std::size_t g) const {
        return g < gang_slots() ? hof_base_[g][2] : 0;
    }
    std::int32_t hof_base_wealth(std::size_t g) const {
        return g < gang_slots() ? hof_base_[g][3] : 0;
    }
    // Career stamp — the retail gang ctor's GetTickCount id
    // (cmd+2084, serialized verbatim; row 34): the HoF writer's
    // same-person dedupe key. Core keeps it ZERO (fresh boots stay
    // deterministic — the two-boot hash probes); the APP stamps a
    // wall-clock id per career and the GOCS v26 tail round-trips it, so
    // a resumed save keeps updating ITS row while a new career inserts.
    std::uint32_t career_stamp() const { return career_stamp_; }
    void set_career_stamp(std::uint32_t s) { career_stamp_ = s; }
    // Premises base suspicion (IllegalPremises_SetBaseSuspicion 0x6EC950) off the
    // resolved front cell `host` (+0x56 / +0x58 after 0x5C4610): the Crime row's suspicion
    // byte (crimeRow(ill_type); 10 stands in without Crime.xtx) times 0x6EC950's arm
    // (core::premises_suspicion_multiplier: a type-3 front with no works takes its Business
    // Suspicion cover x4 / x2 / x1; a type-9 front with no works x2 on ill 0/3/4/5/7/9;
    // under works, any other type x4), as a byte. aligned
    // with 0x6EC950 on the type-3-under-works, type-9 and type-5 / other arms. `prior` is
    // returned when no arm writes (a cover byte other than 0 / 1 / 2).
    int premises_suspicion(const Cell& host, int ill_type, std::uint8_t prior = 0) const;
    // 0x5C4610 (thunk 0x408AEE) on a fine point: a type-3 / type-9 part cell answers its
    // master (vt+0x11C); any other cell, itself. Null off the map.
    const Cell* premises_front_cell(std::uint16_t col, std::uint16_t row,
                                    std::uint16_t* out_col = nullptr,
                                    std::uint16_t* out_row = nullptr) const;
    // Names.dat pools (loader 0x58DB50): civilian owner display names.
    void set_names(const data::NamesDat* n) {
        names_ = n;
        names_roller_ = NameRoller(n);   // The session name grids (city+0x1210)
    }
    // The pools this game plays with (a custom game may bring its own); null in a table-less fixture.
    const data::NamesDat* names() const { return names_; }

    // ---- universal ownership (05_economy §2/§3) ------------
    // Every business/building cell resolves to an owner: the running gang
    // (HQ buildings, bought/built businesses, premises hosts), the city
    // (municipal), or a civilian owner person — the tag-15 occupier whose
    // 4 per-gang attitude stats live on the cell (occ_hostility/occ_fear).
    struct OwnerInfo {
        enum class Kind : std::uint8_t { None, Civilian, Gang, City } kind =
            Kind::None;
        int gang = -1;         // Kind::Gang: gangs() index
        std::string name;      // display name (owner person / gang / the city)
        // Civilian owners: attitude toward `toward_gang` — the extortion
        // resistance channel ((hostility - fear + 256) >> 1; 128 = neutral).
        int resistance = 128;
    };
    OwnerInfo owner_at(int fine_col, int fine_row, int toward_gang = -1) const;
    // B02: the shopkeeper of a master cell as the person he is in the original (class 15, his shop his home);
    // nothing where nobody keeps it or he is not on record.
    std::optional<Entity> keeper_person(const Cell& master) const;
    JusticeSystem& justice() { return justice_; }
    const JusticeSystem& justice() const { return justice_; }
    // The tag-15 keepers' witness machinery (core/police/witness.h).
    WitnessSystem& witnesses() { return witnesses_; }
    const WitnessSystem& witnesses() const { return witnesses_; }
    // Economics.xtx rows (guard/patrol/post quota columns +0x47..+0x4A and
    // +0x80 for the police roster formers). Optional: without it the
    // formers fall back to the civic-station defaults.
    void set_economics_table(const data::EconomicsTable* t) {
        economics_ = t;
    }
    const data::EconomicsTable* economics_table() const { return economics_; }
    // Illegal Economics.xtx (the type-2 cell's five grammar columns, 0x526A40).
    // Optional; without it the old mechanical forms print.
    void set_illegal_economics_table(const data::IllegalEconomicsTable* t) {
        illegal_economics_ = t;
    }
    // Police roster head-counts (the 0x61C550 debug page lines):
    // guarding / patrolling / investigating / on backup / station posts.
    struct PoliceRosterCounts {
        int guard = 0;
        int patrol = 0;
        int investigation = 0;
        int backup = 0;
        int posts = 0;
    };
    PoliceRosterCounts police_roster_counts() const;
    MeetingSystem& meetings() { return meetings_; }
    const MeetingSystem& meetings() const { return meetings_; }
    // Live police raid squads (machine; world.cpp owns the
    // execute step). Read surface for the UI/tests, like meetings().
    const PoliceRaidSquads& raid_squads() const { return raid_squads_; }
    // A: the department's squad lists + pool.
    PoliceSquads& police_squads() { return police_squads_; }
    // Lane squads r17: the F.B.I. detail's escort car per officer (index + 1 -> car index + 1).
    const std::map<std::uint32_t, std::uint32_t>& fbi_detail_cars() const { return fbi_detail_car1_; }
    std::map<std::uint32_t, std::uint32_t>& fbi_detail_cars_mutable() { return fbi_detail_car1_; }
    const PoliceSquads& police_squads() const { return police_squads_; }
    // Test hook (squad pins): run the weekly raid trigger pass alone —
    // heat check, target pick, squad dispatch (or the no-force fallback).
    // Both raid hooks re-anchor the systems first, as debug_tick_orders does: a
    // squad that boards its car walks its leader there through movement_, whose
    // grid and store pointers are a moved World's until the next tick.
    void debug_run_police_raids() {
        reanchor_systems();
        run_police_raids();
    }
    // Test hook (a): no precinct to muster at (the abstract resolution's only
    // remaining cause, now that the squad is the F.B.I. detail's own agents).
    void debug_clear_police_stations() { police_stations_.clear(); }
    void debug_clear_fbi_station() {
        extras_.force.fbi_hq_col = extras_.force.fbi_hq_row = -1;
        justice_.set_chief_post(1, -1, -1);
    }
    // Test hook (c): the agent count the occupants' surrender test reads for a
    // squad (0x4D9FB0 case 0x14: the detail's +0xA0, its men without the lead).
    int debug_raid_detail_agents(const RaidSquad& sq) const { return raid_detail_agents(sq); }
    // Test hook: 0x4F7750's filing for one premises cell.
    void debug_report_premises_to_fbi(Cell& cell) { report_premises_to_fbi(cell); }
    // Test hooks (stage 3): the justice weekly alone (the F.B.I.
    // custody walk 0x4F4340 inside prisoner_pass and the World's half of it), and the held
    // commands' per-tick slot 0x462F30 alone.
    void debug_run_justice_weekly() {
        reanchor_systems();
        run_justice_weekly_core();
    }
    // Test hook: the person weekly notoriety decay alone.
    void debug_run_person_upkeep() { run_weekly_person_upkeep(); }
    // Test hook: the FBI laundering/fencing raid pass alone.
    void debug_run_fbi_laundering_raids() {
        reanchor_systems();
        run_fbi_laundering_raids();
    }
    // Test hook: the FBI payroll crackdown pass alone.
    void debug_run_fbi_payroll_crackdown() { run_fbi_payroll_crackdown(); }
    // Test hook: one illegal-premises weekly tick on a cell.
    void debug_run_premises_cell(Cell& c) { weekly_premises_cell(c); }
    void debug_run_charity_weekly(Cell& c) { charity_weekly_cell(c); }
    void debug_run_held_lot_cost() { weekly_held_lot_cost(); }
    // Test hook: the weekly ownership census alone.
    void debug_run_ownership_census() { run_ownership_census(); }
    // (0x669390): the census's per-gang totals, city +0xA0C + 4g
    // (cells whose racket, vt+0xB0, is gang g's command; this[643 + g]) and +0xA1C + 4g (cells whose
    // occupier, vt+0xA8 - a class-28 occupier's employer - is gang g's command; this[647 + g]).
    std::int32_t census_racket_total(std::size_t g) const { return g < gang_slots() ? census_racket_total_[g] : 0; }
    std::int32_t census_run_total(std::size_t g) const { return g < gang_slots() ? census_run_total_[g] : 0; }
    // 0x543630's counts, indexed by row record (the legal records, then the 15
    // illegal ones). gang 0xFF (the Business Types window): legal NumberPresent >> 6, the Empty
    // Land record the type-1 cells plus the type-2 cells `local_gang` does not know, each illegal
    // type the gangs' +0x1FC premises `local_gang` knows. A gang: mode 0 (All, +356) the racket
    // tally +0x78 / +0x5E, mode 1 (Owned, +357) the run tally +0x70 / +0x56, mode 2 (Protected,
    // +358) racket - run.
    std::vector<int> legend_counts(int gang, int mode, int local_gang) const;
    // 0x543630 the row filter for a gang (a2 == 0): mode 0 a row whose run or racket word is
    // non-zero, mode 1 run != 0, mode 2 racket - run > 0. Gang 0xFF keeps every row.
    bool legend_row_listed(int record, int gang, int mode) const;
    int debug_cell_host_gang(const Cell& c) const { return cell_host_gang(c); }
    // Test hook (beat scale): run the weekly staffing/former pass
    // alone so the mayor-sentiment patrol budget is observable.
    void debug_run_police_upkeep() { police_weekly_upkeep(); }
    void debug_issue_investigation_car(std::uint32_t head1) { police_issue_investigation_car(head1); }   // r12
    bool debug_police_dept_pos6(int& col, int& row) const { return police_dept_pos6(col, row); }   // r24
    // The F.B.I. record's Pos6 +0x158 (0x4467F0).
    bool debug_fbi_dept_pos6(int& col, int& row) const {
        col = extras_.force.fbi_hq_col;
        row = extras_.force.fbi_hq_row;
        return col >= 0 && row >= 0;
    }
    // Test hooks (A7 / A9): the backup squads as the pump holds
    // them (squads, and their men summed), a squad planted as a stale store
    // would leave it, and an officer dropped off the duty map (the state of
    // one a save import brought in).
    std::size_t debug_backup_squads() const { return backup_squads_.size(); }
    void debug_mark_backup_dirty() { backup_dirty_ = true; }   // Re-run the pump's rebuild
    std::size_t debug_backup_squad_men() const {
        std::size_t n = 0;
        for (const PoliceBackupSquad& sq : backup_squads_) n += sq.men.size();
        return n;
    }
    void debug_plant_backup_squad(std::uint32_t head, std::uint32_t car1,
                                  std::vector<std::uint32_t> men) {
        PoliceBackupSquad sq;
        sq.head = head;
        sq.car1 = car1;
        sq.men = std::move(men);
        backup_squads_.push_back(std::move(sq));
    }
    // The leg state of squad k, as the save keeps it.
    const auto& debug_backup_squad(std::size_t k) const { return backup_squads_[k]; }
    bool debug_backup_dirty() const { return backup_dirty_; }
    void debug_set_backup_dirty(bool d) { backup_dirty_ = d; }
    void debug_set_backup_squad_leg(std::size_t k, std::uint8_t phase, std::uint8_t retry,
                                    std::uint16_t dest_col, std::uint16_t dest_row) {
        PoliceBackupSquad& sq = backup_squads_[k];
        sq.phase = phase;
        sq.retry = retry;
        sq.dest_col = dest_col;
        sq.dest_row = dest_row;
    }
    void debug_forget_police_duty(std::size_t entity_index) {
        police_duty_.erase(static_cast<std::uint32_t>(entity_index));
    }
    // Test hook: the legal master's weekly money tick alone.
    bool debug_run_master_money(Cell& c);
    // Assets' business pass 0x4B5AF0 (the open / close flag writes; returns the
    // ORDER 2 Run Business sites; the Assets handler, case 41, runs it) and its premises
    // take 0x6EC840. Public for the pins.
    std::vector<std::uint32_t> ai_business_pass(std::size_t g);
    int ai_front_take(const Cell& c) const;
    // One officer's duty for the police-standing probe:
    // role -1 = not on the duty map.
    // ring_*: a station post man's un-jittered 0x60BAB0 ring point (the door
    // point indoors), -1 when none; transient (not saved).
    struct PoliceDutyView {
        int role = -1, station = -1;
        bool authored = false;
        int ring_col = -1, ring_row = -1, ring_sx = 0, ring_sy = 0;
    };
    PoliceDutyView police_duty_view(std::size_t entity_index) const;
    bool debug_police_anchor(const Cell& c) const { return police_anchor_cell(c); }
    // S25: task 30's site test (0x675F50) on one cell.
    // Past the 0x609F40 gate (one rand(0x13) % 4 on the sim stream per cell that
    // reaches it).
    bool debug_ai_recruit_site(const Cell& c, std::size_t g) {
        if (grid_) {
            movement_.set_grid(&*grid_);
            civilians_.set_grid(&*grid_);
        }
        return ai_recruit_site(c, g);
    }
    // Tasks 39 / 53's scan of the blocks' inner 3 x 3 (0x676D60, 0x6768D0)
    // : returns the marked-cell count; `batch` gets the area orders (0x6753B0).
    int debug_ai_specialist_batch(std::size_t g, std::uint8_t tag, std::vector<Order>& batch) {
        int marks = 0;
        if (grid_) {
            movement_.set_grid(&*grid_);
            civilians_.set_grid(&*grid_);
        }
        ai_specialist_batch(g, tag, batch, &marks);
        return marks;
    }
    // The pacing probe's run-to-run spread: skip n draws of the sim stream.
    void debug_burn_rng(int n) {
        for (int i = 0; i < n; ++i) (void)rng_->next_u32();
    }
    // The attack orders the rivals' planner made at the last rollover (tasks 55 /
    // 56 / 57 / 58 / 59 / 60), before the crew scheduling: who planned what, at
    // whom, from which task. A read for tests and soaks; not saved.
    struct AiAttackNote {
        std::uint8_t gang = 0, target = 0, task = 0;
        OrderKind kind = OrderKind::GoTo;
        std::uint16_t flags = 0, col = 0xFFFF, row = 0xFFFF;
        std::uint32_t target_index1 = 0;
        std::uint8_t crew = 0;       // /200 pins: order +0x15
        int area_blocks = 0;         // the order's block bitmap popcount
        std::int8_t sub_x = 0, sub_y = 0;   // the order's dest sub bytes
    };
    const std::vector<AiAttackNote>& ai_attack_notes() const { return ai_attack_notes_; }
    // Test hooks: the 55 / 56 / 57 style roll, and task 12's
    // candidates as packed cells (row << 16 | col).
    static int debug_ai_income_style(int child, int stance, IRng& rng);
    // One income attack (task 55 / 56 / 57), Stop Them Winning (59) or Attack People (28,
    // 0x73B3A0's weighting and plant; it walks every rival, `target` unused) of gang g on
    // `target`, on fresh intel and with the gang's whole roster to man it: the
    // orders it made.
    std::vector<AiAttackNote> debug_plan_attack(std::size_t g, std::size_t target, int task);
    // Task 6's site rank (0x692140) and task 15's spiral test
    // (0x690F50), with their 0x609F40 draws on `rng`. host = -1 / -1 with no host.
    int debug_illegal_site_rank(std::size_t g, std::uint32_t bx, std::uint32_t by, int kind,
                                IRng& rng, int& host_col, int& host_row) {
        const Cell* host = nullptr;
        const int cls = ai_illegal_site_rank(g, bx, by, kind, rng, host);
        host_col = host ? host->fine_col : -1;
        host_row = host ? host->fine_row : -1;
        return cls;
    }
    bool debug_extort_site(std::size_t g, int x, int y, IRng& rng) {
        return ai_extort_site(g, x, y, rng);
    }
    // Task 3's gate (0x68FDD0), frontier test (0x68FAD0), its
    // candidate list (0x68FF20) as packed cells (row << 16 | col), the list after the 0x4FA550
    // sort with the 0x6906E0 key, the key itself and the price. The scans and the sort draw
    // on `rng`.
    bool debug_buy_legal_gate(std::size_t g) const { return ai_buy_legal_gate(g); }
    bool debug_buy_legal_frontier(std::size_t g, IRng& rng) {
        return ai_buy_legal_scan(g, rng, nullptr);
    }
    std::vector<std::uint32_t> debug_buy_legal_candidates(std::size_t g, IRng& rng, bool sorted);
    int debug_legal_kind_cmp(std::size_t g, int a, int b) const {
        return ai_legal_kind_cmp(g, a, b);
    }
    std::int64_t debug_legal_price(std::uint32_t col, std::uint32_t row) const;
    // Task 43's site lists (0x692710 sweep 0, 0x692ED0 sweep 1; blocks
    // packed (by << 16) | bx, list order), the HQ move 0x6DBC70 / hideaway move 0x6DBC40
    // onto the premises at (col, row), and the +0x1FC list (cells packed (row << 16) | col).
    std::vector<std::uint32_t> debug_new_hq_sites(std::size_t g, int sweep) const {
        return ai_new_hq_sites(g, sweep);
    }
    bool debug_move_hq(std::size_t g, std::uint32_t col, std::uint32_t row, bool hideaway) {
        const Cell* c = grid_ ? grid_->at(col, row) : nullptr;
        if (!c || g >= gangs_.size()) return false;
        if (hideaway) ai_move_hideaway(g, *c);
        else ai_move_hq(g, *c);
        return true;
    }
    void debug_fill_team_start(std::size_t g, GroupTimeTeam& t) const { fill_team_start(g, t); }
    std::vector<std::uint32_t> debug_premises_list(std::size_t g) {
        std::vector<std::uint32_t> out;
        for (const Cell* c : ai_premises_list(g))
            out.push_back((static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col);
        return out;
    }
    // Not const: the candidates run 0x609F40 (its draw) on the world's stream.
    std::vector<std::uint32_t> debug_rob_candidates(std::size_t g) {
        std::vector<std::uint32_t> out;
        for (const Cell* x : ai_rob_candidates(g))
            out.push_back((static_cast<std::uint32_t>(x->fine_row) << 16) | x->fine_col);
        return out;
    }
    // A pre-S35 save's retired hire pool. The writer emits this many
    // placeholder records at every pool site (0 in play), so a test can write the old
    // image; the loader reads the count, skips the records and clears it at the end.
    void debug_set_legacy_hire_pool(std::uint32_t n) { legacy_hire_pool_n_ = n; }
    std::uint32_t debug_legacy_hire_pool() const { return legacy_hire_pool_n_; }
    // Test hook (prisoner actions): run the weekly knowledge pass
    // (interrogation resolution) alone — the live path sweeps
    // fabricated abductions at the next tick (no captor Kidnap order).
    void debug_run_weekly_knowledge() { run_weekly_knowledge(); }
    void debug_run_weekly_crew_morale() { run_weekly_crew_morale(); }
    std::vector<std::size_t> debug_ai_field_units(std::size_t g) const { return ai_field_units(g); }
    void debug_mint_gang_candidates() { mint_gang_candidates(); }
    std::vector<std::size_t> debug_hq_move_roster(std::size_t g) const { return hq_move_roster(g); }
    std::vector<std::size_t> debug_gang_snapshot_6d93b0(std::size_t g) const { return gang_snapshot_6d93b0(g); }
    std::vector<std::size_t> debug_gang_update_order(std::size_t g) const {
        return gang_update_order(g, gang_roster_fingerprints()[g & (kMaxGangs - 1)]);
    }
    std::uint32_t debug_gang_order_rebuilds() const { return gang_order_rebuilds_; }
    void debug_walk_force_updates(const std::function<void(std::size_t)>& visit) {
        walk_force_updates(visit);
    }
    std::vector<std::size_t> debug_person_update_order(std::size_t* org_slot = nullptr) const {
        return person_update_order(std::vector<char>(entities_.all().size(), 0), org_slot);
    }
    bool debug_weekly_hq_check(std::size_t g) { return weekly_hq_check(g); }
    // Gang g's five cell lists as 0x6D1410 f.375-f.383 sorts them (nearest the old
    // HQ first); each cell as fine_col | fine_row << 16. Order: +0x1DC, +0x1FC, +0x21C, +0x23C,
    // +0x25C. Draws the sorts' pivots from the world's stream.
    std::array<std::vector<std::uint32_t>, 5> debug_succession_sorted_cells(std::size_t g) {
        SuccessionCells l = succession_cell_lists(g);
        succession_sort_cells(g, l);
        std::array<std::vector<std::uint32_t>, 5> out;
        const std::array<const std::vector<Cell*>*, 5> src{&l.legal, &l.premises, &l.racket,
                                                            &l.t6, &l.t7};
        for (std::size_t k = 0; k < 5; ++k)
            for (const Cell* c : *src[k])
                out[k].push_back(static_cast<std::uint32_t>(c->fine_col) |
                                 (static_cast<std::uint32_t>(c->fine_row) << 16));
        return out;
    }
    // Gang g's people (entity indexes) in the order 0x6CFB30 walks its lists for the
    // weekly reset (the pool, the heads each after his men, the posted managers, the
    // specialists; world.cpp has the lines). Any per-person weekly pass that walks the
    // gang's lists in retail takes this order.
    std::vector<std::size_t> weekly_reset_order(std::size_t g);
    void settle_week_buys();
    void file_week_end_results();   // B27: the pages of the orders the week cut off
    // The last patrol budget the beat former computed (formula pin:
    // committed*(sum(hostility-counter)/4+355)/1320).
    int debug_last_patrol_budget() const { return last_patrol_budget_; }
    // The beat former's regions as 0x577450 last dealt them (tests, read-only): per region
    // (index rx * rows + ry, the beat squads' rec_row) the gangs' flag bits (bit g = +4+g) and
    // the share after the remainder draws (f.263-f.272), before the passes trim or grow.
    struct BeatRegionNote {
        std::uint8_t flags = 0;
        int share = 0;
    };
    const std::vector<BeatRegionNote>& debug_last_beat_regions() const { return last_beat_regions_; }
    PoliticsState& politics() { return politics_; }
    const PoliticsState& politics() const { return politics_; }
    // The mayor org's per-gang sentiment channels (14).
    CivicSentiment& mayor_sentiment() { return mayor_; }
    const CivicSentiment& mayor_sentiment() const { return mayor_; }
    // / S16: the police chief's per-gang bytes. GOCS v63.
    PoliceChief& fbi_head() { return fbi_head_; }
    const PoliceChief& fbi_head() const { return fbi_head_; }
    PoliceChief& police_chief() { return chief_; }
    const PoliceChief& police_chief() const { return chief_; }
    // (Gang_ElectionCampaignWeight 0x4BD890, -15): the
    // Teamsters election weight — 0 without a Teamsters racket, 1 with
    // any, 3 when a racket's front resolves to the Trade Union building
    // (legal kind 113). It allocates the vacant industrial blocks
    // between the campaigning gangs in the >= 3-way tally (0x4BC3F0).
    int election_campaign_weight(std::size_t g) const;
    // The race tally — 0x4BD310's count dispatch (< 2 candidates:
    // cleared; 2: the two-way influence split 0x4BC1D0; >= 3: the six-slot
    // Ward_DistributeSupport 0x4BC3F0), written into politics().tallies.
    void election_tally();
    // 0x4BDA70: gang g's support count over its election bitmap `bm`
    // (W*H block bits, row-major; the gang's territory + allocated vacant
    // blocks) — hostile blocks drop, reluctant ones are trimmed, the
    // survivors counted. `bm` is rewritten to the counted set.
    int election_support(int g, std::vector<std::uint8_t>& bm);
    // The race poll 0x4BCC50 — re-tally, then the 1-based slot
    // with the strictly greatest tally (0 when every tally is 0); its tally
    // in *lead.
    int election_poll(std::int32_t* lead = nullptr);
    // The slot's candidate: a gang index for an extra (slots 3..6), -1 for
    // the NPC principals / an empty slot.
    int election_slot_gang(int slot) const;

    // ---- player politics verbs ----------------
    // The lawyer/accountant order surfaces (49). All mirror the sim
    // executors' semantics; the UI calls these instead of mutating state.
    // Go Straight: the retail entry gates (82 — $250k assets,
    // no illegal business except offices, no live court cases, a lawyer
    // retained). Returns nullptr when eligible, else the blocking reason.
    const char* go_straight_blocker(std::size_t g) const;
    bool politics_go_straight(std::size_t g);
    void politics_resume_crime(std::size_t g);
    // The 0x761B00 gate verdicts (kOk = retail 1; kLawyerHeld/kAssets = -7;
    // kCases/kIllegal = -11; kNoLawyer = the order cannot route at all).
    enum class StraightGate : std::uint8_t {
        kOk, kNoLawyer, kLawyerHeld, kAssets, kCases, kIllegal,
    };
    StraightGate go_straight_gate(std::size_t g) const;
    // Run for Office: the lawyer's 0x760880 order gate a
    // race must be running (-9); a gang not yet standing also needs the
    // race phase <= 4 (-1), the Constants 100-block gate (-8) and cash >=
    // the weekly campaign cost (-7). Blocker string as above.
    const char* run_for_office_blocker(std::size_t g) const;
    bool politics_run_for_office(std::size_t g);
    void politics_withdraw_campaign(std::size_t g);
    // Accountant orders: the Evade Tax toggle + the once-a-week
    // (the Audit is the accountant's order 0x24, OrderSystem::execute_audit.)
    void politics_set_evade_tax(std::size_t g, bool on);   // The accountant's +0xF8
    // 0x686CA0 L5 (thunk 0x408C56 -> 0x75D6E0 on the book's +14596, the
    // gang's attorney gang+0x48C): the Employed Police card's dismiss lets `officer` go from the
    // attorney's payroll (core::payroll_dismiss). False when there is no attorney or no node.
    bool politics_payroll_dismiss(std::size_t g, std::size_t officer);
    bool gang_evading(std::size_t g) const;                // The retained accountant's +0xF8
    // Lawyer orders: Employ Police (the Constants no-case police
    // quote; clears the gang's wanted flags + books an employed precinct)
    // and the named-official bribes (Mayor / Police Chief / Judge / D.A.
    // — Constants quote pairs; FBI unbribable per the manual).
    // The weekly payroll fee the next enlistment would book, and the
    // targetless enlistment (the chip's stand-in officer pick — see .cpp).
    int employ_police_quote(std::size_t g) const;
    bool employ_police(std::size_t g);
    std::size_t employ_police_pick(std::size_t g) const;
    // Constable / Investigator are a picked police row (classes 0x11 / 0x12,
    // 0x75F940's entity arms); the chief is his own row now, not a tag-18 man.
    enum class BribeTarget : std::uint8_t { Mayor, Chief, Judge, DA, FbiHead, Constable, Investigator };
    // (lane LAW2): the target's own vt+0x64 quote (0x579820 / 0x4C3250 / 0x487220 /
    // 0x4FBF20) on his resistance toward g; official_index1 names the judge / D.A.
    int bribe_official_quote(std::size_t g, BribeTarget t, std::uint32_t official_index1 = 0) const;
    // Books the lawyer's kind-41 order on `official_index1` (judge / D.A.; the mayor
    // and the chief are the city's own); 0x75F940 answers when he gets there
    // (official_bribe_answer). False: no lawyer, no official, cash short of the quote.
    // `refusal` (when given) gets the 0x760880 verdict (-7 / -1), kRefusalNone otherwise.
    bool bribe_official(std::size_t g, BribeTarget t, std::uint32_t official_index1 = 0,
                        int* refusal = nullptr);
    // 0x75F940 phase 1 for the lawyer `lawyer_i`'s kind-41 order; false = refused.
    bool official_bribe_answer(std::size_t lawyer_i, const Order& o, int* outcome = nullptr);
    // 0x75F940: the D.A. bribe's marks on his case's witnesses and jurors.
    // False when he has no case.
    bool mark_case_lists(std::size_t g, std::uint32_t official_index1);
    // helpers: the case naming a judge / D.A., the target's resistance and price.
    const CrimeEvent* official_case(std::uint32_t official1, bool judge) const;
    int official_bribe_res(int cls, std::uint32_t official1, std::size_t g) const;
    std::int64_t official_bribe_price(int cls, std::uint32_t official1, std::size_t g) const;
    // The remaining UI rules F2 moved verbatim into SimCommands,
    // now World rules (behaviour identical; SimCommands only calls them and
    // keeps the CmdId / refusal-text classification).
    // A live person of the human gang (the personnel pages' subject gate).
    bool human_member_live(std::size_t unit) const;
    // Live persons crewed under `leader` (crew_leader_index1 = leader + 1).
    int team_size(std::size_t leader) const;
    // Promote commit (0x5EDA60 / 0x5EDB40 YES): a live human-gang hood
    // (tag 29) becomes a lieutenant (28) at `wage`. False = refused.
    bool promote_member(std::size_t unit, int wage);
    // The name 0x499F80 gives a new team record, "<forename>'s Team",
    // or "<forename>' Team" when the forename ends in 's' (the name part 1 of
    // 0x406D5C(+0x3C, ...), the person's display forename here).
    std::string default_team_name(const Entity& e) const;
    std::string forename_team(const Entity& e) const;   // the original's: "<forename>'s team"
    // A record re-made into another class (a new 0xCC / 0x160 / 0x284 object, the old
    // one deleted: 0x6F8B60 / 0x6F8C60 / 0x6F8A70 / 0x499F80). The copy keeps the id and Pos
    // (0x5A18C0 L93) and starts the ctor's fields: tip marks, the bout outcome, the walk's Run
    // bit and the holder +0xA4 at 0, +0xB8 bit 1 (order ended) at 1, and vt+0x9C re-derives the
    // attitude cache +0x20[g] from the new class's baseline (hood: Constants[69], 160: 50,
    // 284: 10; + hostility + 20 off the gang's turf - fear). `new_class` is 28, 29 or 31.
    void remake_person(std::size_t i, int new_class);
    // (GL3 / GW10): the record retail leaves behind when a class 28 /
    // 31 man is re-made a 0xCC hood (new object, the copy, the old record's vt+8: life state 3,
    // not freed). split_convict_copy: entity i (already re-made by the release) stays the
    // retired, jailed record (`before`'s class, `detached`) and a NEW entity is the hood copy,
    // free; returns its index + 1. retire_head_record: a new `detached` entity is the retired
    // head `before` (class 28, no employer, his +0x114 crew); returns its index + 1.
    std::uint32_t split_convict_copy(std::size_t i, const Entity& before);
    // The verdict's release 0x6D87A0 of each convict, then 0x485030's +0x124 unlink
    // (GL3: a class 28 / 31 man convicted at large leaves his copy for hire).
    void release_convicts(const std::vector<std::uint32_t>& convicted_index1);
    std::uint32_t retire_head_record(const Entity& before);
    void hire_stamp_attitude(Entity& e, std::size_t g);   // 0x6D8D10 L31 + L35
    // The gang card's commit 0x687030: a live human tag-28 lieutenant's team name
    // takes the text, cut to 50 characters (its 50-byte read). False = refused.
    static constexpr std::size_t kTeamNameMax = 50;
    bool set_team_name(std::size_t unit, const std::string& name);
    // Assign a pool hood to a leader's crew (0x67ED30): the leader must be a
    // tag-28 / tag-31 other than the hood, the crew < 9.
    static constexpr int kTeamRefused = -1;
    static constexpr int kTeamFull = -2;
    int assign_to_team(std::size_t unit, std::size_t leader);   // 0 = ok
    // Demote a lieutenant (0x67D340 / 0x67D3D0): the crew disperses, he
    // retags 29 and keeps his wage and demand (0x4614C0's copy).
    // Returns the wage, -1 refused.
    int demote_lieutenant(std::size_t unit);
    // Demote a crew member (tag 29) to the pool (0x67E330 / 0x67E3F0).
    bool demote_team_member(std::size_t unit);
    // The card KILL commit (the 'f' dialog verb): the person
    // dies and his crew disperses (no death-book entry, as before; the
    // caller marks the voice-only flip for the death observer).
    bool card_kill(std::size_t unit);
    // gapai: 0x6D8360 Gang_kill_member's loyalty / fear / hostility arms for the card's
    // execution of `unit` (0x67C7B0 / 0x680810 -> thunk 0x4061EA), run while he is still listed.
    void gang_kill_member_hits(std::size_t unit);
    void empty_specialist_post(std::size_t unit);   // a killed accountant / lawyer (0x6D8360, 0x6D80A0)
    // The building panel's widget 100, Commence / Cease Trading (0x6B3DE0 case 'd'
    // -> 0x407112(x, y, on) -> 0x686300's local arm). On: `flags |= 0x100`; off:
    // `flags & 0xFEFF | 0x40` (vt+0x88 / vt+0x8C only: no occupier or racket write). The
    // cell is the panel's (its master). False = no cell there.
    bool set_trading(std::uint32_t fc, std::uint32_t fr, bool on);
    // REPAIR-01: widget 101, Repair Business (case 'e' -> 0x4084B3(x, y, on) = 0x6864F0 -> 0x529420):
    // the cell's +0x40 bit 1, works_funded. False = no cell there.
    bool set_repair(std::uint32_t fc, std::uint32_t fr, bool on);
    // R8 / the Change Details colour onto the human gang's slot and
    // the colours left onto the rivals in slot order (0x46B7C0's single-player fill of
    // city+0x214). A colour outside 0..3 picks nothing: every slot takes the next in turn.
    void set_human_gang_colour(int colour, int gang = -1);   // -1 the first human
    // The reader's second toggle row: flip one generation mute
    // (inbox+146..151). False = no such slot.
    bool toggle_gen_mute(std::size_t slot);
    // Snitch info purchase - the retail machine (0x751230 / 0x751370 / 0x751820 on
    // the SELECTED city snitch, a SpyPatrol spy; the old per-buyer stand-in person, the one-a-week
    // stamp and the single-gang quote are gone). Per spy a transient count[5] (Spy::count, retail
    // +0x9C, never saved) is written by 0x6317B0 (snitch_fill_counts) at the week's book build
    // (snitch_fill_all, at the end of each rollover and of every session start): for target
    // i != buyer, unknown u = 0x631830; count = quality (Spy::b99) if u > 8, quality >> 1 if
    // 4 <= u <= 7, else 0. The offer's price (0x631F40) is the summed bases of the toggled targets
    // (0x632940: the first `count` unknown walk entries' +0x80 Intelligence bytes, >> 2; 0 for count
    // 0) banded x1 / x1.5 / x2 by the spy's (hostility - fear + 256) >> 1 toward the buyer
    // (< 81 / <= 111 / > 111). The buy (0x751820) reveals each toggled target by 0x631FC0 (the
    // walk's unknown men, capped at count; uncapped at 0), takes `price` from the cash with NO check
    // and NO ledger post, and spends every table spy (+0x9A, cleared by the weekly 0x631130).
    // Gang g's lists in 0x632940 / 0x631830 / 0x631FC0's walk sequence (+0x13C, +0x15C,
    // +0xFC with each lieutenant's +0x114 / +0x1A0 / +0x1E0 / +0x1C0, +0x11C with the same but
    // no +0x1E0), entity indices, one entry per list slot (no dedupe).
    std::vector<std::size_t> gang_list_sequence(int g) const;
    // Round 18 (gaptraffic step 1): the listed gang cars (TrafficSystem's) in 0x663EF0 the
    // order: gang 0..3 (city+0x1FC .. +0x208), each by 0x6D7AD0 - the accountant's (+0x488) car
    // (0x4C0EB0: his +0xAC), the lawyer's (+0x48C) car (0x7615E0: his +0xEC), the garage +0x19C,
    // each +0xFC man's +0x220 list (0x495B60, the page-tab order of command_tabs, then the raw_tag-31
    // men gang_list_sequence counts there), then each +0x11C man's; within a list by (car_seq,
    // index). A car on a list no walk reaches is left out (never stepped). `full` false: the cars
    // held by lieutenants follow the garage in (car_seq, index) order without the list ranks - the
    // order of cars that only step their parts (no errand: 0x611300 returns at L245) is not
    // observable, and the lieutenant lists cost a store walk.
    void gang_car_step_order(std::vector<std::uint32_t>& out, bool full) const;
    // (GZ1): whether the plain unlink 0x6D80A0 (thunk 0x40407A, the
    // prisoner kill 0x4A7D90's) takes entity ci off gang g's lists. Its lieutenant walk calls
    // vt+0x15C = 0x48DC70, whose inverted +0x1E0 test ends the walk at the first lieutenant
    // visited, so only the specialists, +0x13C / +0x15C and that first lieutenant (himself,
    // his +0x114 / +0x1A0 / +0x1E0) are reached. `lieutenant_off`
    // is set when the arm that answers is the lieutenant himself (0x406EC4 on +0xFC / +0x11C),
    // the one arm that takes a man with a team off the lists.
    bool captive_unlinked_6D80A0(int g, std::size_t ci, bool* lieutenant_off = nullptr) const;
    // The 0x631830 / 0x632940 / 0x631FC0 walk of target t: 0..3 = gang_list_sequence, 4 = the
    // "available hoods": the reserve city+0x124 then the hoods city+0x64, class-29 persons only
    // (0x631FC0), entity indices in list order, nothing deduped.
    std::vector<std::size_t> snitch_target_walk(int target) const;
    // The unknown men of target t for buyer b, walk order (0x631830's count = its size).
    std::vector<std::size_t> snitch_unknown_walk(std::size_t target, std::size_t buyer) const;
    // The gang whose colour row is `row` (city+0x214[g] == row), -1 none (the Diplomacy tabs' map).
    int gang_of_colour_row(int row) const;
    // The command's surname the offer text names (the table entry's vt+0x74 = 0x6DE970); the gang's
    // name when the command has no identity.
    std::string command_surname(std::size_t g) const;
    // 0x6317B0 on one spy (entity index); a no-op for an unknown entity.
    void snitch_fill_counts(std::uint32_t spy_entity, std::size_t buyer);
    // 0x751230 L54 for the human gang's book build: every live unspent spy's counts (a spent spy
    // keeps his old ones, as retail's fill skips him). No human gang: nothing.
    void snitch_fill_all();
    // Spy::count[target] (0 for an unknown spy / target).
    int snitch_count(std::uint32_t spy_entity, std::size_t target, int buyer = -1) const;
    // 0x631F40: the price of one target from one spy for `buyer` (0 for count 0).
    int snitch_price(std::uint32_t spy_entity, std::size_t target, std::size_t buyer) const;
    // The whole offer for a toggle mask, as 0x751370 sums it.
    int snitch_offer(std::uint32_t spy_entity, std::uint16_t mask, std::size_t buyer) const;
    // 0x751820: the purchase of the toggled targets (mask bits 0..3 = colour rows via
    // gang_of_colour_row, bit 4 = the available hoods) from `spy_entity`; `price` is the offer's
    // summed price (UI-computed, taken as given). Returns the names revealed, -1 for a bad buyer.
    int snitch_buy(std::size_t buyer, std::uint32_t spy_entity, std::uint16_t mask, int price,
                   const std::array<std::uint32_t, 3>& table);
    // Prisoner actions on an abduction held by gang g (index into
    // orders().abductions()). they apply at once, as retail's do
    // (0x5E6C20): Interrogate opens the card only if he has talked
    // (0x4AFAD0), Assault 0x4A7D00, Kill 0x4A7D90, Release 0x4A7CD0. False when
    // the record is not gang g's or is closed.
    bool set_prisoner_action(std::size_t abduction_index, int action,
                             std::size_t g);
    bool prisoner_evaluate(Abduction& ab, int bg);
    // 0x4AEBE0 / 0x4AE8D0: the Interrogate card's entry.
    bool step_prisoner_read_cursor(std::size_t abduction_index, int delta);
    // Job-card option data off the authored Crime.xtx —
    // the manpower (lo) / max-manpower (hi) columns (the job card's spinner
    // cap reads hi only; see world.cpp) and the Public/Private risk pick
    // (0x437DC0: order flags bit2 selects the risk column).
    void order_crew_range(OrderKind k, int* lo, int* hi) const;
    // 0x6751F0 f.53, the planner order's crew byte from the Crime.txt manpower row.
    std::uint8_t ai_planner_crew(OrderKind k) const;
    int order_risk(OrderKind k, bool small_area) const;
    // Consecutive clean weeks while the human gang is in go-straight mode.
    int straight_weeks(int g = -1) const { return straight_weeks_[seat_slot(g)]; }
    void set_anim_shapes(AnimBankShape shapes) {
        movement_.set_anim_shapes(std::move(shapes));
    }
    // The grid lives in a std::optional member, so its address changes when the
    // World is moved — refresh the movement system's pointer at every access.
    MovementSystem& movement() {
        movement_.set_grid(grid_ ? &*grid_ : nullptr);
        movement_.set_traffic(&traffic_);
        traffic_.set_movement(&movement_);
        return movement_;
    }
    // The read-only views for `const World&` holders (the UI). The
    // const movement() cannot re-seat the pointers above: it serves reads
    // of the movement system's own state.
    const MovementSystem& movement() const { return movement_; }
    OrderSystem& orders() { return orders_; }
    const OrderSystem& orders() const { return orders_; }
    const CivilianDirector& civilians() const { return civilians_; }
    // The tag-36 HQ-patrol spies + their keeper (spy_patrol.h).
    const SpyPatrol& spy_patrol() const { return spies_; }
    SpyPatrol& spy_patrol_mutable() { return spies_; }
    // Optional test observer before 0x5D1FB0's position pick, including the private boot stream.
    SpyPatrol::PickObserver debug_before_spy_pick;
    int debug_spy_keeper() { return run_spy_keeper(); }
    void debug_spy_weekly() {
        if (grid_ && rng_) spies_.weekly(entities_, movement_, civilians_, gangs_, *grid_, *rng_);
    }
    const TrafficSystem& traffic() const { return traffic_; }
    TrafficSystem& traffic_mutable() { return traffic_; }   // test hooks
    // Driver-based vehicle model (walk-to-car/board/drive/park/alight).
    DrivingSystem& driving() { return driving_; }
    // Rail movers: the s14 tram fleet + the viaduct train.
    const RailSystem& rail() const { return rail_; }
    RailSystem& rail_mutable() { return rail_; }             // test hooks
    EntityStore& entities_mutable() { return entities_; }    // test hooks
    const DrivingSystem& driving() const { return driving_; }
    // ---- fire system --------------------------------------------------------
    // Projectiles (bomb fuses/molotovs/incendiaries), the cell violence
    // events they detonate into, the weekly burn/spread/ruins passes and the
    // state-3 rebuild appearance re-roll (17 §4.14).
    FireSystem& fire() { return fire_; }
    const FireSystem& fire() const { return fire_; }
    // The city's bird flocks (list +0xC4).
    BirdSystem& birds() { return birds_; }
    const BirdSystem& birds() const { return birds_; }
    // Exact locations.dat registry for the appearance synthesis (rec20/rec24
    // tables). Without it the fire system derives a fallback registry from
    // the city's own baked stacks at first use.
    // One record of the weekly police allocators (0x575330 / 0x575F40).
    struct PoliceDetailRecord {
        std::uint16_t col = 0, row = 0;   // +44 / +46: the anchor cell
        std::uint8_t kind = 1;            // +0: 1 guard, 14 patrol
        std::int32_t target = 0;          // +4
        std::int32_t countdown = 8;       // +40
    };
    const std::vector<PoliceDetailRecord>& police_details() const {
        return police_details_;
    }
    void police_details_step();
    int police_detail_target(std::uint8_t kind, std::uint16_t col,
                             std::uint16_t row) const;
    void set_appearance_registry(const AppearanceRegistry* reg) {
        fire_.set_registry(reg);
    }
    // ---- end fire system ----------------------------------------------------

    // ---- pre-week planning phase (week_plan.h contract) --------------------
    // The original's planning/working alternation: the sim thread parks at
    // the week boundary (city+0x16E8 latch), the rollover + AI planners run
    // in the halted window, and "Begin the Working Week" restarts the sim
    // (thread teardown; interstitial chain).
    GamePhase phase() const { return phase_; }
    bool planning() const { return phase_ == GamePhase::Planning; }
    // App policy: interactive sessions halt into planning at each rollover;
    // headless/QA/autoplay runs keep the continuous flow (the attract-mode
    // auto-advance analog). Default OFF so sim tests drive weeks unchanged.
    void set_planning_enabled(bool on) { planning_enabled_ = on; }
    // The planning-off flow's "begin instant" - the rollover tail's moment between the
    // week turning and the planners running (retail: the management exit's save 0x7041E0 comes
    // before 0x7669D0). The host writes the weekly autosave from it; empty in tests.
    void set_begin_instant_hook(std::function<void()> f) { on_begin_instant_ = std::move(f); }
    bool planning_enabled() const { return planning_enabled_; }
    // Halt into the planning window NOW (advance() calls this at the weekly
    // rollover when enabled; exposed for tests/QA). Resets speed to 1X —
    // the 0x65FA00 step-4 speed slam.
    void enter_planning();
    // The begin-week commit: releases every human gang's held plan through
    // the crew-rendezvous muster (meetings release the orders on assembly;
    // bossless/unmusterable orders assign directly), clears the plans, and
    // resumes the sim (phase -> Working).
    void begin_working_week();
    // The human weekly's hand-out (0x6D6860 -> 0x48FF60 -> 0x4C8BB0 / 0x496310): every record
    // dispatch_team_orders handed goes straight to its man, team by team (no weekly muster:
    // Teamsched round 7); the boss's go to him as booked.
    void muster_gang_orders(std::size_t g, std::vector<CapturedOrder> planned);
    // (teamsched round 7): the player's street group order, 0x6DA370 (the
    // street verbs 0x70C780 / 0x70CB40 / 0x70CF00 / 0x70D2F0 / 0x70D680 end in it): the
    // selection (entity indices) grouped by head, each head's group dispatched by 0x6DA6D0 -
    // the leaders' meetings (0x521F90 / 0x5214F0, serial, city +0x2A8), each man's +0x68, the
    // leaders' mode 1, and the group's new leader with the order copy (0x80) and mode 1. Returns
    // the heads that took an order. The street screen's verbs and stop reach it through
    // SimCommands::street_group_order / street_stop (teamsched round 8).
    int street_group_order(std::size_t g, const std::vector<std::size_t>& selection,
                           const Order& tpl);
    std::uint32_t street_dispatch_6DA6D0(std::size_t g, std::vector<std::uint32_t> group,
                                         const Order& tpl);
    // The 0x6DBFE0 dispatch arming + the 0x6F84B0
    // death gun destruction. `handed` = the records the week's commits
    // handed out (the men's +0x88 lists), each followed by its seats (crew 0: the men the
    // commit put on the record's runner's +0x114, @0x491362).
    void arm_dispatched_members(std::size_t g,
                                const std::vector<CapturedOrder>& handed);
    // The danger of one order for gang gi, as 0x494410 and 0x6DBFE0 add it: the kind's switch
    // (1 +5, 0x0E +20, 0x15 +10, 0x17 +30, 0x1A +20 / +10 with flags & 4, any other +1) plus the
    // 0x567660 territory class of its target (3 nobody's +2, 1 own +1, 2 a rival's +5).
    int arm_order_danger(int gi, const Order& o) const;
    // Gang g's +0xFC lieutenants (the page tabs and the raw_tag-31 non-boss
    // men, entity order) and +0x11C lieutenants (the authored second list and the re-made men),
    // as gang_list_sequence walks them.
    void gang_lieutenant_lists(int g, std::vector<std::size_t>& fc,
                               std::vector<std::size_t>& second) const;
    void die_weapon(std::size_t i);
    // Lane GAPMISC: the specialists' Die parts, 0x4C0150 (accountant) / 0x75EF50 (lawyer).
    void staff_die(std::size_t i);
    void drain_corpse_requests();
    std::vector<std::size_t> corpse_requests_;   // Lieutenants fallen this tick (not saved: drained each tick)
    void reanchor_systems();
    // The human team's arming 0x494410, run by its commit (commit_team)
    // after the picks: the team record, his +0x114, his +0x1C0 heads with theirs and the row
    // men, ranked by their orders' danger + Firearms (+0xB3), take the team record's own guns
    // (Entity::lt_armory) in the order 10/3/1/2/9; the rest SetWeapon(0). `handed` = the
    // records this commit has handed so far, each followed by its seats.
    void arm_human_team(std::size_t g, const TeamSchedule& ts,
                        const std::vector<CapturedOrder>& handed);
    // The list walks 0x494410 and 0x6DBFE0 share. A node = one {weight, person} record.
    struct ArmNode {
        int score = 0;
        std::uint32_t idx1 = 0;
    };
    struct ArmWalk {
        std::vector<int> danger;                            // D(+0x88) by entity index + 1
        std::vector<std::vector<std::uint32_t>> seats_of;   // a runner's seats (his +0x114)
        std::vector<std::uint32_t> leaders;                 // the runners, in commit order
        std::vector<char> off_lists;                        // on no +0x114 / +0x1C0 list
    };
    ArmWalk arm_walk(int gi, const std::vector<CapturedOrder>& handed,
                     std::vector<char> off_lists) const;
    // Lieutenant `li`, his +0x114, his +0x1C0 heads and their +0x114.
    void arm_list_nodes(std::size_t g, std::size_t li, const ArmWalk& w,
                        std::vector<ArmNode>& nodes) const;
    // The schedule rows +0x248; `last` = the record counted last.
    void arm_row_nodes(int gi, const TeamSchedule& ts, const TeamRecord*& last,
                       std::vector<ArmNode>& nodes) const;
    // (lane DSP1): 0x48FF60's pass over a human team's booked list at the
    // commit - the 0x4917D0 packer gives each order a person row and a start slot, the rows
    // take the team's men, and each order goes to its row's man (0x496310 / 0x495C00 /
    // 0x4C8BB0). Re-keys `planned` in place (booking.cpp).
    void dispatch_team_orders(std::size_t g, std::vector<CapturedOrder>& planned,
                              std::vector<std::uint32_t>* aborted_heads = nullptr);
    // Round 6: 0x48FF60 for one team record h1 (class 31) over its list
    // planned[idx[...]] in booking order (unit_index1 == h1: the team's own record, else the
    // preferred man +0x58). The human weekly 0x6D6860 and the AI planner 0x6D4690 (@0x6D4F97,
    // @0x6D5480) both run it. `made` gets the records 0x48FF60 hands itself and the hand-out's,
    // each followed by its seats; the team's row table goes on team_scheds_. Returns false
    // when the team could not be read (no commit); *aborted = the early return loc_4909F7.
    bool commit_team(std::size_t g, std::uint32_t h1, std::vector<CapturedOrder>& planned,
                     const std::vector<std::size_t>& idx, std::vector<CapturedOrder>& made,
                     bool* aborted);
    // (lane teamsched): the live team schedule (team_schedule.h).
    //  - team_handout = 0x496310: hands one record per row group; `out` gets each handed
    //    order followed by its squad seats (the group's other men, 0x495C00).
    //  - team_handback = 0x495770's rows part (0x4C5D70 / 0x4DBF10 / 0x4E0AB0 / 0x4CB870).
    //  - team_poke = the waiting Guard's +0x179 (0x4CB0C0 @0x4CB2E1).
    //  - pump_team_schedules = the team tick 0x496DF0 plus 0x4C3DD0's orderless arm
    //    (@0x4C4D33).
    void team_handout(TeamSchedule& ts, std::vector<CapturedOrder>& out);
    //  - team_upkeep_494D50 = 0x494D50 (thunk 0x407F68), the head of 0x496310 and 0x495770: the
    //    row men who died / are held leave their rows, records whose target is gone are
    //    deleted, and when the live rows are fewer than the table's the rows are rebuilt and
    //    the unhanded records re-cut and re-placed (TEAMSCHED round 19).
    void team_upkeep_494D50(TeamSchedule& ts);
    //  - deal_team_cars = the commit deal 0x49C530 (row +20, the +0x154 slots).
    void deal_team_cars(TeamSchedule& ts);
    //  - repark_team_cars = the weekly re-park, 0x48FF60.
    void repark_team_cars(const TeamSchedule& ts, int pc, int pr);
    // The gang weekly's car walks: 0x6CFB30 (@+0x19C, the garage: holder1 0) and 0x48E140
    // (a lieutenant's +0x220). See booking.cpp.
    void weekly_gang_cars(std::size_t g, std::uint32_t holder1);
    void team_handback(std::size_t person, const Order& o);
    void team_poke(std::size_t person);
    bool team_row_man(std::size_t person) const;   // +0xB8 bit 0
    void beaten_leaves(std::size_t person);
    void pump_team_schedules();
    const std::vector<TeamSchedule>& team_schedules() const { return team_scheds_; }
    std::vector<TeamSchedule>& team_schedules_mutable() { return team_scheds_; }
    // cmd27 Give Weapon 0x683270 / cmd28 Take Weapon 0x683530: move one
    // item of type `type` (0 twins, 1 tommy, 2 rifle, 3 shotgun, 4 pistol,
    // 5 the +0x340 non-gun) between the gang stock and the crew head's
    // armory. False when the source holds none or `head_index1` is not a
    // crew head (the UI offers the move only with stock).
    bool give_weapon(std::uint32_t head_index1, int type);
    bool take_weapon(std::uint32_t head_index1, int type);
    // Person_DropWeapon 0x6F8D70: the man's gun leaves his crew head's
    // armory first, else the employer gang's stock; +0xC4 is not touched.
    void drop_weapon_stock(const Entity& e);
    // The top crew head (+0xC0) of a gang person: the last live tag-28/31
    // up his crew-leader chain (entity index + 1; 0 = none).
    std::uint32_t top_crew_head(std::uint32_t index1) const;
    // The 0x666CC0 appearance tables (the in-game
    // Heads.dat catalog + the PeopleSprites pools, copied in by the app).
    // Until set, runtime civilians keep the legacy rand%400 row.
    void set_appearance_tables(PersonLookTables t) { appearance_ = std::move(t); }
    // 9d: the vehicle part phase counts (from Furniture.dat).
    void set_vehicle_aux_table(VehicleAuxTable t) { aux_table_ = std::move(t); }
    const VehicleAuxTable& vehicle_aux_table() const { return aux_table_; }
    // 0x611300 over every road vehicle (one vehicle update each).
    void step_vehicle_aux() {
        if (!aux_table_.ready()) return;
        auto& es = entities_.all_mutable();
        // A stopped vehicle (+0x60 bit 7, not mounted) returns before the part stepper
        // (0x611300, @0x61151E-0x61152A).
        aux_stopped_.assign(es.size(), 0);
        traffic_.mark_stopped(aux_stopped_);
        traffic_.mark_part_stepped(aux_stopped_);   // stepped inside the retail mover (0x611300 L111)
        for (std::size_t i = 0; i < es.size(); ++i)
            if (aux_vehicle(es[i]) && !aux_stopped_[i]) aux_step(es[i], aux_table_);
    }
    const PersonLookTables& appearance_tables() const { return appearance_; }
    // The held per-gang plan (editable during planning; the UI lane's
    // surface). Index = gangs() index.
    const WeekPlan& week_plan(std::size_t g) const {
        static const WeekPlan kEmpty;
        return g < week_plans_.size() ? week_plans_[g] : kEmpty;
    }
    // Book one order for a roster member (entity index) into gang g's plan.
    // A crew-head team booking is validated first (0x5B9C00 ->
    // 0x4917D0 GroupTime, core/orders/group_time.h); a refusal keeps the
    // plan unchanged and returns the 0x5BBEE0 reason (kRefusalNone = booked).
    // On -10 "Only this much" `*trimmed` (when given) receives the order
    // with the accepted area trim for the picker to restage.
    int plan_assign(std::size_t g, std::size_t unit_index, const Order& o,
                    Order* trimmed = nullptr);
    // 0x4C0390: only the accountant's four accepted posts set +268.
    void accountant_post(std::size_t g, std::size_t unit, OrderKind k) {
        if (g < gangs_.size() && unit < entities_.all().size() &&
            gangs_[g].accountant_index1 == unit + 1 &&
            (k == OrderKind::GoTo || k == OrderKind::WorkAtBusiness ||
             k == OrderKind::ReturnToBase || k == OrderKind::Audit))
            entities_.all_mutable()[unit].accountant_posted = true;
    }
    void clear_accountant_post(std::size_t unit) {
        if (unit < entities_.all().size()) entities_.all_mutable()[unit].accountant_posted = false;
    }
    // 0x49C890 (thunk 0x404FD4), the last thing 0x48F860 does to the team's own copy of an order
    // (the human's card 0x5B9C00, a network player's 0x682450 and the AI's 0x6D4690 all add through
    // it): a cell area keeps one cell per building, its main one. The pick itself stays whole.
    void reduce_booked_area(Order& o);
    // The unvalidated append (QA staging / save restore surfaces only).
    void plan_append(std::size_t g, std::size_t unit_index, const Order& o) {
        if (g >= week_plans_.size()) return;
        CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(unit_index) + 1;
        c.order = o;
        reduce_booked_area(c.order);
        week_plans_[g].entries.push_back(std::move(c));
        accountant_post(g, unit_index, o.kind);
    }
    // The GroupTime verdict for booking `o` on `unit_index`
    // (in planning against the team's booked list, live as the only order);
    // may trim `o`'s area on -10. kRefusalNone = accepted.
    int booking_refusal(std::size_t g, std::size_t unit_index, Order& o);
    // The book's Bomb card, ahead of the 0x4917D0 gate (0x5B9C00
    // mode 1, card 21, @0x5BA03E-@0x5BA083; 0x682450 kind 25, @0x6825F2-@0x682620): when
    // the team has no spare stick (head +0x198 - the +0x19C its booked list used <= 0), the
    // gang's +0x340 is not 0 and the head holds fewer than 200, one moves pool -> head. Kept
    // on a refusal (retail does not move it back). No-op for any other order.
    void book_team_bomb(std::size_t g, std::size_t unit_index, const Order& o);
    // The unit's crew-head team +0x174 over its booked plan -
    // 0x4917D0's return (0 = no team, nothing booked or refused), the book
    // card time dial's input (0x5FF5E0). Recomputed on demand with
    // pivot 0 for the list sorts (no shared-LCG draw from the UI).
    // `skip_entry`: a plan entry the dial leaves out (1f: the duplicate the YES / NO box
    // is asking about; 0x4917D0's return is dropped at the press, so the drawn dial does not count it).
    int team_time_used(std::size_t g, std::size_t unit_index,
                       std::size_t skip_entry = SIZE_MAX) const;
    // (the duplicate-order box, 0x5B9C00 mode 1): the press appends the order (0x48F860,
    // no gate) and runs 0x4917D0 once; YES gates the booked entry; NO is plan_remove.
    std::size_t plan_book_raw(std::size_t g, std::size_t unit_index, const Order& o);
    int plan_group_time(std::size_t g, std::size_t unit_index);
    int plan_gate_booked(std::size_t g, std::size_t entry, Order* trimmed = nullptr);
    // The lawyer's 0x760880 per-order verdict (cases 0x26..0x2B):
    // GoStraight -> the 0x761B00 gate (-7 / -11), RunForOffice -> -9 / -1 /
    // -8 / -7, BribeOfficial -> -7 when cash < amount; kRefusalNone = ok.
    int lawyer_order_refusal(std::size_t g, OrderKind kind,
                             std::int64_t amount = 0) const;
    // 0x760880 over the lawyer's whole list, the new order last: each listed lawyer order
    // (kinds 38 / 41 / 42 / 43 of his queue and, while planning, his week-plan entries) through the
    // per-kind arms, then the order-time sum (city[1470 + 8 * kind]) > 12000 -> -1.
    int lawyer_time_used(std::size_t g) const;
    int lawyer_list_refusal(std::size_t g, const Order& next) const;

private:
    // The team 0x4917D0 prices (the unit's crew head;
    // planning: its booked entries into held); false = no head.
    // 0x499820's inputs for gang g (the HQ point, the Office premises in +0x1FC order).
    void fill_team_start(std::size_t g, GroupTimeTeam& team) const;
    bool group_time_team(std::size_t g, std::size_t unit_index, GroupTimeTeam& team,
                         std::vector<Order>& held, std::size_t skip_entry = SIZE_MAX) const;
    void group_time_env(OrderTimeEnv& env, bool draw) const;
    // The unit's team head (entity index + 1; 0 = none), as
    // group_time_team picks it, and the Bomb orders its team has booked in the week plan
    // (the +0x19C 0x4917D0 last counted).
    std::uint32_t booking_head1(std::size_t unit_index) const;
    // Team +0x19C := the run's Bomb count (Entity::lt_bombs_counted, the head's).
    void store_bombs_counted(std::size_t unit_index, const GroupTimeTeam& team);
    // 0x5BA630 L49 (0x403A53 = 0x4917D0): the cancel re-runs the team over its remaining list
    // before the hand-back reads +0x19C; the verdict is the cancel's voiced code.
    int rerun_team_after_cancel(std::size_t g, std::size_t unit_index);
    // 0x5BA630 mode 1, card 21 (@0x5BA6CF-@0x5BA709): after the cancel's 0x4917D0 re-run,
    // a head with a spare stick (+0x198 - +0x19C > 0) hands one back to the gang's +0x340
    // while that holds fewer than 200.
    void unbook_team_bomb(std::size_t g, std::uint32_t unit_index1);
    // A refused Bomb gives back what book_team_bomb moved for it; `had` = team_sticks before.
    std::int32_t team_sticks(std::size_t unit_index) const;   // team +0x198
    void undo_refused_bomb(std::size_t g, std::size_t unit_index, const Order& o, std::int32_t had);
    int last_cancel_refusal_ = 0;

public:
    // The re-run verdict of the last plan_remove (0 / the 0x4917D0 refusal 0x5BA630 L99 voices).
    int last_cancel_refusal() const { return last_cancel_refusal_; }
    // Remove one plan entry by index (the plan-queue strip's X, the card's EDIT).
    // A removed Bomb hands a spare stick back as 0x5BA630 does.
    bool plan_remove(std::size_t g, std::size_t entry_index) {
        if (g >= week_plans_.size()) return false;
        auto& es = week_plans_[g].entries;
        if (entry_index >= es.size()) return false;
        const CapturedOrder gone = es[entry_index];
        es.erase(es.begin() + static_cast<std::ptrdiff_t>(entry_index));
        // 0x5BA630 mode 1: 0x48FAE0 removes, 0x4917D0 re-runs the team (L49), then the
        // Bomb card's hand-back reads the fresh +0x19C.
        if (gone.unit_index1 != 0)
            last_cancel_refusal_ = rerun_team_after_cancel(g, gone.unit_index1 - 1);
        if (gone.unit_index1 && g < gangs_.size() && gangs_[g].accountant_index1 == gone.unit_index1) {
            clear_accountant_post(gone.unit_index1 - 1);   // 0x4C0E00
            for (const auto& c : es)
                if (c.unit_index1 == gone.unit_index1) accountant_post(g, c.unit_index1 - 1, c.order.kind);
        }
        if (gone.order.kind == OrderKind::BombBusiness) unbook_team_bomb(g, gone.unit_index1);
        return true;
    }
    // Clear every plan entry booked for one roster member (STOP).
    void plan_clear_unit(std::size_t g, std::size_t unit_index) {
        if (g >= week_plans_.size()) return;
        auto& es = week_plans_[g].entries;
        clear_accountant_post(unit_index);
        const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
        es.erase(std::remove_if(
                     es.begin(), es.end(),
                     [&](const CapturedOrder& c) { return c.unit_index1 == u1; }),
                 es.end());
    }
    // The booked orders of a lieutenant's card (retail's list +0x200 on his record: his own and those
    // of the men on his team), thrown away with the record: the demote 0x67D3D0, a kill.
    void plan_clear_team(std::size_t unit_index);
    // ---- end pre-week planning ----------------------------------------------

    // The retail street-grammar location line for a fine cell (the 0x60C590
    // composer, ported as telegram_location) — public for the book surfaces:
    // retail never shows raw cell coordinates to the player.
    std::string location_text(int fc, int fr) const {
        return telegram_location(fc, fr);
    }
    // The 0x60C590 composer the builders use: building arm, then the street arm above.
    std::string telegram_location_60c590(int fc, int fr) const;
    std::string cell_vt_name(const Cell& m) const;   // 0x5268E0 name by GetType
    // The street window's title for the cell under the pointer
    // (0x70A8A0): the same composer, the cell clamped to the map, and zones
    // 0x3E..0x43 read as park. "" = no line (retail returns 0 and leaves the
    // title up).
    std::string street_title_text(int fc, int fr) const;

    std::uint64_t sim_ticks() const { return scheduler_.tick_count(); }
    std::uint32_t week() const { return week_; }
    void set_ticks_per_week(std::uint32_t t) { ticks_per_week_ = t; }
    std::uint32_t ticks_per_week() const { return ticks_per_week_; }
    // Scaled time units elapsed inside the current week (0..ticks_per_week):
    // the HUD clock's time source and the save format's mid-week progress.
    std::uint64_t week_progress_ticks() const {
        return scheduler_.tick_count() - week_tick_base_;
    }

    // Per-subsystem tick cost accumulators (seconds since last reset) —
    // perf triage surface for the app's telemetry line.
    struct TickProfile {
        double civilians = 0, orders = 0, movement = 0, traffic = 0, alerts = 0;
        std::uint64_t ticks = 0;
        void reset() { *this = TickProfile{}; }
    };
    const TickProfile& tick_profile() const { return tick_profile_; }
    void reset_tick_profile() { tick_profile_.reset(); }

    // Sim event counters (observability): kills / arrests /
    // convictions / fires / rackets won, lifetime + this-week. The weekly
    // "[sim]" digest (GOC_SIM_DEBUG / GOC_SIM_LOG_FILE) prints and resets
    // the week row at each rollover.
    const SimTelemetry& telemetry() const { return telemetry_; }
    SimTelemetry& telemetry_mutable() { return telemetry_; }

    // ---- telegram builders ----------------------------------
    // The reader's drain surface: composed() carries the built telegrams
    // (drained per frame by the app); gen_mute() is the +146..151 second
    // toggle row (build-side mutes — a muted slot constructs nothing).
    // Transient session state like the display filters: never serialized.
    TelegramFeed& telegram_feed() { return telegram_feed_; }
    const TelegramFeed& telegram_feed() const { return telegram_feed_; }

    // ---- the gang-member street look (core/sim/street_look.cpp) ---
    // 0x6F66E0 through the 0x6F69A0 cell visit, the 0x6F6B10 ring / 0x6F6BE0
    // look-ahead shapes, the 0x5A3F10 slot prune and the 0x6F76B0 threat
    // pick. The Enemyspotted 2/3 bark the look plays for the human's men
    // (0x401F32 → 0x6ABEA0 at the looker) is queued here for the audio layer
    // (transient; the drain is the frame's).
    struct StreetLookBark {
        std::uint32_t entity_index = 0;   // the looker
        std::uint8_t bark = 2;            // 2 / 3 = Enemyspotted1 / 2
    };
    std::vector<StreetLookBark> take_street_look_barks() {
        std::vector<StreetLookBark> out;
        out.swap(street_look_barks_);
        return out;
    }
    // Sound 12 (Raid2), which the police squad's raid tick 0x7477D0
    // plays at the squad (0x401F32) as its phase 3 starts; `entity_index` is
    // the squad's leader. Transient, drained by the audio layer per frame.
    std::vector<StreetLookBark> take_raid_barks() {
        std::vector<StreetLookBark> out;
        out.swap(raid_barks_);
        return out;
    }
    // (lane ORD7): a bark the order layer plays at a man of the local gang (0x401F32
    // with his +0x28 bit 0), on the same transient queue the raid sounds ride: the street
    // Kill refused for want of a gun is bark 9 (0x6DA370).
    // The street dispatch's ack (0x6DA6D0) is not an id: the
    // audio service rolls it (8 with p 1/4, else 49..51), marker outside 2..75.
    static constexpr std::uint8_t kBarkAckMarker = 0xFE;
    void push_order_bark(std::uint32_t entity_index, std::uint8_t bark) {
        if (raid_barks_.size() < 64) raid_barks_.push_back({entity_index, bark});
    }
    // The 0x6F76B0 AcquireTarget(0) pick (prune + look + the phase-C filter
    // + the nearest kept slot under 10 Manhattan cells), entity index + 1 or
    // 0. Public for the pins; the sim calls it from the look cadence and
    // the event-21 handler.
    std::uint32_t acquire_target(std::size_t looker_index);
    // (lane gaps1to1 r3): 0x6F76B0 with its a2 (thunk 0x404EB2), the shoot
    // goal's new pick: with a target, its group (by its class byte) seeds the threat slots
    // first (phase A), then the a2 = 0 pick above. Entity index + 1 or 0. Public for the pins.
    std::uint32_t shoot_pick_6F76B0(std::size_t looker_index, std::uint32_t target_index1);
    // 0x6F22D0 goal 3's every-8th-update target test, run by
    // the look pass for a gang man's Shoot goal (OrderSystem::hood_shoot_retarget).
    void street_shoot_retarget(std::size_t looker_index);
    // The phase-C keep test alone (no side effects).
    bool threat_kept(const Entity& looker, const Entity& slot) const;
    // Lifetime counters (observability + pins): looks run, tips filed,
    // event-0 / event-21 deliveries with a non-null pick.
    struct StreetLookStats {
        std::uint64_t looks = 0, tips = 0, fights = 0;
        std::uint64_t event0 = 0, event21 = 0, event21_police = 0;
        // The head's 0x4C9A60 case 3 / 4 arms that ran (held and gate tests passed).
        std::uint64_t event3 = 0, event4 = 0;
        // Carry r10: the aboard head's case 3 / 4 car arm (vt+0x40 = 0x615730 on his +0x154 car).
        std::uint64_t head_car_stops = 0;
        // What the consumers did — vt+0x14C engage pushes (one per
        // man handed a Shoot goal), kind-26 Kill / kind-29 Tail orders set,
        // and 0x4CB790 flee hand-offs (one per man sent running).
        std::uint64_t engages = 0, kill_orders = 0, tail_orders = 0, flees = 0;
    };
    const StreetLookStats& street_look_stats() const { return street_look_stats_; }
    // (JT1): the constable's / F.B.I. agent's sight memory
    // and its scan (police_look.cpp). Lifetime counters (observability + pins): memory adds
    // by the sweeps, scan picks, forwards to the squad (vt+0x100 0x51AFF0), challenges past
    // the 0x7496F0 gates, submits (an ArrestEscort given), refusals (the squad's goal 26)
    // and kind-3 shoot goals (vt+0xFC 0x516770 / the agent's 0x425790).
    struct PoliceLookStats {
        std::uint64_t remembered = 0, picks = 0, forwards = 0, challenges = 0;
        std::uint64_t submits = 0, refusals = 0, shoots = 0;
        // Lane squads r2: the shoot goal's 8-tick retarget (0x516A70 / 0x425A90 case 3): a new
        // target, or the goal's end (mode 0: popped, nobody left to shoot).
        std::uint64_t retargets = 0, shoot_ends = 0;
        // Lane squads r5: the area broadcasts (0x5DD630) heard by the police (codes 0 / 0xA):
        // deliveries (latched or at once) and the ones that set a shoot / a Kill going.
        std::uint64_t heard = 0, heard_acted = 0;
        // Lane squads r9: 0x747B30 phase 1's vt+0x30 (the target's Die on his building cell);
        // the in-car switch (0x745E70: the squad car's vt+0x40 0x615730).
        std::uint64_t squad_dies = 0, squad_car_stops = 0;
        // Carry r8: the gang receivers of the same broadcasts: messages queued on a head
        // (0x4C9A20) / stored in a hood's slot (0x5A40C0), and played by the drain (0x4C99D0 /
        // 0x6F7680) / delivered at once (vt+0x5C).
        std::uint64_t mail_posted = 0, mail_played = 0;
    };
    const PoliceLookStats& police_look_stats() const { return police_look_stats_; }
    // Test hook: the 0x51A8E0(a2) / 0x428E70(a2) pick of officer `i` over a fresh occupant
    // index (with `about1` != 0 the slots first reload with that man's crew in sight; then the
    // prune, the goal's sweep, the nearest remembered man), entity index + 1 or 0.
    std::uint32_t debug_police_look_pick(std::size_t i, std::uint32_t about1 = 0);
    // Test hook: vt+0xFC 0x516770 / 0x425790 of officer `i` on `man` (the kind-3 shoot goal).
    void debug_police_shoot(std::size_t i, std::size_t man) { police_vt_fc(i, man); }
    // Test hooks (lane squads r5): vt+0x88 0x5DD630(r, mask, code, now) from `sender` to the
    // police around him over a fresh occupant index; the latched pair (+0x48 / +0x4C) of `i`.
    void debug_police_broadcast(std::size_t sender, int r, unsigned mask, std::uint8_t code,
                                bool now);
    // Test hook (lane squads r6): the shoot loops' code-0 broadcasts of this update (every man in
    // the shoot goal's firing sub-state on a 16th tick), over a fresh occupant index.
    void debug_police_gunfire() {
        street_look_index();
        police_gunfire_broadcasts();
    }
    // Test hooks (carry r8): a gang person's mailbox. `mail_count` is the head's queue
    // length (+0x158) or 1 / 0 for a hood's slot (+0x48 / +0x4C); `mail_top` the next message the
    // drain plays (a head's list head = the LAST one posted: 0x514AF0 pushes at the front).
    // Test hook: 0x5C4610 on the point (col, row).
    std::pair<int, int> debug_resolve_5c4610(int col, int row) const {
        civilians_.resolve_5c4610(col, row, movement_);
        return {col, row};
    }
    std::size_t debug_mail_count(std::size_t i) const;
    std::uint32_t debug_mail_top(std::size_t i, std::uint8_t* code = nullptr) const;
    void debug_mail_post(std::size_t receiver, std::size_t sender, std::uint8_t code) {
        person_mail_post(receiver, sender, code);
    }
    void debug_mail_drain(std::size_t i) { person_mail_drain(i); }
    std::uint32_t debug_police_latch(std::size_t i, std::uint8_t* code = nullptr) const {
        if (i >= police_latch_.size()) return 0;
        if (code) *code = police_latch_[i].code;
        return police_latch_[i].sender1;
    }
    // Test hook: the squad challenge 0x7496F0 by the squad of officer `i` on `man`
    // (true when it acted: a captive taken or the squad's goal 26 set).
    bool debug_police_challenge(std::size_t i, std::size_t man);
    // Test hook: one cell visit / one ring scan by `looker_index`.
    void debug_street_look_ring(std::size_t looker_index);
    // Test hook: deliver vt+0x5C(sender, event) to `receiver` over
    // a fresh occupant index (event 0 = threat spotted, 21 = man died).
    void debug_street_look_event(std::size_t receiver, std::size_t sender,
                                 int event);
    // vt+0x5C(sender, code) of the victim's class (hood 0x6F1DD0, head 0x4C9A60, the
    // police arms, the base 0x5D6B70 otherwise): the notify a gunshot sends before its roll.
    void person_message(std::size_t victim, std::size_t sender, std::uint8_t code);
    // Test hook: the case-20 sighting of an ended order (0x4C5D70 -> 0x4C9A60).
    void debug_street_look_order_ended(const EndedOrder& eo);
    // Test hooks: an order's end, and the supply of hoods without its week.
    void debug_order_ended(const EndedOrder& eo) { order_ended(eo); }
    int debug_hood_top_up() { return run_hood_top_up(); }
    // Test hooks: the slot store 0x6F66E0 LABEL_32, the prune 0x5A3F10, the
    // death sweep, the vt+0xB0 helper.
    void debug_street_look_slot(std::size_t looker, std::size_t cand) { street_look_slot(looker, cand); }
    void debug_street_look_prune(std::size_t looker) { street_look_prune(looker); }
    void debug_run_street_looks() { run_street_looks(); }
    bool debug_look_cc_busy(std::size_t i) const { return look_cc_busy(i); }
    // Carry r11 (3.A): the goal shadow (the top goal's type) and the acquire pass.
    int debug_look_goal(std::size_t i, std::uint32_t* target1 = nullptr) const { return look_goal(i, target1); }
    std::uint32_t debug_street_look_acquire(std::size_t i) { return street_look_acquire(i); }

    // 0x4607B0 for types 0x1A / 0x1B: 100 + (vt+272 + (vt+268 - fear
    // + hostility) + base) / 4 + 10 * vt+316. On the accountant / lawyer vtables
    // vt+268 = vt+272 = base >> 2 and vt+316 = 0; a person with no gang reads 0
    // for the attitude pair (0x5A42B0 / 0x5A2AB0 past 3). Hoods use base 50 and
    // their own getters: not ported, they keep the recode's price.
    static int specialist_hire_value(std::uint8_t base) {
        return 100 + ((base >> 2) + (base >> 2) + base) / 4;
    }
    // ---- the human's hire screen ---------------
    // 0x602230 L77/138: +0x27C in list order, including stale cards.
    // The rollover (0x6DF710) removes nonzero life states.
    std::vector<std::size_t> human_listed(int g = -1) const;   // -1 the first human
    // The hire commands on one listed man (entity index). Each takes him off the
    // list (the 0x680980 / 0x680E40 / 0x681460 unlink) and registers him with the
    // gang (hire_register, 0x6D8D10); a tag 26 / 27 takes the accountant / lawyer
    // slot by every command, releasing the man in it (0x50F510 + 0x6D87A0):
    //  - Team (cmd 15, 0x680980): a tag 29 joins `gangster`'s team
    //    (0x48DE90: +0xBC = 0, +0xC0 = gangster);
    //  - Lieutenant (cmd 16, 0x680E40): a tag 29 is rebuilt as a 0x284
    //    class-31 team record (0x48C950 / 0x499F80) - the recode's tag 28 with
    //    type_index 31, so the quote takes base 100 (the "$50 extra" of 0x5EDC40);
    //  - Pool (cmd 26, 0x681460): a tag 29 goes to the hood pool +0x13C
    //    with +0xBC = +0xC0 = 0.
    // No cash moves (none of the three nor their emits 0x6808C0 / 0x680DC0 /
    // 0x6813A0 writes the treasury; the card's 0x4607B0 cost is a display figure).
    // False when the man is not on the human's list or not a live person, or
    // (Team) `gangster` is not a live team head of the human's.
    enum class ListedHire : std::uint8_t { Team = 15, Lieutenant = 16, Pool = 26 };
    bool hire_listed(std::size_t entity_index, ListedHire how,
                     std::size_t gangster = SIZE_MAX, int gang = -1);   // -1 the first human
    // cmd 47 (0x681980, "Move all hoods to pool"): every listed man not
    // a tag 26 / 27 is registered, +0xBC = +0xC0 = 0, and appended to the hood
    // pool +0x13C (0x45C670, ecx = gang+0x13C @0x681B36), in list order; the
    // 26 / 27s stay listed. Returns the number moved.
    int hire_listed_all_to_pool(int g = -1);
    // Sack a gang member (personnel page): releases the entity from the gang.
    void dismiss(std::size_t entity_index);
    // Weekly payroll preview: sum of live hired members' wages for gang g.
    long weekly_wages(std::size_t gang) const;

    // ---- weekly stat history (graphs page) --------------------------------
    const std::vector<WeekStat>& history() const { return history_; }

    // ---- gang relations (diplomacy page) -----------------------------------
    // -2 war, -1 hostile (scenario default between rivals), 0 neutral,
    // 1 truce, 2 alliance. Symmetric.
    int relation(std::size_t a, std::size_t b) const;
    void set_relation(std::size_t a, std::size_t b, int v);
    // The retail FIVE-LEVEL diplomacy setting — the
    // player writes HIS stance byte toward a rival (gang+0x4BB;
    // kStanceAlliance..kStanceWar); the rival's own book answers through
    // its weekly stance machine. War is the player's own War byte
    // too (no rival byte, no hostility poke); the display matrix mirrors
    // the level.
    void set_player_stance(std::size_t g, std::size_t rival, int stance);
    // The rival's stance toward g AS OF THE LAST ROLLOVER (the retail
    // "updates one week late" arrow); the live byte stays hidden.
    int rival_stance_lagged(std::size_t rival, std::size_t g) const {
        return (rival < gang_slots() && g < gang_slots())
                   ? stance_lagged_[rival][g]
                   : static_cast<int>(kStanceCeaseFire);
    }

    // ---- armory (resources page; strategic type 45/46 stock model) ---------
    // The catalogue carries the full retail armoury
    // — slots 0..5 are the legacy six (save/AI layout stable), 6..9 append
    // Rifle / Twin Pistols / Truck / Speedster at the retail price-word
    // values (0x650EE0 table).
    static constexpr int kArmorySlots = 10;
    // S24 (GOCS v65): the source tag of section 5's free men (L6 / L5), the last load cohort.
    static constexpr std::uint8_t kFreeMenSource = 0xF8;
    // S28: kArmoryBomb names the +0x340 word (208), the stock the bomb exec
    // 0x4D2950 reads (@0x4D2CE1), the -6 bump 0x6D4690 raises (@0x6D542E) and the
    // loader fills (@0x447669); weapon_type_slots' type 5. Slot 4 was the bomb slot, which no
    // retail word fills; it keeps the armour name.
    enum ArmorySlot : int {
        kArmoryPistol = 0, kArmoryShotgun = 1, kArmoryTommy = 2,
        kArmorySedan = 3, kArmoryArmour = 4, kArmoryBomb = 5,
        kArmoryRifle = 6, kArmoryTwinPistols = 7, kArmoryTruck = 8,
        kArmorySpeedster = 9,
    };
    static const char* armory_name(int slot);
    static int armory_price(int slot, int percent = 100);
    const std::int32_t* armory(std::size_t g) const;
    bool buy_armory(std::size_t g, int slot);   // deducts gang cash

    // ---- Resources: the two stores + cmds 27-34 ------
    // Weapon kind k (the Resources row order, R3): 0 twin pistols, 1 tommy,
    // 2 rifle, 3 shotgun, 4 pistol (revolver), 5 dynamite. Vehicle row r:
    // 0 sedan, 1 van, 2 roadster. The gang POOL is the gang armory dword
    // (+0x32C.. via the recode's carried-code slot map, the one the
    // arming reads; vehicles = the sedan / truck / speedster slots); the
    // PERSON store is Entity::lt_armory (dword 97/101/100/99/98/102 for
    // k = 0..5, 0x683800) / Entity::lt_vehicles.
    static constexpr int kResKinds = 6;
    static constexpr int kResVehicleRows = 3;
    static constexpr int kResCap = 200;   // 0x5306E0 / 0x5304D0 (0xC8)
    // City price words 4769+k / 4775+r (0x530E00 psL19 / psL33).
    static int res_weapon_price(int kind, int percent = 100);
    static int res_vehicle_price(int row, int percent = 100);
    int res_weapon_pool(std::size_t g, int kind) const;
    // KIT1 (GOCS v109): the Vehicle Pool 0x5312D0 walks the command's garage
    // +0x19C and the lieutenant's page 0x5308F0 his own +0x220 list, counting each car by
    // class: tag 12 = the van (row 1), tag 13 with +0x164 0 = the sedan (row 0), 1 = the
    // roadster (row 2); any other (the police model 2) counts in no row. The recode's lists
    // are the gang car entities by Entity::car_holder1 (0 = the garage), in list order.
    int res_vehicle_pool(std::size_t g, int row) const;
    static int vehicle_row(const Entity& e);   // -1 = no Resources row
    // A gang vehicle: an alive tag-13 car or tag-12 van entity owned by a gang.
    static bool is_gang_vehicle(const Entity& e);
    // The cars on a list (holder1 0 = gang g's garage, else the person's own list), by
    // (car_seq, store index): retail's list order.
    std::vector<std::size_t> car_list(std::size_t g, std::uint32_t holder1) const;
    int garage_car_count(std::size_t g) const { return static_cast<int>(car_list(g, 0).size()); }
    // 0x531880 (thunk 0x402CA2): the first car of row `row` on the `from` list moves to the
    // tail of the `to` list (0x42C4B0). False when the list holds none of the class.
    bool move_first_car(std::size_t g, std::uint32_t from1, std::uint32_t to1, int row);
    // A new car of row `row` for gang g (0x684660 / 0x4B79B0: a 0x168 car with model
    // 0x5FA220(0 / 1) or a 0x164 van with sprite word 17), parked by vt+0x3C(command +0x2D0)
    // (the 0x6161E0 spiral from the HQ) and appended to the `holder1` list. Returns the
    // entity index, SIZE_MAX when the gang has no HQ.
    std::size_t mint_gang_car(std::size_t g, int row, std::uint32_t holder1);
    void debug_mint_garage_cars(std::size_t g, int row, int n) {
        for (int k = 0; k < n; ++k) (void)mint_gang_car(g, row, 0);
    }
    // The person's own count (entity index + 1; 0 on a bad index).
    int res_person_weapons(std::uint32_t index1, int kind) const;
    int res_person_vehicles(std::uint32_t index1, int row) const;
    // True while the person can take one more car of the row (Give Vehicle and the shop's picks are
    // live): a lieutenant up to kResCap of each (0x5308F0), the accountant and the lawyer only while
    // they have none at all: their +0xAC / +0xEC is one car, not a list (0x530AD0 / 0x530C50).
    bool res_vehicle_room(std::uint32_t index1, int row) const;
    // The eight appliers (table): 27 give weapon (pool -1,
    // person +1, 0x683270), 28 take (0x683530), 29 buy (cash -= price,
    // person +1, 0x683800), 30 sell (person -1, cash += price, 0x683B40),
    // 31 give vehicle (0x683F10), 32 take vehicle (0x6842B0), 33 buy
    // vehicle (0x684660), 34 sell vehicle (0x685CC0). `item` = kind (27-30)
    // or vehicle row (31-34); `price` is the quoted +15144 (29/30/33/34).
    // The cash is the person's gang's (gang+0x514). False when the source
    // holds none, the cash is short or the index is not a gang person.
    bool res_apply(int cmd, std::uint32_t index1, int item,
                   std::int64_t price);

    // Install a new illegal premises on a business master cell (SetUpBusiness
    // arrival path: status 4, count = rec.Time,
    // pool = setup money, city NumberPresent += 64). Returns false if the cell
    // is not a master business / already hosts premises / bad type.
    bool install_premises(std::uint32_t fine_col, std::uint32_t fine_row,
                          int ill_type, int gang, std::int32_t setup_money);
    // Teardown (§8.3): NumberPresent -64 with floor 32; clears the slot.
    bool remove_premises(std::uint32_t fine_col, std::uint32_t fine_row);

    // ---- building-panel Shut Down / Sell / Sack sim backing -------
    // Retail model (0x6B10A0 + WSS §8): the panel confirms
    // (modes 2/3) BOOK a cell flag — shut = flag-window bit7 (0x686610:
    // flags&~0x100|0xC0), sell = bit9 (0x686740: flags&~0x100|0x240) — and
    // the WEEKLY rollover settles them: bit7 -> the destroyed-cell pass
    // (0x557A40/0x557AF0: footprint razed to gang-owned Lots, occupier
    // evicted, 4-week cooldown, premises' illegal-table -64), bit9 -> the
    // owner-class weekly tick (0x6272B0 tail and its type-6/7 siblings ->
    // Gang_SellCell 0x6D8E60: the owner gang banks the sale value into cash
    // + the +0x4F8 sales lane, the cell unlinks from the gang's books, and
    // the type-3 vt+0xE8 (0x626FA0) installs a FRESH CIVILIAN occupier —
    // ownership returns to the city). Neither action is an order: no walker,
    // no telegrams (the confirm + the weekly change are the retail feedback).
    // One shared gate classifies who may book what (the settlement-
    // contract doctrine: the panel enable, the deny line and the settle all
    // read the SAME predicate).
    enum class DisposalRefusal : std::uint8_t {
        Ok = 0,
        NotYours,          // not a business the gang runs (populate: no strip)
        HostsPremises,     // sell on a premises master (0x6B10A0 +0x190 rule)
        AlreadyShutting,   // flag bit7 already booked (@006B174D rule)
        AlreadySelling,    // flag bit9 already booked (@006B1771 rule)
        OwnHeadquarters,   // the human HQ office arm (@006B178B rule)
        Empty,             // shut on an empty place (+0x178)
    };
    DisposalRefusal disposal_gate(std::uint32_t fc, std::uint32_t fr, int gang,
                                  bool sell) const;
    // Book the action (gate re-checked; writes the flag bits, Cell::pending_disposal()).
    DisposalRefusal book_shutdown(std::uint32_t fc, std::uint32_t fr, int gang);
    DisposalRefusal book_sale(std::uint32_t fc, std::uint32_t fr, int gang);
    // The 0x627DE0 asset value over the live cell (Economy::value: scale, strength, works,
    // the host's market share, the stationed manager's pct). Type-6/7 = the class
    // getters vt+0xE0 0x52C8D0 / 0x55EBF0 (the cell's own vacant bit, the land-value band).
    // fresh_keeper: the weekly settle's banked amount, vt+0xE8 = 0x626FA0, priced
    // after the new tag-15 keeper is installed (manager pct 100, no market-share factor); on
    // a type 6 / 7 the vt+0xE8 0x527890 tears the occupier down first, so it is the vacant arm.
    // 0 = not sellable / no grid.
    int sale_value_at(std::uint32_t fc, std::uint32_t fr, bool fresh_keeper = false) const;
    // (lane ORD7): the panel's quote vt+0xE0 = 0x626CA0 — the popup's "Value:" row
    // and the sell confirm ("Do you really want to sell for $N?" 0x6B1840 @0x6B1BFC):
    // works state 3 -> empty land, vacant -> the asset value, else 6/5 of it. Retail shows
    // this and banks the vt+0xE8 figure above; the two differ by design.
    int cell_quote_value(std::uint32_t fc, std::uint32_t fr) const;
    // The cell's vt+0xE4 = 0x524720, the card's Security (panel +0x160, 0x6B10A0
    // @0x6B12CC): the persons on the cell of its faction (the racket owner, else a gang
    // occupier's gang, else 15 = the police), at most 15.
    int cell_security_524720(std::uint32_t fc, std::uint32_t fr) const;
    // Panel sack (widget 408, confirm mode 5 -> 0x686870): INSTANT — cancel
    // the stationed manager's orders (0x50F510), release him from the gang
    // (Gang_RemoveMember 0x6D87A0 -> the roster-sack dismiss()), vacate the
    // post (runner_entity 0; the gang keeps the business, now HQ-hosted
    // profile). Returns false when the cell holds no live manager of `gang`
    // or the manager is the boss (the card-sack boss guard).
    bool sack_manager(std::uint32_t fc, std::uint32_t fr, int gang);
    // BIZ-01: "Return to Base" (widget 409 -> 0x686960, message 41): the cell's vt+0xAC on the
    // gang's command (0x525710). The man at the post stays in the gang on his wage, his posted
    // bit cleared and his home the HQ; the gang runs the business itself. False when no live man
    // of `gang` runs the cell, or it is the boss.
    bool return_manager(std::uint32_t fc, std::uint32_t fr, int gang);

    // ---- retail-save runtime overlay (filed appliers) ---------
    // Apply the captured retail-save session state a save-dialect load()
    // leaves in scenario_extras()/the section-2 header onto the live world:
    // week counter (s2+42), RNG reseed (s2+0 — the retail load path's
    // sub_46A940), per-gang weekly ledger rows (+1264..+1296
    // -> the GangLedger lanes), the mayor / runsForOffice / convicted /
    // straight-weeks latches (+1227..+1229/+1256), the per-gang "heat"
    // block (+1324 u8[16] = the memory image of gang+0x52C:
    // the 4-week x 4-rival hostility-EVENT window -> GangDef::
    // hostility_window; all-zero by construction in authentic retail saves
    // — the writer 0x462530 has no live call site — so a guaranteed no-op
    // there, carried for modded files), and the section-18 graphs history
    // (8 x 96 B stats ring -> history()). Call AFTER load(sections,
    // save_dialect=true); a no-op for scenario-dialect sessions (extras
    // carry nothing to apply).
    void apply_retail_overlay(bool original_save = true);
    // The setup sample (0x654C50 step 38, @0x6565C3 `0x43B370(stats)`): the first
    // ring frame a New City carries. Called by the Session once the economy strength is set
    // (field 0, the wealth rating, reads it); a scenario samples inside load().
    void push_setup_stats_frame() { push_week_stat(); }

private:
    // IBusinessOps (SetUpBusiness executor hooks).
    bool install_illegal(std::uint32_t fc, std::uint32_t fr, int type, int gang,
                         std::int32_t money, std::uint16_t front_col, std::uint16_t front_row,
                         std::size_t builder) override;
    bool build_legal(std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                     std::int32_t money) override;
    bool build_civic(int mode, std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                     std::int32_t money) override;
    bool buy_vacant(std::uint32_t fc, std::uint32_t fr, int gang) override;
    friend bool save_world_state(const World&, const std::string&, const std::string&,
                                 const struct SaveView*);
    friend bool load_world_state(World&, const std::string&, const std::string&,
                                 struct SaveView*);
    std::optional<CityGrid> grid_;
    EntityStore entities_;
    std::vector<GangDef> gangs_;
    VictoryInfo victory_;
    data::ScenarioExtras extras_;   // load-time capture (scenario_extras())
    std::array<OfficialPerson, 2> official_persons_{};   // GOCS v59
    OfficialPerson first_mayor_{};   // official_persons_[0] as the city began; the scene gives it back after a load
    // The police chief's identity (city+0x29C + 0x48), GOCS v191; his bribed
    // bits live in chief_ (this copy's `bribed` stays 0).
    OfficialPerson chief_person_{};
    std::array<OfficialPost, 2> official_post_{};
    OfficialPost courthouse_post_{};   // city+9218, the Courthouse's door (judge / D.A. home)
    void seed_official_persons();
    void seed_police_chief();   // / S16
    void seed_fbi_head();
    void seed_fbi_pool();       // The scenario's pool +0xD8 (0x4467F0)
    void migrate_fbi_pool_pre_v196();   // A pre-v196 save's pool and details
    void install_fbi_pool_weekly();
    void install_justice_walk_order();   // The pool's 0x5D1EC0 hook for JusticeSystem
    void install_witness_door();      // The 0x6071E0 hook for the sweep
    // GOCS v24 generation identity: load_generated's explicit garage seed
    // vector (finalize_load prefers it over extras_.gang_detail); reset by
    // load() so authored scenes keep their sections 6-9 counts.
    std::optional<PerGang<int>> garage_seed_override_;
    // The save stamp a scenario boot sees (set_scenario_boot_stamp); consumed by the
    // scenario arm of finalize_load.
    std::uint32_t scenario_boot_stamp_ = 0;
    bool generated_pre_v215_ = false;   // lane people2: set_generated_pre_v215
    bool scenario_garage_staged_ = false;      // The last boot's rule
    bool boot_full_traffic_ = false;
    bool scenario_full_traffic_ = false;
    int last_load_garage_mismatch_ = -1;       // The loader's probe
    // Only the generated path synthesizes the equivalent rail fleet
    // (scenario loads — incl. degraded ones without s14 — never invent it).
    bool synth_rail_fleet_ = false;
    TickProfile tick_profile_;
    SimTelemetry telemetry_;        // Event counters ([sim] channel)
    Scheduler scheduler_;
    std::unique_ptr<TracingRng> rng_;
    std::uint32_t week_ = 0;
    // One working week = city[8633] = 720000 sim-ms; one tick advances
    // 30 sim-ms x speed, so the week is 720000/30 = 24000 scaled units
    // = 12 real minutes at 1X, 72 s at 10X (§2). The old 12000 multiplied
    // the scheduler's 24 slots by the 500-ms
    // schedule MINUTE (a slot is 60 of those) — half the true week, which
    // made every week-anchored cadence run 2x fast.
    std::uint32_t ticks_per_week_ = 24000;
    int week_time_ = data::CrimeTable::kWeek;   // what ticks_per_week_ was last made from
    std::uint64_t week_tick_base_ = 0;
    // Heavy-phase alternator (city+0x86F8, ctor 0): sub_663EF0 runs the
    // big-family entity walk (person Update vt+0x4C — the stride movement +
    // wander brains) only when the flag was 1, then clears it; a 0 tick just
    // sets it. Effective person motion is ~16.7 Hz (2.88 s/cell walking);
    // small-family route movers (cars/trains, vt+0x38) run every tick.
    // Weekly rollover resets it to 0 (0x65FA00 step 1).
    bool fix_original_bugs_ = false;
    bool heavy_phase_ = false;
    std::unique_ptr<data::EconState> econ_state_;  // live economy state (section 1)
    std::unique_ptr<Economy> economy_;             // formula engine over econ_state_
    WeeklyReport last_week_;
    int economy_strength_ = 100;            // scenario boot = 100% (sandbox maps 80/100/120)
    Outcome outcome_ = Outcome::None;
    // The per-seat results of a multiplayer match (GOCS v303).
    PerGang<Outcome> seat_outcome_{};
    int local_gang_ = -1;   // The view (transient, see set_local_gang)
    // A per-seat field's slot: g, or for -1 the first human (slot 0 with none).
    std::size_t seat_slot(int g) const {
        if (g < 0) g = first_human();
        return g >= 0 && g < gang_slots() ? static_cast<std::size_t>(g) : 0;
    }
    // The seat's designated command (entity index + 1).
    std::uint32_t human_command1(std::size_t g) const {
        return static_cast<int>(g) == first_human() || g >= gang_slots() ? human_boss_index1_ : gang_boss_index1_[g];
    }
    // 0x43B370's tail: no command, or one with the dead bits (+0x24 & 0x38000000 == 0x10000000). Such a gang
    // has only zeros in the week's row, which the goals of 0x666F40 are measured by.
    bool command_gone(std::size_t g) const {
        if (!gangs_[g].active) return true;
        const std::uint32_t c = g < gang_slots() ? human_command1(g) : 0;
        return c > 0 && c <= entities_.all().size() && !entities_.all()[c - 1].alive;
    }
    bool gang_unopposed(std::size_t human) const;
    Outcome evaluate_gang_outcome(std::size_t human);
    Outcome evaluate_match_outcome();
    bool tutorial_ = false;                     // city+0x2EC2 (not saved)
    std::optional<std::string> description_;    // city[8630] (not saved)
    MovementSystem movement_;
    BirdSystem birds_;   // List +0xC4 (scenario L3 / 0x654C50 step 19)
    std::vector<BirdFlock> bird_records_;   // Section-5 L3 (load -> finalize)
    bool generated_pre_v238_ = false;   // set_generated_pre_v238
    bool generated_pre_v288_ = false;   // restore former press order and bootstrap stream
    bool generated_pre_v278_ = false;   // set_generated_pre_v259
    // B-KITCHEN-BUILDERS (GOCS v276 placeholder): the charity Set Up of sub 0 makes the soup
    // kitchen's M occupier record (0x55E8B0). False for a world loaded from a pre-v276
    // save (a migration, not retail): its Set Up kitchens made none.
    bool keeper_rolls_ = true;
    // (GOCS v277 placeholder): churn develops and sales make the shop keeper (0x5A2CD0 draws,
    // the owner pairs); a pre-v277 save's world kept the neutral 128 / 128 channels.
    bool shop_keeper_rolls_ = true;
    std::uint16_t city_generator_stamp_ = 0;    // pre-v299 regeneration recipe, 0 for native
    // The shop keeper's make on the world stream (0x6268D0 L65 / 0x58E9A0 L59 / the sale 0x626FA0
    // L37): the init draws, the +0x20 baseline at block (0, 0). Empty before v277.
    std::function<void(Cell&)> shop_keeper_hook();
    OrderSystem orders_;
    CivilianDirector civilians_;
    SpyPatrol spies_;
    VehicleAuxTable aux_table_;                        // 9d
    std::vector<std::uint8_t> aux_stopped_;            // step_vehicle_aux's scratch
    std::vector<std::uint32_t> gang_step_scratch_;    // round 18: gang_car_step_order's scratch
    std::vector<std::uint32_t> police_step_scratch_;  // 0x56CD30 / 0x4F3C80
    std::vector<data::SpyRecord> spy_records_;         // section-5 L2 (load -> finalize)
    std::vector<data::MobileRecord> free_men_records_; // section-5 L6 + L5 (S24; -> finalize)
    int run_spy_keeper();                              // 0x6633F0 (+ register_new_people)
    // Agents + order slots for the persons appended from `first` on.
    void register_new_people(std::size_t first);
    TrafficSystem traffic_;
    DrivingSystem driving_;   // person<->vehicle journeys (no empty cars)
    RailSystem rail_;         // s14 trams + viaduct train movers
    JusticeSystem justice_;
    MeetingSystem meetings_;   // week-order rendezvous/roster transfer
    // Police raid squads: transient session state — a load
    // starts squad-free (the officers' serialized order queues self-heal
    // through the weekly upkeep; the raid re-arms at the next heat check).
    PoliceRaidSquads raid_squads_;
    // GOC_QA_FORCE_RAID one-shot latch (harness knob in run_police_raids;
    // per-session — a loaded session may re-plant when the env is set, but
    // no longer NEEDS to: the suspect-bound seeds ride the save).
    bool qa_forced_raid_ = false;
    // ---- pre-week planning (week_plan.h) -----------------------------------
    GamePhase phase_ = GamePhase::Working;
    bool planning_enabled_ = false;      // app policy; tests/QA keep old flow
    std::function<void()> on_begin_instant_;   // (not saved)
    std::vector<WeekPlan> week_plans_;   // per-gang held plans (gangs_ index)
    std::vector<TeamSchedule> team_scheds_;   // The teams' row tables (GOCS v237)
    PerGang<AiArmProbe> arm_probe_{};   // Not saved (a test probe)
    // Halt-purity instrument scratch (GOC_STATE_HASH sessions only):
    // the last combined section digest seen parked + the pump ordinal.
    std::uint64_t halt_hash_ = 0;
    std::uint64_t halt_pump_count_ = 0;
    bool opening_plan_checked_ = false;   // not saved: see World::advance and the loader's v303 tail
    // WK1 (GOCS v114): set by the loader for a pre-v114 save taken in the
    // planning window, whose rollover already ran the week planners (the old order);
    // its Begin then commits the human's teams without planning a second time. Not
    // saved: a v114 planning save always has the planners still to run.
    bool week_planners_ran_ = false;
    std::uint32_t ai_think_runs_ = 0;   // WK1 test counter (debug_ai_think_runs)
    FireSystem fire_;   // ---- fire system ---- (projectiles + burn passes)
    // Per human gang (retail's +0x4CD byte sits on each gang).
    PerGang<bool> boss_convicted_{};   // human tag-31 conviction latch (LosePrison)
    PerGang<bool> boss_chair_{};       // long-sentence conviction (LoseChair)
    PerGang<bool> lost_election_{};    // human campaigned and lost (LoseElection)
    PoliticsState politics_;
    CivicSentiment mayor_;   // Mayor-org channels (14)
    PoliceChief chief_;      // / S16: city+0x29C + 0x48
    // The persons 0x460300's head reached this rollover (1 = the gang weekly's walk
    // took his reset, 2 = he left and so takes the step-30 reset on city+0x124 too). Filled by
    // run_weekly_crew_morale, consumed and cleared by run_weekly_person_upkeep. Not saved.
    std::vector<std::uint8_t> reset_reach_;
    PoliceChief fbi_head_;   // city+0x2A0 + 0x48 (the F.B.I. head's A / B / C, GOCS v120)
    int last_patrol_budget_ = 0;   // Formula observability (tests)
    std::vector<BeatRegionNote> last_beat_regions_;   // 0x577450's regions (tests, not saved)
    // The one-week-lagged stance snapshot (stance_lagged_[g][r] =
    // gang g's stance toward r at the last rollover) — the diplomacy
    // page's "their last-known setting" arrow. Serialized in v22.
    PerGang<PerGang<std::uint8_t>> stance_lagged_ = per_gang(per_gang<std::uint8_t>(2));
    PerGang<int> straight_weeks_{};   // per gang (retail +1256)
    std::uint32_t human_boss_index1_ = 0;   // human tag-31 entity (LoseKilled)
    // ---- [gang-AI] designated boss per gang slot (first tag-31; entity
    // index + 1, 0 = none/unmodeled) — the succession pass's trigger source.
    PerGang<std::uint32_t> gang_boss_index1_{};
    PerGang<std::uint32_t> gang_elim_cmd1_{};   // The command an elimination left in its slot
    // 0x669390's totals (city +0xA0C / +0xA1C, per gang). GOCS 214.
    PerGang<std::int32_t> census_racket_total_{};
    PerGang<std::int32_t> census_run_total_{};
    // S14: diagnostic copies of the last AI week's pool (debug_ai_week_free /
    // debug_ai_week_quota); not saved.
    PerGang<std::vector<std::size_t>> ai_week_free_{};
    PerGang<std::vector<std::size_t>> ai_week_quota_{};
    PerGang<std::size_t> ai_week_wave_pool_{};
    PerGang<std::vector<AiPlantNote>> ai_week_plants_{};
    // The men this plan's staff pay (0x4B4D40) gave the person +0x84 bit 0x40000 (the heat
    // flag): the binding skips them. Cleared at each gang's plan; the reset 0x460300 clears the
    // bit before the next think, so it is never saved.
    PerGang<std::vector<std::size_t>> ai_week_hot_{};
    std::uint32_t prev_human_crimes_ = 0;   // straight-week reset detector
    const data::ActionsTable* actions_table_ = nullptr;
    const data::HitDamageTables* combat_tables_ = nullptr;
    const data::CrimeTable* crime_table_ = nullptr;
    const data::GameConstants* constants_ = nullptr;
    std::shared_ptr<const CustomTables> custom_;
    std::uint8_t custom_players_ = 0;
    const data::IntTable* suspicion_table_ = nullptr;   // 150 x 15 cover matrix
    // generation/combat tables (§9).
    const data::CartTable* cart_table_ = nullptr;
    const data::CharGenTable* chargen_table_ = nullptr;
    const data::HoodsTable* hoods_table_ = nullptr;
    // Predefined-hood used flags (Hoods.xtx +0x00 / the s4 hood_used bytes).
    std::array<std::uint8_t, 40> hoods_used_{};
    // HoF scorer feeds: the authored +1232..+1248 baseline dwords —
    // re-derived from the s6-9 walk at load; NOT all-zero in stock scenes
    // (row 12: Scene1 g0 ships {0, 6, 26, 66019, 1117}) — plus
    // the runtime accumulators (lifetime income banks weekly off the
    // pre-reset ledger snapshots; kills attribute at the kill sites; the
    // accumulators + the career stamp ride the GOCS v26 tail).
    PerGang<std::array<std::int32_t, 5>> hof_base_{};
    // gang+1260 (the paper's once-per-gang milestone bits), the
    // stats manager's city-block count mgr[201] (computed once — the
    // MOBSTER TAKES CONTROL denominator), this week's lead (GOCS v28 (c)).
    PerGang<std::uint32_t> news_latch_{};
    std::uint32_t news_city_blocks_ = 0;
    NewsLead news_lead_;
    // The late lead (GOCS v36 tail (b)), the rollover-local
    // cat-20 / cat-19 records 0x6D1410 books during the succession pass
    // (built and read inside one rollover, never saved), and the gang
    // commands as they stood when the rollover began (the cat-6 records'
    // 0x80 command flag — a dead command is still designated until the
    // succession pass replaces him).
    NewsLead news_late_lead_;
    NewsLead news_front_page_;   // GOCS v55 tail
    // The side-effect leads of rows c / d (0x5983D0 GANGLAND BOSS
    // ARRESTED!, 0x5987A0's three), which claim an empty slot after the
    // milestones and ahead of the campaign pair. GOCS v55 tail.
    NewsLead news_justice_lead_;
    std::map<std::uint32_t, std::vector<std::uint8_t>> lieutenant_areas_;
    // The paper's frozen text names only what its reader's gang knows (0x5256A0 /
    // 0x461600 on city+0x505). The news_*_lines_ lists are the FIRST human's (the single-player
    // paper); each further human has his own here, built at the same rollover on every peer
    // (GOCS v303). The line counts agree; only the wording differs.
    struct SeatPaper { std::vector<std::string> law, crime, death; };
    PerGang<SeatPaper> seat_paper_{};
    mutable int news_viewer_ = -1;   // the seat a line is being worded for; -1 the local gang
    int news_viewer() const { return news_viewer_ >= 0 ? news_viewer_ : local_gang(); }
    const SeatPaper* local_paper() const {
        const int l = local_gang();
        return l >= 0 && l < gang_slots() && l != first_human() ? &seat_paper_[static_cast<std::size_t>(l)]
                                                     : nullptr;
    }
    template <class Make>
    void news_push(std::vector<std::string>& first, std::vector<std::string> SeatPaper::*list,
                   Make make) {
        const int f = first_human();
        const int was = news_viewer_;
        news_viewer_ = f;
        first.push_back(make());
        for (int g = f + 1; f >= 0 && g < gang_slots(); ++g) {
            if (!human_gang(g)) continue;
            news_viewer_ = g;
            (seat_paper_[static_cast<std::size_t>(g)].*list).push_back(make());
        }
        news_viewer_ = was;
    }
    std::vector<std::string> news_law_lines_;
    std::vector<std::string> news_crime_lines_;
    struct NewsBookEntry {
        std::uint8_t cat = 0;          // 20 bankrupt / 19 takeover
        std::uint32_t subject1 = 0;    // +15308 (the old command)
        std::string name;              // the printed command (cat 19: new)
    };
    std::vector<NewsBookEntry> news_book_;
    // The closed week's Deaths section lines (GOCS v42 tail).
    std::vector<std::string> news_death_lines_;
    TopSix top_six_;   // (GOCS v50)
    mutable NewsDigestFeed news_digest_;   // (transient; rebased at load)
    // Per-entity "death already marked on its cell" (the cell
    // event byte |= 2 the retail death branches write; see
    // mark_death_cells). Derived, not serialized: slots that join (a load,
    // a hire) start marked when they already lie dead.
    std::vector<std::uint8_t> death_marked_;
    PerGang<std::uint32_t> news_week_bosses_{};
    // The authored command name triples {first, nick, last} + the authored
    // boss index1 they belong to (scene-derived at World::load, cleared for
    // generated cities; a successor boss prints his own identity).
    PerGang<std::array<std::string, 3>> news_boss_names_{};
    PerGang<std::uint32_t> news_authored_boss1_{};
    // Retired (the crime composite reads the live week — see
    // hof_crime_composite); kept zero only for the GOCS v26 layout, which
    // still writes the two words and ignores them on load.
    PerGang<std::int64_t> hof_lifetime_legal_{};
    PerGang<std::int64_t> hof_lifetime_illegal_{};
    std::uint32_t career_stamp_ = 0;   // app-stamped; 0 in core-only boots
    int arsons_done_ = 0;
    bool cheated_ = false;
    const data::NamesDat* names_ = nullptr;             // owner name pools
    // Economics.xtx rows (police guard/patrol/post quota columns).
    const data::EconomicsTable* economics_ = nullptr;
    const data::IllegalEconomicsTable* illegal_economics_ = nullptr;
    // Section-5 L4 gang supply depots: anchor cell per gang (depot machine).
    struct DepotAnchor { std::int16_t col = -1, row = -1; };
    PerGang<DepotAnchor> depot_anchor_{};
    std::uint32_t legacy_hire_pool_n_ = 0;   // See debug_set_legacy_hire_pool
    std::vector<WeekStat> history_;
    std::vector<std::int8_t> relations_;          // n*n symmetric matrix
    std::vector<std::int32_t> armories_;          // n * kArmorySlots stock
    // S23: gang +0x27C per gang slot (see recruit_list). GOCS v64.
    PerGang<std::vector<std::uint32_t>> recruit_lists_{};
    // GAPBOOK (GOCS v208): per gang the targets of the week's accepted
    // targeted Recruits (0x4CF0A0: done in phase 2), which the report walk 0x49B700
    // case 0xF -> 0x4D0010 settles at the rollover (run_weekly_takings_reports).
    PerGang<std::vector<std::uint32_t>> recruit_wage_reports_{};
    void settle_recruit_wage_reports();
    // GAPBOOK (GOCS v208): the city list +0x25EC of 0x668350 - per razed
    // tile (key x << 16 | y) its building's name (vt+0xF8) and five phrases (vt+0xFC(0..4)),
    // read back by 0x668A30 from the news context 0x5954E0, pruned by 0x6686C0 at Begin.
    struct RazedText {
        std::uint32_t key = 0;
        std::string name;
        std::array<std::string, 5> phrase;
    };
    std::vector<RazedText> razed_texts_;
    void memo_razed_building(std::size_t master_index);   // 0x668350 per tile of 0x557AF0
    void prune_razed_texts();                             // 0x6686C0
    // The other gang lists in insertion order, and each leader's crew order (entity
    // index + 1 -> list). GOCS v192.
    mutable PerGang<GangLists> gang_lists_{};   // mutable: flush_cell_installs (const, save)
    std::map<std::uint32_t, PersonLists> person_lists_;
    // The local gang command's +0x29C demote grudge (entity index + 1, list order;
    // 0x67D3D0 @0x67D58D appends, the human weekly 0x6D6860 @0x6D691A walks and clears). GOCS v139.
    PerGang<std::vector<std::uint32_t>> demote_grudge_{};
    std::vector<std::uint32_t> reserve_list_;    // S26: city+0x124 (see reserve_list). GOCS v66.
    std::vector<std::uint32_t> destroyed_;       // S26: J9 tombstones (index + 1). GOCS v66.
    std::vector<std::uint32_t> limbo_;           // The limbo bank (index + 1). GOCS v266.
    // (GOCS v96): where a pre-v96 writer's synthetic ambient
    // drivers sat in the store (the size after the garage seeding) and the car each one
    // rode (store indices, the old seeding's order). Derived at load; the v96 arm reads it.
    std::size_t legacy_driver_slot_ = 0;
    std::vector<std::uint32_t> legacy_driver_cars_;
    std::vector<std::uint32_t> hood_list_;       // S27: city+0x64 (see hood_list). Derived.
    std::vector<std::uint32_t> hood_mints_;      // city+0x64's minted members. GOCS v78.
    PersonLookTables appearance_;                 // (0x666CC0 tables)
    // ---- telegram state (all transient, never serialized) ----
    TelegramFeed telegram_feed_;
    // The keepers' witness memory + the gangsters' cell latches
    // (GOCS v47; the latch replaced the transient seen_scan_prev_).
    WitnessSystem witnesses_;
    // Street look (all transient): the per-heavy-tick road-cell
    // occupant index (head per fine cell, next per entity; index + 1), the
    // death latch the event-21 sender sweeps (rebuilt from the live alive
    // flags on load — a death and its sweep share one tick), the bark queue.
    std::vector<std::uint32_t> look_cell_head_;
    std::uint64_t look_index_tick_ = ~std::uint64_t{0};   // The tick the index was built
    std::vector<std::uint32_t> look_cell_next_;
    // Store-order staff links, valid only inside the looker cadence walk.
    std::vector<std::uint32_t> look_staff_, look_staff_next_;
    std::vector<std::uint8_t> look_alive_prev_;
    std::vector<StreetLookBark> street_look_barks_;
    std::vector<StreetLookBark> raid_barks_;   // Sound 12 (transient)
    StreetLookStats street_look_stats_;
    PoliceLookStats police_look_stats_;
    // Lane squads r5 (3): the constable's / agent's one pending stimulus,
    // +0x48 (the sender, entity index + 1) / +0x4C (the code), set by vt+0x60 0x5A40C0 (last
    // writer wins) and played by vt+0x58 0x516A40 (vt+0x5C, then +0x48 := 0). Indexed by entity;
    // Not saved (carry r9): GOCS v253..v278 wrote it; the load reads and discards it.
    struct PoliceLatch {
        std::uint32_t sender1 = 0;
        std::uint8_t code = 0;
    };
    mutable std::vector<PoliceLatch> police_latch_;   // carry r9: dropped by a file save, never saved
    // Carry r8 (the person mailbox): vt+0x60 / vt+0x58 of the gang classes. A head
    // (class 28 / 31, vtable 0x77EF60 / 0x77E848) queues a node {sender, code} with 0x4C9A20 (not
    // dying, not himself; 0x514AF0 pushes at the FRONT of the +0x158 list) and 0x4C99D0 pops from
    // the front until empty, vt+0x5C each (the newest first). A hood (class 29) has the single slot
    // +0x48 / +0x4C of 0x5A40C0 (last writer wins), played by 0x6F7680 (vt+0x5C, then +0x48 := 0).
    // Neither is saved (0x4D8190 / 0x460D00 write no such field; 0x4D8190 frees the queue at every
    // save through 0x401D9D = 0x5148F0): `mutable` so the const save entry can free them, as the
    // retail save does. Indexed by entity; `id` guards a reused slot.
    struct MailNode {
        std::uint32_t sender1 = 0;
        std::uint8_t code = 0;
    };
    struct MailBox {
        std::uint32_t id = 0;
        std::vector<MailNode> stack;   // back = the list's front
        MailNode slot;                 // the hood's +0x48 / +0x4C
    };
    mutable std::vector<MailBox> mail_;
    MailBox& mail_box(std::size_t i);
    void person_mail_post(std::size_t receiver, std::size_t sender, std::uint8_t code);   // vt+0x60
    void person_mail_drain(std::size_t i);                                                // vt+0x58
    // Carry r9: a file save frees the squads' message lists (0x748580 ->
    // 0x401D9D = 0x5148F0) and, as a named reduction, drops the police latch.
    void police_mail_free() const {
        police_latch_.clear();
        for (std::size_t l = 0; l < kSquadListCount; ++l)
            for (auto& q : police_squads_.squads(static_cast<SquadList>(l))) q.inbox.clear();
    }
    void person_mail_free() const { mail_.clear(); }                                      // 0x5148F0
    // A multiplayer file carries every queued message (v303), so a peer that resumes from it
    // plays what the others play. One stream of u32: boxes, latches, squad inboxes.
    template <class Put> void put_mail(Put&& put) const {
        const auto busy = [](const MailBox& b) { return !b.stack.empty() || b.slot.sender1 != 0; };
        std::uint32_t n = 0;
        for (const MailBox& b : mail_) n += busy(b) ? 1u : 0u;
        put(n);
        for (std::size_t i = 0; i < mail_.size(); ++i) {
            const MailBox& b = mail_[i];
            if (!busy(b)) continue;
            put(static_cast<std::uint32_t>(i));
            put(b.id);
            put(b.slot.sender1);
            put(b.slot.code);
            put(static_cast<std::uint32_t>(b.stack.size()));
            for (const MailNode& m : b.stack) { put(m.sender1); put(m.code); }
        }
        n = 0;
        for (const PoliceLatch& l : police_latch_) n += l.sender1 != 0 ? 1u : 0u;
        put(n);
        for (std::size_t i = 0; i < police_latch_.size(); ++i)
            if (police_latch_[i].sender1 != 0) {
                put(static_cast<std::uint32_t>(i));
                put(police_latch_[i].sender1);
                put(police_latch_[i].code);
            }
        for (std::size_t l = 0; l < kSquadListCount; ++l) {
            const auto& list = police_squads_.squads(static_cast<SquadList>(l));
            put(static_cast<std::uint32_t>(list.size()));
            for (const PoliceSquad& q : list) {
                put(static_cast<std::uint32_t>(q.inbox.size()));
                for (const auto& m : q.inbox) { put(m.man_index1); put(m.code); }
            }
        }
    }
    template <class Get> bool get_mail(Get&& get) {   // `get` is false once the file runs out
        const std::uint32_t people = static_cast<std::uint32_t>(entities_.size());
        std::uint32_t n = 0, i = 0, v = 0;
        const auto pair = [&](std::uint32_t& who, std::uint8_t& code) {
            if (!get(who) || who > people || !get(v) || v > 255) return false;
            code = static_cast<std::uint8_t>(v);
            return true;
        };
        const auto node = [&](auto& m) { return pair(m.sender1, m.code); };
        mail_.clear();
        police_latch_.clear();
        if (!get(n) || n > people) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            if (!get(i) || i >= people) return false;
            if (mail_.size() < people) mail_.resize(people);
            MailBox& b = mail_[i];
            std::uint32_t depth = 0;
            if (!get(b.id) || !node(b.slot) || !get(depth) || depth > 65535u) return false;
            b.stack.assign(depth, MailNode{});
            for (MailNode& m : b.stack)
                if (!node(m)) return false;
        }
        if (!get(n) || n > people) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            if (!get(i) || i >= people) return false;
            if (police_latch_.size() < people) police_latch_.resize(people);
            if (!node(police_latch_[i])) return false;
        }
        for (std::size_t l = 0; l < kSquadListCount; ++l) {
            auto& list = police_squads_.squads(static_cast<SquadList>(l));
            if (!get(n) || n != list.size()) return false;
            for (PoliceSquad& q : list) {
                if (!get(n) || n > 65535u) return false;
                q.inbox.assign(n, {});
                for (auto& m : q.inbox)
                    if (!pair(m.man_index1, m.code)) return false;
            }
        }
        return true;
    }
    // police_look.cpp. The memory is the officer's MOBILE slots,
    // the same Entity::threat / threat_count / look_tick fields the gang look keeps (the
    // retail +0x2C.. / +0x28 bits 5-6 / +0x44 of every MOBILE), so it saves with them.
    void walk_force_updates(const std::function<void(std::size_t)>& visit);
    void police_look_one(std::size_t i);   // PERACTOR S1: one man of the pass
    // Lane squads r5 (3).
    // `scan`: read the occupants off the store (as the immediate one does) while still latching them
    // (now 0): a broadcast made mid-tick, outside the look pass whose index it would otherwise read.
    void police_broadcast(std::size_t sender, int r, unsigned mask, std::uint8_t code, bool now,
                          bool scan = false);
    // 0x5DB940 L350, vt+0x88(5, 2, 21, 0) from a man who dies.
    void die_stimulus_5db940(std::size_t i) { police_broadcast(i, 5, 2, 21, false, true); }
    void police_gunfire_broadcasts();                             // the shoot loops' code 0
    void police_latch_flush(std::size_t officer);                 // vt+0x58 0x516A40
    void police_receive(std::size_t officer, std::uint32_t sender1, std::uint8_t code);  // 0x516450
    bool police_look_officer(const Entity& e) const;              // tags 17 / 19
    bool police_look_valid(const Entity& officer, const Entity& x) const;   // 0x5199B0 / 0x427FE0
    void police_look_prune(std::size_t officer);                  // vt+0x48 0x5A3F10
    void police_look_sweep(std::size_t officer, bool ring, int dx, int dy);  // 0x519C30 / 0x519F20
    void police_look_add(std::size_t officer, std::size_t man);   // 0x519A30 / 0x428060
    // 0x51A8E0(a2) / 0x428E70(a2); `shoot_goal`: the top goal is the kind-3 shoot (its sweep is
    // the ring, 0x40824C), whatever the recode's Kill exec is walking.
    std::uint32_t police_look_pick(std::size_t officer, std::uint32_t about1 = 0,
                                   bool shoot_goal = false);
    void police_look_reload(std::size_t officer, std::size_t about);   // 0x51A8E0
    void police_shoot_retarget(std::size_t officer);              // 0x516A70 case 3
    void police_look_shoot(std::size_t officer, std::size_t man); // vt+0xFC 0x516770 / 0x425790
    void police_vt_fc(std::size_t officer, std::size_t man);      // 0x516770's body (D)
    Order police_kill_order(std::size_t man) const;               // the goal-26 record
    void police_squad_take(std::size_t head, const Order& o);     // 0x74A4C0 / 0x587310
    void police_squad_hand(std::size_t head);                     // vt+0xC8 0x747F90
    void police_squad_hand_order(std::size_t head, const Order& src);   // 0x747F90 over `src`
    // Lane squads r8: the squad's own Kill as retail runs it (police_look.cpp).
    bool police_squad_kill_update(std::size_t head);              // 0x743CE0 over kind 0x1A
    void police_squad_kill_tick(std::size_t head);                // 0x747B30
    bool police_squad_pursuit(std::size_t head);                  // 0x5DE910 -> 0x5DF4C0 (18)
    void police_squad_walk(std::size_t head, int col, int row, int sx, int sy, bool run);
    void police_squad_copy_walks(std::size_t head, bool walk, int col, int row, int sx, int sy,
                                 bool run);                       // vt+0xCC 0x744930
    bool police_squad_men_idle(std::size_t head) const;           // vt+0xD0 0x744FE0
    bool police_squad_men_free(std::size_t head) const;           // 0x743CE0
    void police_squad_recount(std::size_t head);                  // 0x745E70 codes 2 / 5
    bool police_ring_sees(const Entity& o, const Entity& x) const;   // vt+0xBC 0x51A550
    bool police_building_cell(int col, int row) const;            // 0x6064C0
    bool police_squad_c4(std::size_t head, std::size_t point) const;   // vt+0xC4 0x74AC10
    void police_squad_crew_mark(std::uint32_t target1);           // 0x747B30
    void police_squad_man_pursuit(std::size_t man);               // 0x516A70 case 6, 0x5DE7D0
    void police_squad_copies();                                   // lane squads: stale copies
    int police_answer_assault(std::size_t target, std::size_t attacker);   // D vt+0xA8
    std::size_t police_look_squad(std::size_t officer) const;     // patrol stand-in (payroll prune)
    std::size_t police_member_squad(std::size_t officer) const;   // +0x88 (SIZE_MAX: none)
    void police_squad_shoot(std::size_t head, std::size_t man);   // squad vt+0xFC 0x7457B0
    void police_squad_drain(std::size_t head);                    // squad vt+0x58 0x745DE0
    void police_squad_message(std::size_t head, std::uint32_t man1, std::uint8_t code);  // vt+0x5C
    bool police_challenge(std::size_t head, std::size_t man);     // 0x7496F0
    // Stage 2's re-make (world.cpp's raid_reclass_hood), for the challenge.
    void reclass_hood_for_submit(std::size_t i);
    // Round 8: 0x6F9BA0's re-make of a boss-less kidnapped hood (the new class, or 0).
    int kidnap_reclass_hood(std::size_t i);
    void run_street_looks();
    void street_look_one(std::size_t i);   // PERACTOR S1: one man of the cadence pass
    void street_look_index();
    // A person message lands mid-tick (retail's chains are live); the occupant index is
    // rebuilt once per tick for the arms that read it (counts, watchers), not per shot.
    void street_look_index_fresh();
    void hood_message(std::size_t victim, std::size_t sender, std::uint8_t code);   // 0x6F1DD0
    void police_person_message(std::size_t victim, std::size_t sender, std::uint8_t code);
    void street_look_scan(std::size_t looker, bool ring, int dx, int dy);
    void street_look_visit(std::size_t looker, int col, int row);
    void street_look_candidate(std::size_t looker, std::size_t cand);
    void street_look_prune(std::size_t looker);
    std::uint32_t street_look_acquire(std::size_t looker);
    void street_look_slot(std::size_t looker, std::size_t cand);
    bool look_witness_class(const Entity& e, std::uint32_t index1) const;
    bool look_cc_busy(std::size_t i) const;                                  // 3.D
    void street_look_order_ended(const EndedOrder& eo);   // 0x4C5D70 -> case 20
    void street_look_event(std::size_t receiver, std::size_t sender,
                           std::uint32_t target_index1, int event);
    int street_look_attack_gang(std::size_t index, std::uint32_t* target1) const;
    bool street_look_valid(const Entity& looker, const Entity& x) const;
    // The consumers of the event-0 / event-21 pick (street_look.cpp).
    int look_goal(std::size_t i, std::uint32_t* goal_target1) const;
    bool look_los(const Entity& a, const Entity& b) const;
    bool look_armed(std::size_t i) const;                  // vt+0x148
    int look_gang_near(std::size_t i, int g) const;        // 0x4C6600
    int look_police_near(std::size_t i) const;             // 0x4C6E00
    bool look_police_watch(std::size_t i) const;           // 0x4C6A10
    // 0x4C6A10 at a given position (its argument).
    bool look_police_watch_at(std::size_t i, int col, int row, int sub_x, int sub_y) const;
    bool look_lawyer_shields(int g, const Entity& officer) const;
    const RaidSquad* look_police_group(std::size_t i) const;
    void look_engage_one(std::size_t i, std::size_t target);    // 0x6F7360
    void look_engage(std::size_t i, std::uint32_t target1);     // vt+0x14C
    void look_kill_order(std::size_t i, std::size_t target);
    void look_consider_attack(std::size_t i, std::size_t a);    // 0x4CA5E0
    void look_flee_crew(std::size_t i, std::size_t a);          // 0x4CB790
    void look_dispatch(std::size_t i, std::size_t a2, int event);   // 0x4CA710
    std::uint8_t look_order_bias(std::size_t i, int other_gang) const;
    // (the same-week dedup keys retired — the 0x481E20 insert runs
    // against TelegramFeed's live category lists.)

    // Shared post-load bind tail (traffic spawn, system binds, police duty,
    // premises owners, hire pool, relations, armories) — used by both load()
    // and load_generated().
    void finalize_load(std::vector<NameRoller::Grids> name_grids = {},
                       const GeneratedBoot* boot = nullptr);
    // Everything a game leaves in the World that the load paths above do
    // not rebuild, back to a fresh World's values (the head of finalize_load).
    void reset_session_state();
    // One sim tick, the body advance() and debug_run_ticks share.
    void run_sim_tick(int scale);
    // B2 (0x6D87A0 -> the member's vt+0x108): a person leaves gang g.
    // His orders end, his crew returns to the pool, his own arms and cars go
    // back to the gang's stock, the business he ran is vacated (the gang keeps
    // it) and a specialist's slot empties. The caller then writes what the
    // way he left adds (the deserter's mark, the civilian loyalty reset).
    // 0x6D87A0 first costs every list person 2 loyalty when he is
    // settled (Entity::settled); `retail_release` false is for the recode's callers that
    // stand for a retail path which does not go through 0x6D87A0 (the gang teardown
    // 0x6E01B0, the site supply 0x661160): they take no toll.
    void release_gang_member(std::size_t entity_index, bool retail_release = true,
                             bool vt108 = true);
    // A +0x488 / +0x48C slot whose man is alive and still gang g's.
    bool specialist_live(std::size_t g, std::uint32_t index1) const {
        const auto& ae = entities_.all();
        return index1 > 0 && index1 <= ae.size() && ae[index1 - 1].alive &&
               ae[index1 - 1].gang == static_cast<int>(g);
    }
    // Rail mover bind, shared by finalize_load and the GOCS loader
    // (which rebinds after cohort erases / position restore).
    void rebind_rail();
    // ---- scenario/victory lane ----------------------------------------------
    // Recompute the per-gang designated-boss latches (first tag-31 in store
    // order). load() overrides these with the authored sections 6-9 bosses
    // after the roster spawn; the GOCS loader re-runs the scan after erasing
    // the roster cohort out of a pre-v11 file's world (save_state.cpp).
    void rebind_boss_latches();
    // ---- end scenario/victory lane -------------------------------------------
    void run_weekly_economy();
    // The booked Sell (flag 0x200) settles in the pass 0x6654C0
    // after the money walk (Gang_SellCell 0x6D8E60, a stationed runner only); the
    // booked raze (flag 0x80: Shut Down, raid) in the block pass 0x557A40's tail
    // (0x557AF0), after the cell weeklies.
    void weekly_sale_pass();
    void weekly_raze_pass();
    // Per-cell weekly money hooks threaded into the block churn walk
    // (0x5511A0 step 3 interleave, 05_economy D5): the legal master tick
    // (0x626DC0 — returns false while the closure timer counts down) and the
    // premises tick (0x6EC580 money + installments/production).
    // `report` false (the settle's first tick 0x4CD2E0): the cell's money
    // still moves, but the Last Week report (last_week_, the closed week's rows) is
    // left alone - the settle runs mid-week, its postings land on this week's ledger.
    bool weekly_master_money(Cell& cell, bool report = true);
    void weekly_premises_cell(Cell& cell, bool report = true);
    // 0x6EC950 on the premises' own +0x56 / +0x58, as
    // the premises weekly 0x6ED000 calls it @0x6ED304: the point re-resolved through
    // 0x5C4610 and written back, +0x44 re-based off the cell there.
    void restamp_premises(Cell& cell);
    void charity_cost_cell(Cell& c, bool report);
    void charity_weekly_cell(Cell& c);
    // The base weekly 0x527640's class-30 arm on a gang-held Lot / type-10 cell.
    void weekly_held_lot_cost();
    void cell_weekly_flags(Cell& c);
    // Still/Press cart loads: production leaves by supply contract toward
    // the gang's own outlets (0x41F3D0 lane; retires the depot bridge).
    // 0x41A1D0's supply flows and the crowd dispatcher 0x41DB30.
    void run_supply_flows();
    void crowd_dispatch(int g, const Cell& from, const Cell& to,
                        std::uint8_t commodity, int cases, bool off_map);
    // Round 21: 0x41FA80 (thunk 0x403A7B, 0x41A1D0's tail) on gang g's ledger:
    // 0x618A20 per item (TrafficSystem::send_618A20).
    void ledger_flush_41FA80(std::size_t g);
    // Round 21: 0x41DFA0 (thunk 0x402081) on every gang's ledger, 0x663EF0 (@0x66430A),
    // after the city's car lists; and its one-item body (0x41FD70 runs it on one truck).
    void ledger_step_41DFA0(int scale);
    void ledger_item_41DFA0(std::size_t g, SupplyContract& sc, int scale);
    // Round 21: OrderSystem's Export phase 2 (0x41FD70 on the gang's ledger): true while an item
    // still names the truck (the failure bark).
    bool export_unload_41FD70(int g, std::uint32_t truck1);
    void export_board_4C5940(std::size_t person, std::uint32_t truck1, std::uint16_t col,
                             std::uint16_t row);
    // The team commit's export pass (0x48FF60 @0x490805, 0x41D830 family).
    bool export_anchor(bool docks, int& col, int& row) const;
    void export_goods_leg(std::size_t g, Cell& tile, int k);
    void export_week_start(std::size_t g, std::uint16_t col, std::uint16_t row);
    // (till remits + the wage ladder + the boss levy live in
    // core/economy/gang_finance.cpp — weekly_finance_pass.)
    // ---- [gang-AI] AI-gang succession/elimination (0x6D1410, weekly step
    // 19 of): boss dead/convicted or treasury < 0 collapses the
    // gang — survive-as-successor behind competitive gates, else
    // active=false (the pass that makes WinEliminate reachable).
    void run_weekly_succession();
    // 0x6D1410's survive path for gang g past its gates (world.cpp);
    // true when the first successor took slot g. `old_b1` / `old_name` name the old
    // command for the paper's records; `v196` is the pool's count at L384.
    // The old command's five cell lists (0x6E0890's arms, as gang_wealth_rating
    // reads them) in store order, and 0x6D1410's sorts of them (f.375-f.383: 0x4FA550 /
    // 0x6E7FD0 / 0x6E8A10 / 0x6E8F80 with the comparators 0x6D3860 / 0x6D3900 / 0x6D39A0 /
    // 0x6D3A40, nearest the old HQ first; the random-pivot list quicksort).
    struct SuccessionCells {
        std::vector<Cell*> premises, legal, racket, t6, t7;   // +0x1FC, +0x1DC, +0x21C, +0x23C, +0x25C
    };
    SuccessionCells succession_cell_lists(std::size_t g);
    void succession_sort_cells(std::size_t g, SuccessionCells& l);
    bool succession_survive(std::size_t g, std::uint32_t old_b1, const std::string& old_name,
                            int v196, SuccessionCells* sorted = nullptr);
    // S45: 0x6D1410's call to 0x6D6DA0 (L354, past the strength / territory / cash gates):
    // every lieutenant of gang g is released to the pool. Returns v196, the pool's count
    // +0x148 that L384 reads after it.
    int succession_release_teams(std::size_t g);
    void run_weekly_gang_ai();
    // WK1: the planning-end driver 0x7669D0's weekly planners, in its
    // phase order: the human turn 0x6D6860 (phases 0-3, the team commits included),
    // the AI think 0x6D6070 (phases 4-7), the supply flows (phase 8). The release
    // (phase 9, 0x738C50) is the caller's: begin_working_week, or the rollover's tail
    // with no planning halt, or the opening window of a session that never parked.
    void run_week_planners();
    // The human turn's head (0x6D6860: the takings zero @0x6D6879, the 0x6DDE60
    // stance commit @0x6D69E3) and the AI think (0x6D6070): run_weekly_gang_ai's halves.
    void run_human_turn_head();
    void run_ai_think();
    // 0x6D6860 @0x6D68CC / 0x6D6070 @0x6D60EC: the prisoner records released this week
    // (+0x55 = Abduction::status, set by 0x4A7CD0) are unlinked (0x6E8690) there.
    void drop_released_prisoner_records();
    // The human turn's team commits (0x48FF60 per team + the +0x27C release).
    void commit_human_teams();
    // Lane GAPMISC: the lawyer's weekly 0x760E00 over his week plans, and 0x75F2A0, one plan
    // becoming an order on his queue. Returns the plans removed.
    int lawyer_schedule(std::size_t g, const Order* next, int& used) const;
    int run_lawyer_week(std::size_t g);
    void lawyer_start_plan(std::size_t g, std::size_t lawyer_index, Order& plan);
    // Per-person wage satisfaction + defection (Person_weeklyReset
    // 0x460300 steps 7-8 staged onto the gang-level pay ladder) — the
    // original's organic downsizing: sustained under-pay sheds the roster
    // before the payroll bankrupts the gang.
    void run_weekly_crew_morale();
    void posted_weekly(std::size_t i, std::size_t g, std::vector<char>& posted);
    // Gang g's dead lieutenants and dead +0x1C0 heads at the
    // rollover (the dead arm of 0x48E140 L1247, Gang_PurgeDeadMembers 0x6DF710): each one's
    // release 0x48D8F0 / 0x4D9720 puts his men, his heads (re-made hoods) and his heir in
    // the pool and his arms and cars back with the gang (world.cpp).
    void release_dead_heads(std::size_t g);
    // Gang_PurgeDeadMembers 0x6DF710's walk of every gang list, for the Clipboard's lists: marks
    // each man who died (Entity::died) and is listed on gang g as purged. See world.cpp.
    void purge_dead_members_6DF710(std::size_t g);
    // The stock half of 0x48D8F0 (0x48D830 and the +0x220 loop): a head's arms and cars
    // back to gang g's stock and garage.
    void hand_back_head_stock(std::size_t g, Entity& e);
    // 0x48D8F0's men arms for lieutenant l1 (entity index + 1): his +0x1A0 and
    // +0x114 men and his heads' men to the pool (links cleared, no held test: 0x4D9720
    // @0x4D98E3), his +0x1E0 men (Entity::held_list) to +0x15C (Entity::parked, @0x48DA12).
    void release_team_men(std::uint32_t l1);
    // 0x4D9720 and 0x48D8F0 (see the definitions).
    struct LtRelease { int pooled = 0; int heads = 0; };
    void release_head_crew(std::size_t h, bool clear_order);
    LtRelease release_lieutenant_lists(std::size_t g, std::size_t li, bool clear_li_order,
                                       bool clear_head_orders);
    // (0x6DBC70): the order the HQ move visits gang g's men (the boss excluded), for tests.
    // `after_parked` (optional): the roster's size once the pool and +0x15C are placed (where
    // 0x6D93B0 walks +0x1BC).
    std::vector<std::size_t> hq_move_roster(std::size_t g, std::size_t* after_parked = nullptr,
                                            bool update_order = false) const;
    // Gang g's list snapshot in 0x6D93B0's walk order (the accountant,
    // the lawyer, +0x13C, +0x15C, +0x1BC, then each +0xFC / +0x11C lieutenant with his men, held
    // men and heads), entity indices, the command excluded. A man on no list is not in it.
    // `update_order`: 0x6D7C80's walk instead: +0x1BC last, a lieutenant's held men
    // (+0x1E0, which no update visits) after his heads.
    std::vector<std::size_t> gang_snapshot_6d93b0(std::size_t g, bool update_order = false) const;
    // S5: gang g's men in the command update's order (0x6D7C80), cached: rebuilt only when
    // the roster's fingerprint (members, links, the kept lists, the posted managers) changes.
    const std::vector<std::size_t>& gang_update_order(std::size_t g, std::uint64_t fp) const;
    struct GangOrderCache { std::uint64_t fp = 0; bool ok = false; std::vector<std::size_t> order; };
    mutable PerGang<GangOrderCache> gang_order_cache_;
    mutable std::uint32_t gang_order_rebuilds_ = 0;
    PerGang<std::uint64_t> gang_roster_fingerprints() const;
    // (0x6CFB30): the rollover's HQ check for gang g, after its alive / not
    // convicted gate. False = the gang's weekly ends here (no undamaged premises: the boss dies).
    bool weekly_hq_check(std::size_t g);
    // A car leaves the world (0x618CD0, vt+8 of 0x685CC0's sale and 0x6E01B0's
    // garage loop): kind Unknown, not alive, gang -1, on no list, Pos KEPT (retail's +4 is
    // untouched; the object is not freed).
    void remove_car_from_world(std::size_t i);
    // KIT1 (GOCS v109): a pre-v109 save's vehicle counts onto car entities (the loader;
    // save_state.cpp kVersion's v109 note).
    void migrate_pre_v109_vehicles();
    // The human men's weekly order delete (0x4C3AA0, 0x460300)
    // for the men run_weekly_crew_morale's reset leaves holding one.
    void delete_human_week_orders();
    // ---- telegram builders (Msg_* 0x480360..0x481860) --------
    // Drain the producers' raw events into composed telegrams: resolve the
    // reporter, apply the human-inbox + generation-mute + same-week dedup
    // gates, compose From/Location/Message per the retail templates.
    void run_telegram_builders();
    // Msg_SeenRivalMoving's producer — the keepers' witness
    // machinery (WitnessSystem::tick: the gangsters' cell-change code-9
    // broadcasts, the 64-tick mailbox delivery into 0x5A3C90); this turns
    // the human owner's 0x481000 posts into raw SeenRival events.
    void run_seen_rival_scan();
    // The 0x60C590 street composer, staged to its dominant forms: corner /
    // "On X between Y & Z" from the section-13 street names.
    std::string telegram_location(int fc, int fr,
                                  bool title_zones = false) const;
    // Who signs a message (person_signature): the reporter, or for a site report who keeps the place at
    // (fc, fr): its runner, the gang's command, or the shopkeeper.
    std::string telegram_from(std::uint32_t reporter_index1, int fc,
                              int fr) const;
    void run_weekly_justice();
    // The weekly entity sweep 0x660B70 (0x65FA00 step 22): the
    // live persons on the civilian banks take their class vt+0x50 — the
    // 0x5A40E0 base's attitudeCache (+0x20) quarter-step toward the vt+0x78
    // baseline. See world.cpp for the class set and the reductions.
    void run_weekly_entity_sweep();
    void drain_body_tiles();   // 0x557A40 -> 0x61FD20 -> 0x61F290
    void week_cleanup_bodies();   // B: 0x663A00's dead list and markers
    // Every man who now lies dead goes on the limbo bank (append-unique, in the order he is
    // met) and takes the "died" mark (Entity::died); run each tick beside mark_death_cells and at the
    // head of the drain.
    void track_limbo();
public:
    // GH-BATCH3 #2: every dead person's body leaves the street (0x660B70's delete of a state-2
    // person; also run after a load, see Entity::corpse_swept).
    void sweep_corpses() {
        for (Entity& e : entities_.all_mutable())
            if (e.kind == EntityKind::Person && !e.alive) e.corpse_swept = true;
    }
private:
    // The death branches' cell event set (0x5D2740 L917/L1723,
    // 0x6F22D0 L2250/L3502, 0x516A70 L1636/L1781: state := 2, then the
    // cell at the person's own +4/+6 takes vt+0x2C(vt+0x28() | 2)). The
    // recode's violent deaths all end in the death column (action 13), so
    // every person newly lying dead (not riding, not in custody) marks the
    // cell under him once. `seed_only` sizes the marks without writing.
    void mark_death_cells(bool seed_only);
    // Mobile_init2 0x5A2CD0's +0x24 face roll on a person the
    // session mints (five shared-stream draws; none without the tables).
    void roll_minted_face(Entity& e);
    // The run-time person init chains (core/sim/person_init.h) bound to this World:
    // the session name grids, the shared id counter (city+0x16F4), the placement picks.
    PersonInitCtx person_init_ctx();
    PersonInitCtx person_init_ctx(IRng& stream);   // the same, drawing on `stream`
    // The 0x5D1FB0 init a spawned spy's slot setter 0x630C50 runs first
    // (on `stream`, else the shared stream).
    SpyPatrol::SpyInit spy_init(IRng* stream = nullptr);
    void freeze_legacy_identities();   // Step 6: pre-v184 load migration (save_state.cpp)
    void seed_person_id_counter();   // max(authored ids) + 1 (the retail counter's load value is open)
    bool turf_holds(std::uint32_t col, std::uint32_t row, int g) const;   // 0x6096B0
    int run_officials_top_up();      // 0x663080 (step 23), judges then D.A.s
    void run_officials_caseload_reset();   // (3): judges 0x487310, D.A.s 0x4FC010
    CourtPos6 court_pos6() const;
public:
    // (0x5DD730): the CIV16 attitude baseline toward
    // gang g — u8(hostility - fear + (g has no turf at his block ? 20 : 0)
    // - 76); 0 for g >= 4. Exposed for the pins.
    std::uint8_t attitude_baseline(const Entity& e, int g) const;
    // The +0x20 baseline of the class's own vt+0x78; -1 when the class has no drift.
    int drift_baseline(const Entity& e, std::uint32_t index1, int g) const;
    // W51L21C: the same for an explicit class (a re-made / hired record reads as its new class).
    int class_baseline(const Entity& e, int cls, int g) const;
    // A keeper's +0x20 baseline, 0x5A4520 (vt+0x78 of the M base): the 8-bit
    // (hostility[g] + Constants[63] + (turf ? 0 : 0x14) - fear[g]), the turf test 0x6096B0 at
    // block (bx, by) (a minted keeper's Pos is still (-1, -1): block (0, 0)).
    std::uint8_t keeper_crime_baseline(const Cell& c, int g, std::uint32_t bx,
                                       std::uint32_t by) const;
    // 0x5A40E0, rollover step 30: every keeper's +0x20[g] a quarter of the way to its
    // baseline at its own block (C division, clamped 0..255).
    void keeper_crime_drift();
    void sync_keeper_crime_base();
private:
    // The person weekly reset's notoriety step (0x460300 step 5:
    // +0x7C -= +0x7C/10, floor 0) — after the justice weekly, where retail's
    // member-list walks dispatch it (0x65FA00, after the police/FBI
    // weeklies).
    void run_weekly_person_upkeep();
    void step_service_age(Entity& e);   // 0x460300 f.97-f.99
    void run_city_list_weeklies();
    // The FBI laundering/fencing raid 0x4F6220 (the tail of the FBI
    // weekly's raid planner): stocked legal fronts whose tag-28 manager
    // falls under the zeal bar draw FBI-docket rows 0x3B/0x3C and a raid.
    void run_fbi_laundering_raids();
    // The FBI payroll crackdown 0x4F6750 (the FBI weekly's step 5,
    // ahead of 0x4F6220): arm on > 100 payroll officers, cull next week.
    void run_fbi_payroll_crackdown();
    // The weekly ownership census 0x669390 (0x65FA00 step 29) —
    // recounts every legal record's per-gang owned word (the 0x627C50
    // Market Share index) from the map's gang-hosted cells.
    void run_ownership_census();
    // 0x669390's racket words (+0x78 / +0x5E) and both per-gang totals.
    void run_racket_census();
    // The gang hosting a cell for the Market Share factor: a living
    // stationed runner's gang, else runner_gang (-1 = civilian / none).
    int cell_host_gang(const Cell& c) const;
    void drain_crime_alerts();
    // ---- knownness (Round-3 §5) -------------------------------
    // Load-time seeds (install replay + know-all ctors): civic classes
    // known to all, every gang's own rackets/runners/premises known to it.
    void seed_knownness();
    // The stock racket links (section 12 step 1 OptId #2 = cell+0x30,)
    // bound onto the grid at scenario load.
    void bind_stock_rackets();
    void bind_stock_hosts();
    // The 0x761CC0 Go Straight executor tail (counter start + the AI
    // stance writes); the 0x6CFB30 weekly re-check of the gate.
    void go_straight_effects(std::size_t g);
    void run_weekly_straight_check();
    // The four +1260 milestone generators (see news_lead()) and the
    // gang command's printed name (`FIRST `NICK' LAST`, upper-cased).
    void run_weekly_news_milestones();
    // See compose_front_page / news_front_page.
    bool front_page_ladder(const NewsDigest& d, NewsLead& out) const;
    void close_front_page();
    // LW1: the management screen's teardown clear (0x5FDDB0 L24 -> 0x602E80):
    // the event log 0x437D70 (order results, rival sightings) and every
    // cell's event byte. Run by begin_working_week(), or at the rollover
    // when no planning halt follows.
    void clear_week_event_log();
    // 0x596640 rows c, d and k + their leads (core/sim/news_sections).
    void run_weekly_news_justice();
    bool news_is_command(std::uint32_t index1) const;
    std::string news_story_name(std::uint32_t index1) const;
    std::string news_person_type_name(std::uint32_t index1) const;
    // 0x596640 rows b + h into news_death_lines_ (the death book
    // must still hold the closing week: call before telemetry_.reset_week).
    void run_weekly_news_deaths();
    std::string news_command_name(std::size_t g) const;
    // The same name for an explicit command index1 (a fallen or a new boss).
    std::string news_command_name_of(std::size_t g, std::uint32_t b1) const;
    void run_begin_phase0();   // 0x7669D0 phase 0 extras
    // The weekly writers: interrogation of held rival captives (retail:
    // the interrogation record list walked by the gang tick 0x6CFB30) and
    // the newspaper's venue reveals (0x596640: this week's cat-13/14
    // construction/completion venues, 11x11 rival-presence suppression).
    void run_weekly_knowledge();
    // GOC_STATE_HASH instrument (diff-driven method): opt-in gate +
    // the per-subsystem hash row emitter (digest + mid-week lattice).
    static bool state_hash_rows_enabled();
    void log_state_hash_row(const char* tag);
    // Halt-purity instrument: one 64-bit digest over every section
    // except the informational hdr_meta (the parked-window drift detector's
    // comparison key; see advance()'s planning early-return).
    std::uint64_t state_hash_combined() const;
    void run_police_raids(bool dispatch = true);
    void fbi_raid_dispatch(const CrimeEvent& c, IRng& rng);   // 0x4F6ED0
    void install_fbi_raid_hooks();
    std::vector<std::pair<std::uint16_t, std::uint16_t>> raid_pass_cells_;   // abstract arm, per pass
    void report_premises_to_fbi(Cell& cell);   // 0x4F7750
    // GOC_QA_FORCE_RAID one-shot plant for one gang (TEST-ONLY
    // hardened): operational premises + one stationed hood + suspect-bound
    // cell-varied crimes that survive the justice pass and the save/load.
    void qa_force_raid_plant(std::size_t gang_index);
    // Squad lifecycle (world.cpp police seams): the weekly
    // trigger's squad dispatch (false = no force could muster — the caller
    // falls back to the abstract resolution), the per-tick pump wrapper
    // (squad phase machine + the execute step), and the raid resolution
    // itself (0x4F6ED0 occupant flags + teardown + notify-22 telegram +
    // 0x585CB0 arrest pairing). case_serial is the F.B.I.
    // docket crime the raid answers, the detail's +0xBC (RaidSquad::case_serial).
    // (a): with `detail` the squad is the raid detail's agents (street bodies,
    // fbi_raid_bodies) instead of police reserves.
    bool dispatch_police_raid_squad(Cell& target, std::size_t gang, std::uint32_t case_serial,
                                    FbiDetailRec* detail = nullptr);
    // (a): a street body for the lead (tag 20, the detail) and each man (tag 19)
    // at the copied agent positions. A retired body is taken again, else a new person is made.
    // Returns the entity indices, the lead first.
    std::vector<std::size_t> fbi_raid_bodies(const FbiDetailRec& rd, int col, int row);
    // (a, b): the raid detail disbanded (0x580360 @L455): the squad that answers
    // its crime is dissolved (members on foot, their legs cleared) and the bodies are retired.
    void fbi_release_raid(const FbiDetailRec& detail);
    bool fbi_dept_pos6(int& col, int& row) const;
    void fbi_issue_car(FbiDetailRec& detail, bool van, IRng& rng);
    void pump_police_raid_squads(int scale);
    void execute_police_raid(RaidSquad& sq, bool refused = false);   // refused: the dest gate said no
    // (0x7477D0): the dest test 0x609CF0 (reduced) and the phase-3
    // entry (notify 22 + sound 12).
    bool raid_site_ok(const RaidSquad& sq) const;
    // 0x584940's tail (the press record, window bit 0x80).
    bool raid_book_site(Cell& c);
    // The occupant's vt+0x104 against the detail (0x4D9FB0 case 0x14).
    bool raid_surrenders(std::size_t who, const RaidSquad& sq, bool as_head = false);
    int raid_detail_agents(const RaidSquad& sq) const;
    // The same vt+0x104 decision with the detail's live agent count and the man it engages
    // (0 = none) given directly (the police squad's challenge 0x7496F0).
    bool surrenders_to(std::size_t who, int agents, std::uint32_t engage1, bool as_head);
    // A class 28 / 31 captive's submit (0x4D9FB0 / 0x49A530
    // LABEL_102): his gun and his +0x114 crew's go, the crew are held and walk to the detail.
    void raid_hold_crew(std::size_t captive, std::size_t officer, std::uint32_t record1 = 0);
    // Stages 3 / 4: the challenge's 0x68 record (police_look.cpp).
    std::uint32_t challenge_record(std::size_t owner, std::size_t man,
                                   const std::vector<std::uint32_t>& members);
    void raid_arrive(RaidSquad& sq);
    // Stage 3: 0x585CB0's tag-30 arm on a gang command (0x4616D0 for
    // class 30, the +0xF8 list, the docket look-up and the station move); his per-tick slot
    // 0x462F30 (the held commands' release when the holder is gone); the justice weekly and
    // the World's half of the F.B.I. custody walk 0x4F4340 (goal deletes, home moves).
    void raid_hold_command(std::size_t i, const RaidSquad& sq);
    void run_justice_weekly_core();
    void run_weekly_politics();
    // The 0x4BD310 election tick and the 0x6CFB30 campaign-upkeep
    // stanza, both ahead of the finance core.
    void run_weekly_election();
    void police_force_toward_chief();   // 0x56D5E0 f.175-f.191 force blend
    void run_weekly_campaign_upkeep();
    void run_weekly_population();
    void reset_drop_ride(std::size_t i);   // (A)
    void weekly_order_flag_mask();   // 0x663A00 step 34
    int run_recruit_supply(bool rebind = true);   // S25: 0x661160 (weekly, city build)
    long long supply_building_key(std::uint32_t col, std::uint32_t row) const;   // S26
    void destroy_person(std::size_t i);   // S26: J9 0x660E60's vt+0x08 (a tombstone)
    void custom_scene();                        // A custom game's settings on a ready-made map
    void hold_back_cast();                      // The game's leader and crew are not for hire in it
    void seat_cast(bool on_map);                // And they take their places
    void order_ended(const EndedOrder& eo);     // what the world makes of an order's end
    void custom_first_day();                    // the stances the gangs start with
    int people_tenths() const;                  // tenths of a rival's income hits that go after a man
    // (GOCS v96): rebuild a pre-v96 writer's synthetic driver
    // block at store slot `at` (unbound), moving the load-built indices past it (the
    // press walkers, the spies, the L6 reserve). Returns the block size, 0 when none fits.
    std::size_t insert_legacy_driver_block(std::size_t at);
    void rebuild_hood_list();             // S27: city+0x64 from the L5 records
    NameRoller names_roller_{nullptr};   // city+0x1210, saved (GOCS v184)
    std::uint32_t person_id_counter_ = 1;   // city+0x16F4, saved (GOCS v184)
    int run_hood_top_up(const GeneratedBoot* boot = nullptr);                // 0x661160 (the supply's head)
    void mint_gang_candidates();          // 0x6CFB30 (the gang weekly's candidate)
    void hood_wander_one(std::uint32_t i1);   // PERACTOR S1: one hood of run_hood_wander
    void run_hood_wander();               // S27: 0x6F22D0 (heavy phase)
    void witness_keeper_pass();           // The keepers' update (0x5A40A0), ahead of the persons
    void emit_seen_rival_posts(const std::vector<WitnessPost>& posts);
    void run_person_updates(int scale);
    void run_press_orgs(int scale);   // gaps1to1 r15: 0x6EFCE0 per org, at the orgs' slot of 0x663EF0's walk
    std::vector<std::size_t> person_update_order(const std::vector<char>& hood, std::size_t* org_slot = nullptr) const;   // S2 / S3 / S5: one update per man, retail's list order (heavy phase)
    // The race record machine — ElectionRace_Begin 0x4BCD00, the
    // RefreshCandidates 0x4BD090 drop/top-up, the 0x4BD310 principal
    // top-up, the phase-6 resolution and the phase-7 reset.
    void election_begin_race(bool by_death);
    void election_refresh_candidates();
    void election_top_up_principals();
    void election_resolve();
    void election_reset_race();
    std::uint32_t election_draw_official();   // the top-up walk (first undrafted, never mints)
    std::uint32_t election_begin_draw();      // 0x4BCD00's A / B walk
    std::uint32_t mint_official(bool drafted);   // 0x486F90 + 0x4870E0

    // ---- police department staffing ----------------------
    // The department is FIVE role rosters formed weekly from the constable
    // pool (0x56D5E0 step 11, the six formers, in the fixed order guard
    // +0x118 -> station posts +0x198 -> patrol +0x138 -> investigations
    // +0x158 -> backup +0x178): guard/patrol sizes come from the
    // business-type bytes +0x47..+0x4A (Economics "mn/mx Pl G", "mn/mx Pl
    // P"), post sizes from byte +0x80 ("Mn POut"); the remainder waits
    // inside the station as the backup/pool reserve. Officers pulled onto
    // arrests fall back to the reserve and are re-rostered next weekly.
    struct PoliceStation {
        std::uint16_t col = 0, row = 0;   // the roster stack cell (dept HQ pos)
        int baseline = 0;                 // scenario-baked force count
    };
    // Squad-role rosters (the five CLists; role byte per duty record).
    enum PoliceRole : std::int8_t {
        kPoliceReserve = 0,        // constable pool +0x1B8
        kPolicePatrol = 1,         // patrol details +0x138 (+ authored beats)
        kPoliceGuard = 2,          // guard details +0x118
        kPoliceStationPost = 3,    // station posts +0x198
        kPoliceInvestigation = 4,  // investigation details +0x158
        kPoliceBackup = 5,         // backup squads +0x178
    };
    static constexpr int kPoliceBackupSquads = 16;   // 0x576F50 `Block = 16`
    struct PoliceDuty {
        std::int8_t role = 0;             // PoliceRole
        std::int16_t station = -1;        // police_stations_ index (-1 = none)
        bool authored = false;            // scenario beat (never re-rostered)
        // A station post man's un-jittered set-down ring point (test view;
        // transient, not in the save).
        std::int16_t ring_col = -1, ring_row = -1;
        std::int8_t ring_sx = 0, ring_sy = 0;
    };
    std::vector<PoliceStation> police_stations_;
    std::unordered_map<std::uint32_t, PoliceDuty> police_duty_;
    mutable PoliceSquads police_squads_;   // A: the five lists + the pool (GOCS v181)
    // Lane squads r17 (GOCS v275): the F.B.I. detail's car (+0xB4) by escorting officer (index + 1 ->
    // the raid squad's car index + 1), noted when the detail's goal 32 is given (execute_police_raid).
    std::map<std::uint32_t, std::uint32_t> fbi_detail_car1_;
    std::vector<std::uint32_t> car_arrivals_;   // cars whose arrival call (code 6) came since the last person update; transient
    // Officers currently pulled off their duty by an arrest/alert; the
    // per-tick shepherd restores them when their order queue empties.
    std::vector<std::uint32_t> police_pulled_;
    std::vector<PoliceDetailRecord> police_details_;
    static bool is_police(const Entity& e) {
        return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20 && !e.detached;
    }
    int nearest_police_station(int col, int row) const;
    void seed_police_duty();              // load(): stations, roles, beat orders
    // Ride (ledger2 row 5): park one police-liveried tag-13 car
    // per precinct at load — the fleet the raid squads ride (scenery when
    // idle). Deterministic + RNG-free, keyed to the police officer stacks, so
    // the POSITIONAL entity count is a pure function of the map (save
    // round-trip). Runs with the ambient/garage cohorts, before the binds.
    void seed_police_cars();
    // Set up the police-car ride for a just-formed squad: pick
    // the free precinct fleet car, start the leader's ride to the site
    // (DrivingSystem), and hide the other members in the occupant bank.
    // Returns false (the squad walks — the documented fallback) when no
    // fleet car is free or no ride route exists.
    bool board_raid_squad(RaidSquad& sq);
    // Disembark a squad whose ride journey has completed (or aborted): the
    // members materialize at the site kerb (occupant-bank setPos model) and
    // the Travel phase's assembly resumes.
    void disembark_raid_squad(RaidSquad& sq);
    void police_mark_pulled(std::size_t entity_index);
    void police_restore_duty(bool force_snap);   // shepherd / weekly upkeep
    void police_snap_home(std::size_t entity_index, const PoliceStation& st, bool weekly = false);
    void police_weekly_upkeep(bool new_city = false);          // dept weekly: pool + the 6 formers
    void police_form_details(bool new_city = false);           // the five squad-role rosters
    void police_scene_build(bool has_mayor = false);            // Mayor roll + the build pass
    static bool is_police_backup_car(const Entity& e);
    // Lane squads r12 (0x576B30): an investigation squad's own car. The recode keeps
    // them as a positional cohort of kPoliceInvestigationCars cars (id 0xFAxxxxxx, source
    // kPoliceSource) that stand dead (not made) until a squad is formed, as the backup squads'
    // cohort stands for 0x576F50's `new 0x168`. 0x5737D0 may need another runtime
    // slot. The former issues the first free one (alive, parked from HQ = vt+0x3C onto
    // the department's Pos6 +3816, mounted: +0x54 |= 4 = adopt_gang_car) and stores it on the
    // squad's +0xB8 (PoliceSquad::car_index1); a squad that is gone gives it back.
    static constexpr int kPoliceInvestigationCars = 40;   // 0x576B30 L37: room = 40 - the list's count
    static bool is_police_investigation_car(const Entity& e);
    void police_park_squad_car(std::size_t i);
    // Lane gaptraffic r24: the department's Pos6 +3816 (+0xEE8), the point retail's vt+0x3C sets the formers'
    // cars down from. A stock scene's is the police record's (0x44D4F0, extras_.force.police_hq_*);
    // a generated city's is the Police HQ door city+9200 (0x56D040 @0x56D0DC, JusticeSystem::chief_post(0)).
    // False: neither is known.
    bool police_dept_pos6(int& col, int& row) const;
    void police_issue_investigation_car(std::uint32_t head1);
    void police_release_investigation_cars();
    void police_take_squad_car(std::uint32_t head1);   // 0x7425E0 @0x742795-@0x742810
    // 0x744A70 (the squad's move, vt+0xE8's gate 0x4BFE00) for a squad with a car: true when a car
    // goal was started (the head's ride to the cell, each +0x98 man on a goal 10 of his own).
    bool police_squad_ride_start(std::size_t head, int col, int row);
    // Lane squads r12: 0x746950 phases 0 / 1 (@0x746A.. 0x401B5E per man, the hand-off vt+0xC8):
    // each man holding the squad's escort copy is routed to the cell the head walks to.
    void police_squad_route_men(std::size_t head, int col, int row, bool copy);
    // Lane squads r15 (0x746950 phase 0 @0x7469C7 / 0x5737D0, code 6 0x745E70, case 2 @0x746E6C):
    // the arrest escort's car. send: the squad's car (+0xB8), else a new one at the station point
    // (the investigation cohort's, police_issue_investigation_car), 0x617010 to the cell; false when
    // there is none to send. arrived: the mover called the car's riders this tick. seat: the
    // captive's car word (+0x154, classes 28 / 31) := the squad's car.
    bool police_escort_car_send(std::size_t head, int col, int row);
    bool police_escort_car_arrived(std::size_t head) const;
    void police_escort_car_seat(std::size_t head, std::size_t captive);
    // Lane squads r17 (0x583DC0, the F.B.I. detail's twin; GOCS v275): the same three calls on the
    // detail's own car (+0xB4), the raid squad's car noted per escorting officer (fbi_detail_car1_).
    bool fbi_escort_car_send(std::size_t head, int col, int row);
    bool fbi_escort_car_arrived(std::size_t head) const;
    void fbi_escort_car_seat(std::size_t head, std::size_t captive);
    bool escort_ride(std::size_t head, std::size_t captive, bool fbi, int col, int row);
    int police_end_roll(int col, int row, int base, int other, bool y_axis);   // 0x562990's roll
    void police_disband_backup();
    // E / G: the weekly disband of every squad (0x7425E0's arms), and the head-death sweep (0x7450F0).
    void police_disband_squads();
    void police_squads_reconcile();
    std::uint32_t replace_fallen_head(std::uint32_t head1);
    void pump_police_backup(int scale, const std::vector<std::uint32_t>& held_heads);
    struct PoliceBackupSquad {
        std::uint32_t head = 0, car1 = 0;
        std::vector<std::uint32_t> men;
        std::uint8_t phase = 0;           // 0 next leg, 1 riding, 2 walking the rest
        std::uint8_t retry = 0;           // the Stop(0, 48..111) wait of 0x7476E0
        std::uint16_t dest_col = 0, dest_row = 0;
    };
    std::vector<PoliceBackupSquad> backup_squads_;   // saved (GOCS v118); older saves rebuild
    bool backup_dirty_ = false;
    int police_beat_budget(int committed) const;   // 0x577450 + 0x4C3190
    bool police_scene_built_ = false;     // not saved; set by a save load
    bool police_building_ = false;        // inside the scene-build pass
    const data::EconomicsRow* police_econ_row(const Cell& c) const;
    bool police_anchor_cell(const Cell& c) const;   // 0x5C4610
    std::vector<const Cell*> police_anchor_cells() const;
    std::int64_t gang_movable_wealth(std::size_t g) const;
    std::int64_t cell_wealth(const Cell& c, int gi) const;
    // The city power share city+0x2598.. (0x6608E0).
    PerGang<std::int32_t> power_share_{};
    // B: gang g's 0x6CFB30 returned at its HQ check this rollover (the command died),
    // so the rest of its gang weekly (finance core, HoF high-water marks) is skipped. Transient:
    // set and read inside one rollover, never saved.
    PerGang<bool> hq_returned_{};
    // intel_[me][rival] (0x6DEED0; transient, rebuilt in
    // every run_weekly_gang_ai before the attack planner reads it).
    PerGang<PerGang<RivalIntel>> intel_{};
    PerGang<GangStrategy> strategies_{};   // (gang+0x344)
    // (1): the city+0x44 newspaper orgs (section-5 L4).
    std::vector<NewspaperOrg> newspaper_orgs_;
    // GAPMISC r3: a generated org's POI index (0x654C50 step 18's creation order,
    // 0..3 = its quadrant of the city, @0x655588-@0x6556C6), -1 for none; parallel to newspaper_orgs_.
    std::vector<int> newspaper_poi_index_;
    // The orgs' tag-25 walkers. Records at load, the patrol from finalize_load.
    std::vector<goc::data::MobileRecord> reporter_org_records_;
    std::vector<std::vector<goc::data::MobileRecord>> reporter_records_;
    ReporterPatrol reporters_;
    void ai_stop_winner(std::size_t g);
    void ai_stance_machine(std::size_t g);
    void ai_rebuild_intel(std::size_t g, int only = -1);   // 0x6DEED0, on one rival or on them all
    // The finance cores' order-result report moves (the
    // head weekly 0x48E140's vt+0x160 report, 0x49B700 / 0x4C7DE0) ahead of
    // the remit, returning each gang's pre-fill {+0x838, +0x83C}; and the
    // per-rival income classifier 0x6DF4C0 after it.
    PerGang<std::array<std::int32_t, 2>> run_weekly_takings_reports();
    void run_weekly_income_classifier(
        const PerGang<std::array<std::int32_t, 2>>& pre_fill);
    // The WeeklyAIThink step-4 hostility-window fold:
    // re-add ALL FOUR aged event rows into the live hostility (floor 106
    // after each add), then age the window (head -> aged, head zeroed).
    void ai_fold_hostility_window(std::size_t g);
    void increase_protection(std::size_t g);
    void ai_recruit(std::size_t g);
    // S24: 0x6F9F60, the listed man covers a failed kind of the +0x828 mask.
    static bool ai_hire_covers_failed_kind(const Entity& e, std::uint32_t mask);
    // A planned order's group key (the creating
    // task's serial, 0x6751F0 item +4) and its task priority (+0x54 = task
    // +0x40).
    struct AiPlanTag {
        std::uint32_t key = 0;
        int prio = 0;
    };
    // One AI team's week: its men (the lieutenant first) and the orders its
    // 0x4917D0 week kept, each bound to the man of its bin-grid row.
    struct AiTeamWeek {
        std::vector<std::size_t> men;
        std::vector<CapturedOrder> orders;
        int promoted = -1;   // teamsched r10: AiGroup::promoted (the +0xFC append order)
    };
    // The gang's free field units, as the weekly planner drafts them.
    std::vector<std::size_t> ai_field_units(std::size_t g) const;
    // C19 follow-up 1: Assets' staff pay 0x4B4D40 (wage := demand on the budget).
    void ai_staff_pay(std::size_t g);
    // Task 41's payroll prune 0x4B4AE0 (thunk 0x408F85), ahead of the staff pay.
    void ai_payroll_prune(std::size_t g);
    // Task 21 Sell Empty Land 0x691C20 (the cheapest owned Lot, sold through 0x6D8E60).
    // True when a Lot was picked (the task's 2), sold or not.
    bool ai_sell_empty_land(std::size_t g);
    // (lane gaps1to1 r3): task 13 Sell Business 0x6918C0 (true: a kept list,
    // the task's 2; false: none, 0).
    bool ai_sell_business_6918C0(std::size_t g);
    // 0x6D8E60's type-3 / 9 / 6 / 7 arms on a master `c` gang `g` occupies through a posted man
    // (vt+0x58, vt+0xA8 class 28 whose +0x74 is the seller): the sale value banked (+0x514 cash,
    // +0x4F8 sales lane) and the cell left as vt+0xE8 leaves it. The value sold, or -1 (refused).
    int gang_sell_cell_6D8E60(Cell& c, int g);
    // S14: 0x6D7080's lieutenant quota over the pool 0x6D6DA0 left: the
    // men it makes lieutenants of fresh teams, taken off `pool`.
    std::vector<std::size_t> ai_quota_lieutenants(std::size_t g, std::vector<std::size_t>& pool);
    // 0x6D4690 (world.cpp): groups, men, one 0x4917D0 week per
    // team. `planned` keeps what the teams kept.
    std::vector<AiTeamWeek> ai_bind_week(std::size_t g, const std::vector<std::size_t>& units,
                                         std::vector<CapturedOrder>& planned,
                                         const std::vector<AiPlanTag>& tags,
                                         bool* recruit_flag_out = nullptr);
    // S23 / S24: task 30 0x6760B0's site test (0x675F50 on one cell).
    bool ai_recruit_site(const Cell& c, std::size_t g);   // Past 0x609F40
    // S24: the Recruiting orders one call of task 30 plants (see world.cpp); `marked_out`
    // gets the count of marked sites (0x6760B0 returns 2 when it is above 0).
    std::vector<Order> ai_recruit_batch(std::size_t g, int* marked_out = nullptr);
    // S24: 0x568160(kind), the cell capacity of one week's order of that kind.
    int ai_order_capacity(OrderKind kind) const;
    int ai_extort_pool_cap() const;
    // S23: 0x6D4690 step 7, the recruit wave over this week's quota teams.
    void ai_recruit_wave(std::size_t g, std::size_t pool_count,
                         const std::vector<std::size_t>& quota_men,
                         std::vector<AiTeamWeek>& teams);
    // One meeting per team (the AI's muster).
    void prepare_ai_teams(std::size_t g, const std::vector<AiTeamWeek>& teams);
    void commit_ai_team(std::size_t g, AiTeamWeek& team);
    void muster_ai_teams(std::size_t g, std::vector<AiTeamWeek> teams);
    // Tasks 39 Recruit Lawyer (tag 27, 0x676D60)
    // and 53 Recruit Accountant (tag 26, 0x6768D0). Fills the gang's
    // +0x48C / +0x488 slot from a known candidate; else, once per
    // strategy, the site batch (ai_specialist_batch).
    // Returns 2 hired, -1 "dear" (the caller plants child 1 GainMoney {*dear_value}
    // and, if it does not return 1, runs the batch), 0 otherwise (the batch is the caller's).
    int ai_recruit_specialist(std::size_t g, std::uint8_t tag, int* dear_value = nullptr);
    // 0x6753B0 (thunk 0x402A8B): up to 10 area orders of `kind`, crew 1, each filled
    // by the 0x6756F0 tour from `pool`; an empty area ends the batch.
    std::vector<Order> ai_area_batch(std::size_t g, OrderArea& pool, OrderKind kind) const;
    // The 0x676D60 / 0x6768D0 site scan + batch. Returns 3 when the once-per-turn
    // latch (+0x49 / +0x4A) is already set (retail: +0x44 := 1, return 2), 1 with marks > 0
    // (`batch` filled), else 0. `*marks` gets the marked-cell count.
    int ai_specialist_batch(std::size_t g, std::uint8_t tag, std::vector<Order>& batch,
                            int* marks);
    // Retail 32 FBI's gate (0x4B1D50): the FBI department's
    // pressure dword fbi+0x190+4·g is positive.
    bool ai_fbi_watch(std::size_t g) const {
        return g < gang_slots() && justice_.fbi().pressure[g] > 0;
    }
    // A filled +0x488 / +0x48C slot (the election gate's liveness test).
    bool ai_specialist_live(std::uint32_t index1) const {
        const auto& ae = entities_.all();
        return index1 > 0 && index1 <= ae.size() && ae[index1 - 1].alive;
    }
    // Task 45 (0x4B76B0). Returns the GainMoney child's sum (L141: unarmed x the pistol
    // word) when the budget could not arm every unarmed man, else 0.
    long long ai_buy_weapons(std::size_t g);
    void ai_buy_vehicles(std::size_t g);   // task 46 (need-vehicles flag)
    // Plans into the week's captured-order list (released by the crew
    // meetings); `planned_per_unit` tracks the round-robin fill.
    // The planner's unit slots, the free men repeated (CHOICE: the bound,
    // past any week's planting).
    static constexpr std::size_t kAiPlanSlots = 1024;
    // The week's order list as the attack handlers see it.
    struct AiPlanCtx {
        std::vector<std::size_t>& units;
        std::size_t& u;
        std::vector<CapturedOrder>& planned;
        std::vector<int>& per_unit;
    };
    std::vector<AiAttackNote> ai_attack_notes_;
    void ai_note(std::size_t g, std::size_t target_gang, int task, const Order& o);
    void ai_attack_order(AiPlanCtx& c, const Order& o);
    int ai_attack_gl(std::size_t g, std::size_t target_gang, AiPlanCtx& c);   // 1 / 2 / 0
    bool ai_attack_people(std::size_t g, AiPlanCtx& c);   // 0x73B3A0's weighting and plant
    void ai_attack_income(std::size_t g, std::size_t target_gang, int child,
                          AiPlanCtx& c);
    bool ai_attack_protection(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    bool ai_scatter_point(int& col, int& row, int r);   // 0x60B040
    void ai_point_off_gang(int& col, int& row);         // 0x60DCC0
    std::vector<const Cell*> ai_rob_candidates(std::size_t g);
    // Task 6's site rank 0x692140 on the site (bx, by) for the
    // illegal kind (the class 0..4 and its host, a part possible), and task 15's spiral test
    // 0x690F50 on one cell; both run 0x609F40 with its draw on `rng`.
    int ai_illegal_site_rank(std::size_t g, std::uint32_t bx, std::uint32_t by, int kind,
                             IRng& rng, const Cell*& host);
    bool ai_extort_site(std::size_t g, int x, int y, IRng& rng);
    // Task 3 Buy Legal's reads (0x6958E0). The 0x68FDD0 gate
    // (true: the gang runs more than half of its turf's type-3 cells), the frontier scan
    // 0x68FAD0 (out null: any cell found) / 0x68FF20 (every cell found, in scan order; both
    // run 0x609F40 with its draw on `rng`), the sort key 0x6906E0 on two legal kinds and the
    // price vt+0xE0 (0x626CA0 on the master).
    bool ai_buy_legal_gate(std::size_t g) const;
    bool ai_buy_legal_scan(std::size_t g, IRng& rng, std::vector<const Cell*>* out);
    int ai_legal_kind_cmp(std::size_t g, int a, int b) const;
    // 0x6934A0 (thunk 0x4059A2), the host kind of tasks 6 / 43 (150 when no host).
    int ai_setup_host_kind(std::size_t g, int ill, const Cell& host, IRng& rng) const;
    void ai_buy_legal_sort(std::size_t g, std::vector<const Cell*>& list, IRng& rng) const;
    std::int64_t ai_legal_price(const Cell& c) const;
    // Task 41's 0x4B5DA0 reads and moves, and task 43's site lists.
    //  - ai_premises_list: the gang's type-2 list +0x1FC (the premises it owns, store order);
    //  - ai_rival_knows: the vt+0x90(i) loop over i = 0..3 less the gang's own +0xF8;
    //  - ai_cell_flag20 / ai_cell_works: vt+0x88 & 0x20 and vt+0xC8 (0x5275A0 / 0x5268B0);
    //  - ai_move_hq: 0x6DBC70 (the HQ +0x2D0 and the setPos 0x5D1E50 of the command and
    //    every man on the lists, with the home bytes); ai_move_hideaway: 0x6DBC40;
    //  - ai_new_hq_sites: 0x692710 (sweep 0) / 0x692ED0 (sweep 1), the site blocks in list
    //    order, packed (by << 16) | bx.
    std::vector<Cell*> ai_premises_list(std::size_t g);
    // The same list, read-only (the booking's 0x499820 start reads the Office premises).
    // Scratch between ticks of one pump. Cache candidates only. The
    // consumers still read all live keeper and premises state in store order.
    void index_tick_cells() const;
    mutable std::vector<std::size_t> tick_premises_, tick_keepers_, tick_runners_;
    bool in_sim_tick_ = false;
    mutable bool tick_cells_valid_ = false;
    mutable std::uint64_t squares_indexed_ = 0;   // CityGrid::squares_handed_out() when they were listed
    mutable std::uint64_t indexed_revision_ = 0;
    bool walk_layout_valid_ = false;
    std::uint64_t walk_revision_ = 0;
    std::uint64_t squares_seen_ = 0;   // CityGrid::squares_handed_out() at the end of the last advance()
    std::vector<const Cell*> ai_premises_view(std::size_t g) const;
    bool ai_rival_knows(std::size_t g, const Cell& c) const;
    bool ai_cell_flag20(const Cell& c) const;
    int ai_cell_works(const Cell& c) const;
    void ai_move_hq(std::size_t g, const Cell& office);
    // gapai: Gang_ai_meetings 0x6D6390, the last step of every gang's turn (0x6D6860 / 0x6D6070),
    // with Lieutenant_call_meeting 0x49C1A0 and the computer gangs' set-down 0x49CA80.
    void gang_turn_meetings(std::size_t g);
    void lieutenant_call_meeting(std::size_t g, std::size_t lt, int& slot);   // 0x49C1A0
    void ai_meeting_set_down(std::size_t g, std::size_t lt);                  // 0x49CA80
    bool spread_into_turf(int& col, int& row, int r, int g);                  // 0x60DD60
    void ai_move_hideaway(std::size_t g, const Cell& office);
    std::vector<std::uint32_t> ai_new_hq_sites(std::size_t g, int sweep) const;
    bool ai_stop_winning(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    bool ai_attack_tour(AiPlanCtx& c, const Order& o);
    // Assets' keeper pass 0x4B4500 (the count of the gang's racket keepers over its
    // tolerance; at band 0 it batches Intimidate over their cells when `c` is given) and the
    // bribe block 0x4B3C50 it gates: 0 nothing picked, 1 a kind-0x11 order planted,
    // 2 the price (*price_out) not under the budget.
    int ai_keeper_tolerance(std::size_t g, AiPlanCtx* c);
    int ai_assets_bribe(std::size_t g, AiPlanCtx* c, std::int64_t* price_out);
    // (2) (lane econ2): org `oi` on city+0x44 -> its own cell (+0x3E / +0x3F; the
    // office when the patrol has none) and true; off the list or no such org -> false.
    bool newspaper_org_home(std::size_t oi, int& col, int& row) const;
public:
    // Test hooks: the two Assets steps with no order list (the bribe's order is returned).
    int debug_ai_keeper_tolerance(std::size_t g) { return ai_keeper_tolerance(g, nullptr); }
    int debug_ai_assets_bribe(std::size_t g, Order* out, std::int64_t* price_out) {
        std::vector<std::size_t> units{0};
        std::size_t u = 0;
        std::vector<CapturedOrder> planned;
        std::vector<int> per(1, 0);
        AiPlanCtx c{units, u, planned, per};
        const int r = ai_assets_bribe(g, &c, price_out);
        if (out && !planned.empty()) *out = planned.front().order;
        return r;
    }
    // V3: the keeper pass with a plan of `units` men; the planted orders in plan
    // order.
    int debug_ai_keeper_pass(std::size_t g, std::vector<Order>* out, std::size_t units = 64) {
        std::vector<std::size_t> men(units, 0);
        std::size_t u = 0;
        std::vector<CapturedOrder> planned;
        std::vector<int> per(units, 0);
        AiPlanCtx c{men, u, planned, per};
        const int r = ai_keeper_tolerance(g, &c);
        if (out)
            for (const CapturedOrder& p : planned) out->push_back(p.order);
        return r;
    }

private:
    void ai_explore_blocks(std::size_t g, std::size_t target_gang, int task,
                           const OrderArea& blocks, AiPlanCtx& c);
    void ai_extort_territory(std::size_t g, std::size_t target_gang, int task, AiPlanCtx& c);
    Order ai_extort_tour(OrderArea& pool, int hq_c, int hq_r,
                         OrderKind kind = OrderKind::ExtortBusiness) const;
    void ai_patrol_territory(std::size_t g, std::size_t target_gang, int task, AiPlanCtx& c);
    // Each gang command's planner+0x57C (the blocks task 29 has scouted this turn),
    // W x H blocks, runtime only (no retail serializer); cleared every rollover (0x6CFB30 f.867).
    PerGang<OrderArea> ai_scout_marks_{};
    void ai_patrol_batch(std::size_t g, std::size_t target_gang, int task,
                         const OrderArea& blocks, int per_order, AiPlanCtx& c);
    void ai_attack_robbery(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    const Cell* ai_donate_site(std::size_t g);   // 0x4B3360
public:
    const Cell* debug_donate_site(std::size_t g) { return ai_donate_site(g); }   // pin
private:
    int ai_plan_scouts(std::size_t g, int nibble, std::vector<std::size_t>& units,
                       std::size_t& u, std::vector<CapturedOrder>& planned,
                       std::vector<int>& planned_per_unit);
    void push_week_stat();
    void append_report_rows(std::uint32_t first, std::uint32_t n, std::uint32_t back_of_first);
    // The hire register 0x6D8D10 on an existing man for gang g, and the
    // human weekly's release of the unhired (0x6D6860 @0x6D6A28-@0x6D6AA0).
    void hire_register(std::size_t entity_index, std::size_t g);
    void release_human_recruit_lists();
    void seed_premises_owners();

    // A moved or copied World re-anchors its systems (the grid / store / gangs / world-context
    // pointers inside movement_, traffic_, civilians_, driving_ and orders_ name the SOURCE's
    // members after a memberwise move; the fixtures return World by value, so every system hook
    // that was not routed through reanchor_systems read a moved-from World - the b24 /
    // w51l25 / r10 segfaults in OrderSystem::log_dead). MUST stay the LAST data member: the
    // implicit move / copy constructors and assignments run its hook after every other member
    // is in place, and the hook finds its owner from its own offset.
    struct ReanchorOnMove {
        ReanchorOnMove() = default;
        ReanchorOnMove(const ReanchorOnMove&) { fire(); }
        ReanchorOnMove(ReanchorOnMove&&) noexcept { fire(); }
        ReanchorOnMove& operator=(const ReanchorOnMove&) { fire(); return *this; }
        ReanchorOnMove& operator=(ReanchorOnMove&&) noexcept { fire(); return *this; }
        void fire();
    } reanchor_on_move_;
    static std::ptrdiff_t reanchor_offset_;   // &reanchor_on_move_ - this, set by World()
};

}  // namespace goc::core
