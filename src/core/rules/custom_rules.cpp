#include "core/rules/custom_rules.h"

#include <algorithm>
#include <charconv>
#include <iterator>

#include "data/gangs.h"

namespace goc::core {
namespace {

using enum RulePage;
using enum RuleKind;

// label: what the screen shows on the left. help: one line for the bottom of the screen.
// A city has at most 51 x 51 blocks: many records keep a square's place in one byte, 5 squares to a block.
constexpr RuleDef kDefs[] = {
    {Rule::MapWidth, "map_width", City, Number, "City width",
     "Blocks from west to east. The original's cities have 40.", 40, 51, 1, 40},
    {Rule::MapHeight, "map_height", City, Number, "City height",
     "Blocks from north to south. The original's cities have 32.", 32, 51, 1, 32},
    {Rule::River, "river", City, Choice, "River",
     "Whether a river runs through the city.", 0, 2, 1, 0, {"Random", "Yes", "No"}},
    {Rule::Railway, "railway", City, Choice, "Railway",
     "Whether a railway runs through the city.", 0, 2, 1, 0, {"Random", "Yes", "No"}},
    {Rule::People, "people", City, Number, "Citizens",
     "People on the streets, who are witnesses and recruits. A larger city gets more.", 500, 4000, 100, 2000},
    {Rule::BusinessBlocks, "business_blocks", City, Percent, "Business districts",
     "The room for shops and factories. 100% is the original's; the rest of the city is homes.", 25, 200, 25, 100},

    {Rule::Gangs, "gangs", Rivals, Number, "Gangs in the city",
     "All gangs together, yours included. The original has 4.", 2, kMaxGangs, 1, kGangs},
    {Rule::Attitude, "attitude", Rivals, Choice, "Opponents",
     "How the other gangs behave.", 0, kNormalOnMap, 1, 1, {"Passive", "Normal", "Aggressive", "Random", "Normal"}},
    {Rule::FirstDay, "first_day", Rivals, Choice, "Gangs at the start",
     "At war: the gangs start at war and stay angry. At peace: they start at peace.", 0, 2, 1, 0,
     {"As usual", "At peace", "At war"}},
    {Rule::RivalsKill, "rivals_kill", Rivals, Choice, "Hits on people",
     "How often rivals go for your people instead of your buildings.", 0, 3, 1, 1,
     {"Never", "As usual", "Often", "Mostly"}},
    {Rule::RivalMoney, "rival_money", Rivals, Dollars, "Their money",
     "Cash each rival has on the first day.", 1000, 100000, 1000, 6000},
    {Rule::RivalHoods, "rival_hoods", Rivals, Number, "Their hoods",
     "Men in each rival gang on the first day.", 3, 50, 1, 6},
    {Rule::RivalBusinesses, "rival_businesses", Rivals, Number, "Their territory",
     "Businesses each rival already protects on the first day.", 1, 50, 1, 1},
    {Rule::RivalCars, "rival_cars", Rivals, Number, "Their cars",
     "Cars each rival has on the first day.", 0, 10, 1, 1},

    {Rule::Money, "money", You, Dollars, "Money",
     "Cash in your safe on the first day.", 1000, 100000, 1000, 6000},
    {Rule::Hoods, "hoods", You, Number, "Hoods",
     "Men in your gang on the first day.", 3, 50, 1, 6},
    {Rule::Businesses, "businesses", You, Number, "Territory",
     "Businesses you already protect on the first day.", 1, 50, 1, 1},
    {Rule::Cars, "cars", You, Number, "Cars",
     "Cars your gang has on the first day.", 0, 10, 1, 1},

    {Rule::Police, "police", Law, Number, "Police officers",
     "The size of the police force. The original has 400. A larger city gets more.", 0, 800, 25, 400},
    {Rule::Patrols, "patrols", Law, Percent, "Police on the beat",
     "How many policemen walk the streets each week.", 25, 400, 25, 100},
    {Rule::Fbi, "fbi", Law, Number, "F.B.I. agents",
     "Agents who can be sent after the gangs. The original has 100.", 0, 200, 5, 100},
    {Rule::FbiIncome, "fbi_income", Law, Percent, "F.B.I. ignores",
     "How much illegal money, next to your legal money, the F.B.I. lets pass.", 25, 800, 25, 100},
    {Rule::PoliceHostility, "police_hostility", Law, Offset, "Hostility of the law",
     "How much policemen and agents dislike the gangs. Friendly ones are easier to bribe.", -200, 200, 20, 0},
    {Rule::BribePrices, "bribe_prices", Law, Percent, "Bribe prices",
     "What policemen, judges, reporters and everybody else want for looking away.", 10, 500, 10, 100},
    {Rule::Judges, "judges", Law, Number, "Judges",
     "Judges in the city. With more of them, a bought one hears fewer cases.", 1, 40, 1, 12},
    {Rule::Suspicion, "suspicion", Law, Percent, "Suspicion",
     "High: men are wanted sooner and found guilty. At 50% the crime alone makes nobody wanted.", 25, 400, 25, 100},
    {Rule::CaseAgainst, "case_against", Law, Times, "Weight of the evidence",
     "How much the evidence counts in court.", 1, 5, 1, 1},
    {Rule::CaseFor, "case_for", Law, Times, "Weight of the defence",
     "How much the accused man's lawyer counts in court.", 1, 5, 1, 1},
    {Rule::ElectionBlocks, "election_blocks", Law, Number, "Blocks to run for mayor",
     "Blocks a gang must hold before its boss can run for mayor.", 10, 500, 10, 100},
    {Rule::ElectionCost, "election_cost", Law, Choice, "Cost of a campaign",
     "What running for mayor costs each week.", 0, 4, 1, 2,
     {"A quarter", "Half", "Normal", "Double", "Four times"}},

    {Rule::OwnerFear, "owner_fear", People, Offset, "Shopkeepers' fear",
     "How easily shopkeepers are scared. Frightened ones pay up.", -80, 200, 20, 0},
    {Rule::OwnerHostility, "owner_hostility", People, Offset, "Shopkeepers' hostility",
     "How much shopkeepers dislike the gangs. Hostile ones hold out, and convict.", -140, 200, 20, 0},
    {Rule::CitizenFear, "citizen_fear", People, Offset, "Citizens' fear",
     "How frightened people in the street are.", -80, 200, 20, 0},
    {Rule::CitizenHostility, "citizen_hostility", People, Offset, "Citizens' hostility",
     "How much people in the street dislike the gangs. Hostile ones tell the police.", -140, 200, 20, 0},
    {Rule::Loyalty, "loyalty", People, Offset, "Loyalty of hoods",
     "How loyal men are when they join a gang.", -160, 160, 20, 0},
    {Rule::SplitLoyalty, "split_loyalty", People, Number, "Loyalty to a dead boss",
     "When a boss dies, men more loyal to him than this walk out. Higher keeps the gang.", 0, 255, 1, 192},
    {Rule::RecruitEase, "recruit_ease", People, Offset, "Willingness to join",
     "How easily recruiters talk a man into the gang.", -30, 120, 10, 0},

    {Rule::Economy, "economy", Money, Percent, "Economy",
     "How much money goes round. Weak is 80%, strong is 120%.", 20, 300, 10, 100},
    {Rule::LegalProfit, "legal_profit", Money, Percent, "Legal profits",
     "What shops and factories earn. The price of opening or buying one goes with it.", 25, 400, 25, 100},
    {Rule::IllegalProfit, "illegal_profit", Money, Percent, "Illegal profits",
     "What rackets earn. Opening one costs more with it. A speakeasy still needs its liquor.", 25, 400, 25, 100},
    {Rule::ExportPay, "export_pay", Money, Percent, "Export prices",
     "What goods shipped out of the city fetch.", 25, 400, 25, 100},
    {Rule::Protection, "protection", Money, Percent, "Protection money",
     "What shopkeepers can be made to pay each week. One who is short of cash pays later.", 25, 400, 25, 100},
    {Rule::Wages, "wages", Money, Percent, "Wages",
     "What hoods, lieutenants, lawyers and accountants ask to be paid each week.", 25, 400, 25, 100},
    {Rule::RunningCosts, "running_costs", Money, Percent, "Running costs",
     "What it costs each week to keep a business open. One that earns less is cheaper to open.", 0, 400, 25, 100},
    {Rule::SetupCosts, "setup_costs", Money, Percent, "Set-up costs",
     "What it costs to open a business or a racket. The price of buying one stays the same.", 25, 400, 25, 100},
    {Rule::LandPrice, "land_price", Money, Percent, "Price of land",
     "What an empty lot costs. No building is worth less than the land it stands on.", 25, 400, 25, 100},
    {Rule::ArmsPrices, "arms_prices", Money, Percent, "Weapons and cars",
     "What guns, explosives and cars cost.", 25, 400, 25, 100},

    {Rule::WeekLength, "week_length", Time, Percent, "Length of the week",
     "How long a week lasts. In a longer one your men get more done, and you watch for longer.", 50, 250, 25, 100},
    {Rule::OrderTimes, "order_times", Time, Percent, "Time for every order",
     "How long men need for a job, up to half a week. Orders that last all week do not change.", 25, 400, 25, 100},
    {Rule::ExtortTime, "extort_time", Time, Percent, "Extort",
     "Time at each business on an extortion round.", 25, 400, 25, 100},
    {Rule::CollectTime, "collect_time", Time, Percent, "Collect protection",
     "Time at each business when collecting.", 25, 400, 25, 100},
    {Rule::RecruitTime, "recruit_time", Time, Percent, "Recruit",
     "Time at each place when looking for new men.", 25, 400, 25, 100},
    {Rule::ExploreTime, "explore_time", Time, Percent, "Explore",
     "Time at each place when exploring.", 25, 400, 25, 100},

    {Rule::HitChance, "hit_chance", Combat, Percent, "Chance to hit",
     "How often a shot or a blow hits, for everybody.", 25, 300, 25, 100},
    {Rule::DeadlyShots, "deadly_shots", Combat, Choice, "Deadly shots",
     "How often a man who is shot dies of it. In the original about half do.", 0, 3, 1, 1,
     {"Few", "Normal", "Most", "All"}},
    {Rule::BlowDamage, "blow_damage", Combat, Percent, "Damage of blows",
     "How much a blow hurts in a fight, with fists, clubs or knives.", 100, 400, 50, 100},
    {Rule::Dynamite, "dynamite", Combat, Number, "Dynamite",
     "Sticks of dynamite every gang has on the first day.", 0, 50, 1, 3},

    {Rule::Goal, "goal", Goals, Choice, "How to win",
     "Normal: be the last gang, the mayor, or an honest man. No goal: play until your gang falls.", 0, 4, 1, 0,
     {"Normal", "Territory", "Wealth", "Power", "No goal"}},
    {Rule::GoalBlocks, "goal_blocks", Goals, Number, "Territory: blocks",
     "Blocks to hold when the goal is territory.", 25, 1000, 25, 100},
    {Rule::GoalWealth, "goal_wealth", Goals, Dollars, "Wealth: assets",
     "What a gang must be worth when the goal is wealth.", 25000, 2000000, 25000, 100000},
    {Rule::GoalWeeks, "goal_weeks", Goals, Number, "Power: weeks",
     "When the goal is power, the strongest gang wins after this many weeks.", 5, 200, 5, 20},
    {Rule::FixOriginalBugs, "fix_original_bugs", Goals, Choice, "Fix original bugs",
     "Corrects the known bugs of the 1998 game.", 0, 1, 1, 0, {"Off", "On"}},

    {Rule::TeamNames, "team_names", Eggs, Choice, "Original team names",
     "A new team is named after what its lieutenant does best: Burners, Blades, Raiders.",
     0, 1, 1, 0, {"Off", "On"}},
    {Rule::FailedOrders, "failed_orders", Eggs, Choice, "Original excuses",
     "When an order fails, your men say what went wrong instead of only that it failed.", 0, 1, 1, 0, {"Off", "On"}},
    {Rule::HistoricalRivals, "historical_rivals", Eggs, Choice, "Historical rivals",
     "The men of the original Hall of Fame lead the other gangs, which play as they always did.", 0, 1, 1, 0,
     {"Off", "On"}},
    {Rule::TwinPistols, "twin_pistols", Combat, Number, "Your twin pistols",
     "Extra pairs of twin pistols for your gang at the start of the game.", 0, 25, 1, 0},
    {Rule::Shotguns, "shotguns", Combat, Number, "Your shotguns",
     "Extra shotguns for your gang at the start of the game.", 0, 25, 1, 0},
    {Rule::Rifles, "rifles", Combat, Number, "Your rifles",
     "Extra rifles for your gang at the start of the game.", 0, 25, 1, 0},
    {Rule::TommyGuns, "tommy_guns", Combat, Number, "Your Tommy guns",
     "Extra Tommy guns for your gang at the start of the game.", 0, 25, 1, 0},
    {Rule::RivalTwinPistols, "rival_twin_pistols", Combat, Number, "Rival twin pistols",
     "Extra pairs of twin pistols for each rival gang at the start of the game.", 0, 25, 1, 0},
    {Rule::RivalShotguns, "rival_shotguns", Combat, Number, "Rival shotguns",
     "Extra shotguns for each rival gang at the start of the game.", 0, 25, 1, 0},
    {Rule::RivalRifles, "rival_rifles", Combat, Number, "Rival rifles",
     "Extra rifles for each rival gang at the start of the game.", 0, 25, 1, 0},
    {Rule::RivalTommyGuns, "rival_tommy_guns", Combat, Number, "Rival Tommy guns",
     "Extra Tommy guns for each rival gang at the start of the game.", 0, 25, 1, 0},
    {Rule::HqSpacing, "hq_spacing", City, Choice, "Gang HQ spacing",
     "Auto spreads gangs when you customize a city. Classic keeps the original placement.",
     0, 2, 1, 1, {"Classic", "Auto", "Spread out"}},
};
static_assert(std::size(kDefs) == kRuleCount);

consteval bool table_is_sound() {
    for (std::size_t i = 0; i < std::size(kDefs); ++i) {
        const RuleDef& d = kDefs[i];
        if (static_cast<std::size_t>(d.id) != i) return false;              // follows enum Rule
        if (d.lo >= d.hi || d.stock < d.lo || d.stock > d.hi || d.step < 1) return false;
        if (std::string_view(d.help).size() > 92 || std::string_view(d.label).size() > 26) return false;   // fits the page
        if ((d.hi - d.lo) % d.step != 0 || (d.stock - d.lo) % d.step != 0) return false;   // the slider's stops
        if (d.kind == RuleKind::Choice)
            for (std::int32_t v = d.lo; v <= d.hi; ++v)
                if (d.names[static_cast<std::size_t>(v - d.lo)] == nullptr) return false;
    }
    return true;
}
static_assert(table_is_sound());

constexpr std::string_view kAmountPrefix = "business:";
constexpr std::size_t kMaxKindName = 40;

std::string grouped(std::int32_t v) {
    std::string s = std::to_string(v < 0 ? -static_cast<std::int64_t>(v) : v);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<std::size_t>(i), ",");
    return v < 0 ? "-" + s : s;
}

std::string_view trimmed(std::string_view s) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!s.empty() && blank(s.front())) s.remove_prefix(1);
    while (!s.empty() && blank(s.back())) s.remove_suffix(1);
    return s;
}

