// The settings of a custom game (the main menu's New Custom Game). Not in the original.
//
// One table describes every setting; the setup screen, the presets, the save, the match message and the
// checks are all made from it. A setting nobody changed has the original's value, and a game with nothing
// changed carries no CustomGame at all: it is a normal New Game. What each setting does to the game's
// tables is in rule_tables.cpp; the rest is read where a city is started (Session, city_gen, World).
#pragma once

#include "data/gangs.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace goc::core {

// In the order of the table in custom_rules.cpp. Files hold the keys, so the order may change.
enum class Rule : std::uint8_t {
    // City
    MapWidth, MapHeight, River, Railway, People, BusinessBlocks,
    // Rivals
    Gangs, Attitude, FirstDay, RivalsKill, RivalMoney, RivalHoods, RivalBusinesses, RivalCars,
    // Your gang
    Money, Hoods, Businesses, Cars,
    // Law
    Police, Patrols, Fbi, FbiIncome, PoliceHostility, BribePrices, Judges, Suspicion, CaseAgainst, CaseFor, ElectionBlocks,
    ElectionCost,
    // People
    OwnerFear, OwnerHostility, CitizenFear, CitizenHostility, Loyalty, SplitLoyalty, RecruitEase,
    // Money
    Economy, LegalProfit, IllegalProfit, ExportPay, Protection, Wages, RunningCosts, SetupCosts, LandPrice,
    ArmsPrices,
    // Time
    WeekLength, OrderTimes, ExtortTime, CollectTime, RecruitTime, ExploreTime,
    // Combat
    HitChance, DeadlyShots, BlowDamage, Dynamite,
    // Game rules
    Goal, GoalBlocks, GoalWealth, GoalWeeks, FixOriginalBugs,
    // Easter eggs
    TeamNames, FailedOrders, HistoricalRivals,
    // Extra stock at headquarters, applied once when a city starts.
    TwinPistols, Shotguns, Rifles, TommyGuns,
    RivalTwinPistols, RivalShotguns, RivalRifles, RivalTommyGuns,
    HqSpacing,
    kCount
};
inline constexpr std::size_t kRuleCount = static_cast<std::size_t>(Rule::kCount);

enum class RulePage : std::uint8_t { City, Rivals, You, Law, People, Money, Time, Combat, Goals, Eggs, kCount };
const char* rule_page_name(RulePage page);

// Rule::Goal: 0 to 3 are the original's victory types; 4 has no winner (the original has no such game).
inline constexpr std::int32_t kGoalNone = 4;
// Rule::Attitude: 0 to 3 are the original's. On a ready-made map the unchanged setting is the map's own, which is
// passive, so Normal has a number of its own there.
inline constexpr std::int32_t kNormalOnMap = 4;

enum class RuleKind : std::uint8_t {
    Number,    // 400
    Dollars,   // $6,000
    Percent,   // 150%: of the original's values
    Offset,    // +20: added to the original's values
    Times,     // x2
    Choice,    // one of `names`
};

struct RuleDef {
    Rule id{};
    const char* key = nullptr;            // in files; never change one that has shipped
    RulePage page{};
    RuleKind kind{};
    const char* label = nullptr;
    const char* help = nullptr;           // one line, for the bottom of the screen
    std::int32_t lo = 0, hi = 0, step = 1, stock = 0;
    std::array<const char*, 5> names{};   // Choice: lo..hi
};

std::span<const RuleDef> rule_defs();
const RuleDef& rule_def(Rule id);
const RuleDef* find_rule(std::string_view key);
// True for a setting that shapes a new city: a ready-made one has its own streets, shops and gangs.
bool rule_needs_new_city(Rule id);
// The value as a player reads it: "$6,000", "150%", "+20", "Aggressive".
std::string rule_value_text(const RuleDef& def, std::int32_t value);

// How many of one kind of business a new city gets, in percent of the original's number. 0 is none.
inline constexpr std::int32_t kAmountMax = 400;

// Single-player starting choices. Zero uses the city's normal roll for that field.
// A pair is stored on the higher numbered gang, indexed by the lower one.
struct RivalSetup {
    int leader = 0;    // 1-based row of DefaultHST
    int profile = 0;   // 1-based row of kGangCtorProfiles
    int cash = 0;
    int hoods = 0, businesses = 0, cars = -1;  // New cities. Zero cars is a valid choice.
    std::array<int, kMaxGangs> stance{};   // kStance... + 1
    // Per-rival policy towards the human. -1 keeps the original AI.
    int acceptance = -1;   // weekly chance in percent to take a friendlier offer
    int betrayal = -1;     // extra hostility when the player breaks a mutual pact
    bool operator==(const RivalSetup&) const = default;
};

class CustomRules {
public:
    using Amounts = std::map<std::string, std::int32_t, std::less<>>;

    CustomRules();
    std::array<RivalSetup, kMaxGangs> rivals{};
    int elite_hoods = 0;   // earned single-player cheat, extra 5-star recruits
    std::size_t rival_changes() const;
    std::int32_t get(Rule id) const { return v_[static_cast<std::size_t>(id)]; }
    void set(Rule id, std::int32_t value);        // brought into range
    void reset(Rule id);
    bool is_stock(Rule id) const { return get(id) == rule_def(id).stock; }

    // `kind` is the business's name in Economics ("Pool hall").
    std::int32_t amount(std::string_view kind) const;
    void set_amount(std::string_view kind, std::int32_t percent);
    const Amounts& amounts() const { return amounts_; }   // the changed ones only

    bool changed() const { return changed_count() != 0; }
    std::size_t changed_count() const;

    // "key=value" lines, the changed settings only, always in the same order: the same text is the same
    // game, so a match can compare it. A kind of business is "business:Pool hall=0".
    std::string text() const;
    // Every line must be a known key with a value in range. Otherwise nullopt, and `problem` says which.
    static std::optional<CustomRules> parse(std::string_view text, std::string* problem = nullptr);
    // For presets, which may come from another version: takes what it knows, reports the rest.
    static CustomRules parse_loose(std::string_view text, std::vector<std::string>* skipped = nullptr);

    bool operator==(const CustomRules&) const = default;

private:
    std::array<std::int32_t, kRuleCount> v_{};
    Amounts amounts_;
};

// How the rivals behave (0 passive, 1 normal, 2 aggressive, 3 random), in a new city or on a ready-made map.
std::int32_t rivals_attitude(const CustomRules& r, bool on_map);

// An edited data file that a game uses in place of the player's own, as plain text.
struct ModFile {
    std::string name;   // "economics.txt"
    std::string text;
    bool operator==(const ModFile&) const = default;
};

// One of the people the original's files name (core/rules/characters.h), or 0 for none.
using CharacterId = std::uint8_t;
inline constexpr std::size_t kCrewMax = 3;

// All that makes a game custom. A World holds one or none, and its save holds the same.
struct CustomGame {
    CustomRules rules;
    std::vector<ModFile> files;
    CharacterId leader = 0;                        // he leads in the player's place; never in a match
    std::array<CharacterId, kCrewMax> crew{};      // these start in the player's gang; never in a match
    bool cast() const { return leader != 0 || crew != std::array<CharacterId, kCrewMax>{}; }
    bool changed() const { return rules.changed() || !files.empty() || cast(); }
    bool operator==(const CustomGame&) const = default;
};

}  // namespace goc::core