// `line(key, value)` for each "key=value", `bad(text)` for anything else. A line that starts with # is a
// comment.
template <class Line, class Bad>
void each_line(std::string_view text, Line&& line, Bad&& bad) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);   // some editors put it in front of UTF-8
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        const std::string_view one = trimmed(text.substr(0, nl));
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        if (one.empty() || one.front() == '#') continue;
        const std::size_t eq = one.rfind('=');
        const std::string_view key = trimmed(one.substr(0, eq == std::string_view::npos ? 0 : eq));
        const std::string_view val = eq == std::string_view::npos ? std::string_view{} : trimmed(one.substr(eq + 1));
        std::int32_t v = 0;
        const auto [end, ec] = std::from_chars(val.data(), val.data() + val.size(), v);
        if (key.empty() || val.empty() || ec != std::errc{} || end != val.data() + val.size()) bad(one);
        else line(key, v);
    }
}

// The kind's name in "business:Pool hall", or empty.
std::string_view amount_kind(std::string_view key) {
    if (!key.starts_with(kAmountPrefix)) return {};
    key.remove_prefix(kAmountPrefix.size());
    return key.size() <= kMaxKindName ? key : std::string_view{};
}

}  // namespace

const char* rule_page_name(RulePage page) {
    static constexpr const char* kNames[] = {"City", "Rivals", "Your Gang", "Law", "People",
                                             "Money", "Time", "Combat", "Game Rules", "Easter Eggs"};
    static_assert(std::size(kNames) == static_cast<std::size_t>(RulePage::kCount));
    return kNames[static_cast<std::size_t>(page)];
}

std::span<const RuleDef> rule_defs() { return kDefs; }
const RuleDef& rule_def(Rule id) { return kDefs[static_cast<std::size_t>(id)]; }

const RuleDef* find_rule(std::string_view key) {
    const auto* d = std::ranges::find_if(kDefs, [key](const RuleDef& r) { return key == r.key; });
    return d == std::end(kDefs) ? nullptr : d;
}

bool rule_needs_new_city(Rule id) {
    switch (id) {
        case Rule::HqSpacing:
        case Rule::MapWidth:
        case Rule::MapHeight:
        case Rule::River:
        case Rule::Railway:
        case Rule::People:
        case Rule::BusinessBlocks:
        case Rule::Gangs:
        case Rule::RivalHoods:
        case Rule::RivalBusinesses:
        case Rule::RivalCars:
        case Rule::Hoods:
        case Rule::Businesses:
        case Rule::Cars:
            return true;
        default:
            return false;
    }
}

std::int32_t rivals_attitude(const CustomRules& r, bool on_map) {
    const std::int32_t v = r.get(Rule::Attitude);
    if (v == kNormalOnMap) return 1;
    return on_map && r.is_stock(Rule::Attitude) ? 0 : v;
}

std::string rule_value_text(const RuleDef& def, std::int32_t value) {
    switch (def.kind) {
        case Number:  return grouped(value);
        case Dollars: return "$" + grouped(value);
        case Percent: return std::to_string(value) + "%";
        case Offset:  return (value > 0 ? "+" : "") + std::to_string(value);
        case Times:   return "x" + std::to_string(value);
        case Choice:  return def.names[static_cast<std::size_t>(std::clamp(value, def.lo, def.hi) - def.lo)];
    }
    return {};
}

CustomRules::CustomRules() {
    for (const RuleDef& d : kDefs) v_[static_cast<std::size_t>(d.id)] = d.stock;
}

void CustomRules::set(Rule id, std::int32_t value) {
    const RuleDef& d = rule_def(id);
    v_[static_cast<std::size_t>(id)] = std::clamp(value, d.lo, d.hi);
}

void CustomRules::reset(Rule id) { v_[static_cast<std::size_t>(id)] = rule_def(id).stock; }

std::int32_t CustomRules::amount(std::string_view kind) const {
    const auto it = amounts_.find(kind);
    return it == amounts_.end() ? 100 : it->second;
}

void CustomRules::set_amount(std::string_view kind, std::int32_t percent) {
    percent = std::clamp(percent, 0, kAmountMax);
    if (const auto it = amounts_.find(kind); it != amounts_.end()) {
        if (percent == 100) amounts_.erase(it);
        else it->second = percent;
    } else if (percent != 100) {
        amounts_.emplace(kind, percent);
    }
}

std::size_t CustomRules::rival_changes() const {
    return static_cast<std::size_t>(std::ranges::count_if(rivals, [](const RivalSetup& r) {
        return r != RivalSetup{};
    }));
}

static bool read_single_player(CustomRules& rules, std::string_view key, int v) {
    if (key == "elite_hoods" && (v == 0 || v == 1 || v == 3 || v == 5)) {
        rules.elite_hoods = v;
        return true;
    }
    if (!key.starts_with("rival.") || key.size() < 9 || key[7] != '.') return false;
    const int g = key[6] - '0';
    if (g < 1 || g >= kMaxGangs || v < 0) return false;
    auto& r = rules.rivals[static_cast<std::size_t>(g)];
    const auto field = key.substr(8);
    if (field == "leader" && v <= 11) r.leader = v;
    else if (field == "profile" && v <= 24) r.profile = v;
    else if (field == "cash" && (v == 0 || (v >= 1000 && v <= 100000))) r.cash = v;
    else if (field == "hoods" && (v == 0 || (v >= 3 && v <= 50))) r.hoods = v;
    else if (field == "businesses" && v <= 50) r.businesses = v;
    else if (field == "cars" && v <= 10) r.cars = v;
    else if (field == "acceptance" && v <= 100 && v % 10 == 0) r.acceptance = v;
    else if (field == "betrayal" && v <= 100 && v % 10 == 0) r.betrayal = v;
    else if (field.starts_with("stance.") && field.size() == 8 &&
             field[7] >= '0' && field[7] < '0' + g && v <= 5)
        r.stance[static_cast<std::size_t>(field[7] - '0')] = v;
    else return false;
    return true;
}

std::size_t CustomRules::changed_count() const {
    return (elite_hoods ? 1u : 0u) + rival_changes() + amounts_.size() + static_cast<std::size_t>(std::ranges::count_if(
                                 kDefs, [this](const RuleDef& d) { return get(d.id) != d.stock; }));
}

std::string CustomRules::text() const {
    std::string out;
    for (const RuleDef& d : kDefs)
        if (get(d.id) != d.stock) out += std::string(d.key) + "=" + std::to_string(get(d.id)) + "\n";
    for (const auto& [kind, percent] : amounts_)
        out += std::string(kAmountPrefix) + kind + "=" + std::to_string(percent) + "\n";
    if (elite_hoods) out += "elite_hoods=" + std::to_string(elite_hoods) + "\n";
    for (std::size_t g = 1; g < rivals.size(); ++g) {
        const auto& r = rivals[g];
        const auto emit = [&](const std::string& field, int value) {
            if (value) out += "rival." + std::to_string(g) + "." + field + "=" + std::to_string(value) + "\n";
        };
        emit("leader", r.leader);
        emit("profile", r.profile);
        emit("cash", r.cash);
        emit("hoods", r.hoods);
        emit("businesses", r.businesses);
        if (r.cars >= 0) out += "rival." + std::to_string(g) + ".cars=" + std::to_string(r.cars) + "\n";
        if (r.acceptance >= 0) out += "rival." + std::to_string(g) + ".acceptance=" + std::to_string(r.acceptance) + "\n";
        if (r.betrayal >= 0) out += "rival." + std::to_string(g) + ".betrayal=" + std::to_string(r.betrayal) + "\n";
        for (std::size_t j = 0; j < g; ++j) emit("stance." + std::to_string(j), r.stance[j]);
    }
    return out;
}

std::optional<CustomRules> CustomRules::parse(std::string_view text, std::string* problem) {
    CustomRules r;
    std::string first;
    const auto note = [&first](std::string s) { if (first.empty()) first = std::move(s); };
    const auto in_range = [&](std::string_view key, std::int32_t v, std::int32_t lo, std::int32_t hi) {
        if (v >= lo && v <= hi) return true;
        note(std::string(key) + " is " + std::to_string(v) + ", not " + std::to_string(lo) + " to " + std::to_string(hi));
        return false;
    };
    each_line(text,
              [&](std::string_view key, std::int32_t v) {
                  if (const std::string_view kind = amount_kind(key); !kind.empty()) {
                      if (in_range(key, v, 0, kAmountMax)) r.set_amount(kind, v);
                  } else if (const RuleDef* d = find_rule(key)) {
                      if (in_range(key, v, d->lo, d->hi)) r.v_[static_cast<std::size_t>(d->id)] = v;
                  } else if (!read_single_player(r, key, v)) {
                      note("unknown setting '" + std::string(key.substr(0, 60)) + "'");
                  }
              },
              [&](std::string_view line) { note("cannot read '" + std::string(line.substr(0, 60)) + "'"); });
    if (!first.empty()) {
        if (problem) *problem = std::move(first);
        return std::nullopt;
    }
    return r;
}

CustomRules CustomRules::parse_loose(std::string_view text, std::vector<std::string>* skipped) {
    CustomRules r;
    const auto skip = [skipped](std::string_view s) { if (skipped) skipped->emplace_back(s.substr(0, 60)); };
    each_line(text,
              [&](std::string_view key, std::int32_t v) {
                  if (const std::string_view kind = amount_kind(key); !kind.empty()) r.set_amount(kind, v);
                  else if (const RuleDef* d = find_rule(key)) r.set(d->id, v);
                  else if (!read_single_player(r, key, v)) skip(key);
              },
              skip);
    return r;
}

}  // namespace goc::core
