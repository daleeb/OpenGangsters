#include "game/ui/custom_setup.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <system_error>

#include "core/rules/characters.h"
#include "game/menu_flow.h"
#include "game/spr_font.h"
#include "util/path_text.h"

namespace goc::game::ui {

using core::Rule;
using core::RuleDef;
using core::RuleKind;
using core::RulePage;

namespace {

constexpr int kAmountStep = 25;

// A ready-made map has its own number for these, and keeps it until the player picks another.
bool map_has_its_own(Rule r) {
    return r == Rule::Money || r == Rule::RivalMoney || r == Rule::Dynamite || r == Rule::Attitude;
}

// These are whole numbers of the table Constants. A mod with a table of its own brings its own numbers.
bool is_in_constants(Rule r) {
    switch (r) {
        case Rule::People: case Rule::Police: case Rule::Fbi: case Rule::Judges: case Rule::Dynamite: case Rule::Cars:
        case Rule::RivalCars: case Rule::SplitLoyalty: case Rule::CaseAgainst: case Rule::CaseFor:
        case Rule::ElectionBlocks: case Rule::ElectionCost: return true;
        default: return false;
    }
}

// Opponents in the order of the arrows. A ready-made map has its own until the player picks.
std::span<const std::int32_t> attitudes(bool new_city) {
    static constexpr std::int32_t kNewCity[] = {0, 1, 2, 3}, kMap[] = {1, 0, core::kNormalOnMap, 2, 3};
    return new_city ? std::span<const std::int32_t>(kNewCity) : std::span<const std::int32_t>(kMap);
}

// "Constants, Crime, Hoods and 9 more"
std::string list_of(const std::vector<std::string>& names) {
    constexpr std::size_t kShown = 5;
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < kShown; ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > kShown) out += " and " + std::to_string(names.size() - kShown) + " more";
    return out;
}

// The goal a target belongs to, or -1.
int goal_of(Rule r) {
    return r == Rule::GoalBlocks ? 1 : r == Rule::GoalWealth ? 2 : r == Rule::GoalWeeks ? 3 : -1;
}

const SetupPreset kPresets[] = {
    {"Original", "The game as it was in 1998.", ""},
    {"Sandbox", "No goal, quiet rivals and plenty of money. Build what you like.",
     "attitude=0\ngoal=4\nmoney=50000\npolice=200\nsuspicion=50\neconomy=120\n"},
    {"Gang War", "Every gang starts bigger, richer and better armed, and the others are out for blood.",
     "attitude=2\nrival_money=30000\nrival_hoods=20\nrival_businesses=10\nrival_cars=4\nmoney=30000\n"
     "hoods=20\nbusinesses=10\ncars=4\npolice=300\ndynamite=15\nfirst_day=2\nrivals_kill=2\n"},
    {"Crackdown", "Twice the police, strict courts, and honest men are hard to buy.",
     "police=800\npatrols=200\nfbi=200\nfbi_income=50\njudges=24\nsuspicion=200\ncase_against=2\nbribe_prices=200\n"},
    {"Corrupt City", "The law is for sale, and it is cheap.",
     "police_hostility=-100\nbribe_prices=30\nfbi_income=300\njudges=4\nsuspicion=50\ncase_for=2\nelection_cost=1\n"},
    {"Hard Times", "Little money, poor customers and high costs.",
     "money=3000\nrival_money=4000\neconomy=80\nrunning_costs=125\nwages=125\nsetup_costs=150\narms_prices=150\n"},
    {"Boom Town", "Everybody has money, and wants to spend it.",
     "economy=200\nlegal_profit=150\nillegal_profit=150\nprotection=150\nexport_pay=150\n"},
    {"Quick Game", "Start with a real gang. The first to hold 50 blocks wins.",
     "rival_money=20000\nrival_hoods=15\nrival_businesses=15\nrival_cars=3\nmoney=20000\nhoods=15\n"
     "businesses=15\ncars=3\ngoal=1\ngoal_blocks=50\n"},
    {"Eight Gangs", "The largest city there is, and seven rivals in it. This one needs a fast PC.",
     "map_width=51\nmap_height=51\ngangs=8\n"},
    {"Community Mix", "What players of the original liked to change: few policemen, and it is hard to become mayor.",
     "police=75\nfbi=25\nelection_blocks=400\n"},
    {"Duel", "Two gangs start at war with equal crews, money and weapons.",
     "gangs=2\nfirst_day=2\nhoods=12\nrival_hoods=12\nmoney=15000\nrival_money=15000\n"
     "shotguns=3\nrival_shotguns=3\n"},
    {"Underdog", "A small crew against richer gangs with rifles. Start at peace and build up.",
     "money=4000\nhoods=4\nrival_money=18000\nrival_hoods=14\nrival_rifles=3\nfirst_day=1\n"},
    {"Crossfire", "Four gangs in two alliances. Your ally is Gang 2. Both sides have Tommy guns.",
     "tommy_guns=2\nrival_tommy_guns=2\nrival.1.stance.0=1\nrival.3.stance.2=1\n"
     "rival.2.stance.0=5\nrival.2.stance.1=5\nrival.3.stance.0=5\nrival.3.stance.1=5\n"},
};
constexpr int kBuiltIn = static_cast<int>(std::size(kPresets));
constexpr std::uintmax_t kPresetFileMax = 64 * 1024;   // a real one has a few hundred bytes

// A file's name in the menu's letters; others become '?'.
std::string shown_name(const std::filesystem::path& file) { return to_font_bytes(file.stem()); }

std::string small_letters(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool is_text_file(const std::filesystem::path& p) { return small_letters(util::path_text(p.extension())) == ".txt"; }

}  // namespace

std::span<const SetupPreset> built_in_presets() { return kPresets; }

const char* CustomSetup::tab_name(int tab) {
    if (tab == kOpponents) return "Opponents";
    return tab == kShops ? "Businesses" : tab == kMods ? "Mod Files"
           : core::rule_page_name(tab == kEggs ? RulePage::Eggs : static_cast<RulePage>(tab));
}

std::vector<SetupRow> CustomSetup::rows(int tab) const {
    std::vector<SetupRow> out;
    if (tab == kOpponents) return out;
    if (tab == kShops) {
        for (const std::string& s : shops) {
            const int v = rules.amount(s);
            SetupRow r;
            r.kind = SetupRow::Kind::Amount;
            r.key = r.label = s;
            r.value = v == 0 ? "None" : std::to_string(v) + "%";
            r.help = "How many there are in the city, as far as there is room. 100% is the original's number.";
            r.at = v / kAmountStep;
            r.steps = core::kAmountMax / kAmountStep;
            r.live = new_city();
            r.changed = r.live && v != 100;
            out.push_back(std::move(r));
        }
        return out;
    }
    if (tab == kMods) {
        SetupRow none;
        none.kind = SetupRow::Kind::Mod;
        none.label = "No mod";
        none.help = "The original's own tables. A mod is a folder with edited copies of them; New Mod makes one to start from.";
        none.at = mod.empty() ? 1 : 0;
        out.push_back(std::move(none));
        for (const ModInfo& m : mods_) {
            SetupRow r;
            r.kind = SetupRow::Kind::Mod;
            r.key = r.label = m.name;
            r.live = m.problem.empty();
            r.value = !r.live ? "Cannot be used" : std::to_string(m.files.size()) + (m.files.size() == 1 ? " table" : " tables");
            if (!r.live) r.help = m.problem;
            else if (!new_city() && !m.map_notes.empty()) r.help = m.map_notes.front();
            else r.help = "Its tables: " + list_of(m.files) + "." + (m.notes.empty() ? "" : " " + m.notes.front());
            r.at = mod == m.name ? 1 : 0;
            r.changed = r.at != 0;
            out.push_back(std::move(r));
        }
        return out;
    }
    if (tab == static_cast<int>(RulePage::City) && !match) {
        SetupRow r;
        r.kind = SetupRow::Kind::City;
        r.label = "City";
        r.help = new_city() ? "A new city every time, or one of the original's own maps."
                            : "This map keeps its own streets, people and gangs. The rest you can change.";
        r.named = true;
        r.steps = static_cast<int>(maps.size());
        for (std::size_t i = 0; i < maps.size(); ++i)
            if (maps[i].first == city) r.at = static_cast<int>(i) + 1;
        r.value = r.at == 0 ? "A new city" : maps[static_cast<std::size_t>(r.at) - 1].second;
        r.changed = r.at != 0;
        out.push_back(std::move(r));
        SetupRow n;
        n.kind = SetupRow::Kind::Number;
        n.label = "City number";
        n.help = "The same number gives the same city again. Leave it empty for a different one every time.";
        n.live = new_city();
        n.value = n.live ? number : "Set by this city";
        n.changed = n.live && !number.empty();
        out.push_back(std::move(n));
    }
    for (const RuleDef& d : core::rule_defs()) {
        if ((d.page == RulePage::Eggs ? kEggs : static_cast<int>(d.page)) != tab) continue;
        const bool attitude = d.id == Rule::Attitude;
        const std::int32_t v = attitude && new_city() ? core::rivals_attitude(rules, false) : rules.get(d.id);
        SetupRow r;
        r.rule = d.id;
        r.label = d.label;
        r.help = d.help;
        r.named = d.kind == RuleKind::Choice;
        r.at = (v - d.lo) / d.step;
        r.steps = (d.hi - d.lo) / d.step;
        if (attitude) {
            const auto all = attitudes(new_city());
            r.at = static_cast<int>(std::ranges::find(all, v) - all.begin());
            r.steps = static_cast<int>(all.size()) - 1;
        }
        const bool ours = new_city() || !core::rule_needs_new_city(d.id);
        const int goal = goal_of(d.id);
        const bool locked = d.id == Rule::HistoricalRivals && !history_found;
        const bool missing = (d.id == Rule::TeamNames && !names_file) || (d.id == Rule::FailedOrders && !excuses_file);
        r.live = ours && !locked && !missing && (goal < 0 || rules.get(Rule::Goal) == goal);
        r.changed = r.live && v != d.stock;
        const bool its_own = !new_city() && !r.changed && map_has_its_own(d.id);
        const bool mods_own = !r.changed && is_in_constants(d.id) && mod_brings("Constants");
        r.value = locked ? "Locked" : missing ? "File missing" : !ours || its_own ? "Set by this city" : !r.live ? "Not used"
                  : mods_own       ? "Set by the mod"   : core::rule_value_text(d, v);
        out.push_back(std::move(r));
    }
    return out;
}

int CustomSetup::changes(int tab) const {
    if (tab == kOpponents) return static_cast<int>(rules.rival_changes());
    int n = 0;
    if (tab == kEggs) n = (rules.elite_hoods ? 1 : 0) + (leader != 0 ? 1 : 0) + static_cast<int>(crew.size() - static_cast<std::size_t>(std::ranges::count(crew, 0)));
    for (const SetupRow& r : rows(tab)) n += r.changed ? 1 : 0;
    return n;
}

void CustomSetup::turn(const SetupRow& row, int at) {
    if (!row.live) return;
    const int all = row.steps + 1;
    at = row.named ? (at % all + all) % all : std::clamp(at, 0, row.steps);
    switch (row.kind) {
        case SetupRow::Kind::City:
            city = at == 0 ? std::string() : maps[static_cast<std::size_t>(at) - 1].first;
            if (new_city()) rules.set(Rule::Attitude, core::rivals_attitude(rules, false));
            break;
        case SetupRow::Kind::Rule: {
            const RuleDef& d = core::rule_def(row.rule);
            rules.set(d.id, d.id == Rule::Attitude ? attitudes(new_city())[static_cast<std::size_t>(at)]
                                                   : d.lo + at * d.step);
            break;
        }
        case SetupRow::Kind::Number: break;
        case SetupRow::Kind::Amount: rules.set_amount(row.key, at * kAmountStep); break;
        case SetupRow::Kind::Mod: mod = at != 0 ? row.key : std::string(); break;
    }
}

void CustomSetup::reset(int tab) {
    if (tab == kOpponents) rules.rivals = {};
    if (tab == kEggs) {
        rules.elite_hoods = 0;
        leader = 0;
        crew = {};
    }
    for (const SetupRow& r : rows(tab)) {
        if (r.kind == SetupRow::Kind::City) city.clear();
        else if (r.kind == SetupRow::Kind::Number) number.clear();
        else if (r.kind == SetupRow::Kind::Rule) rules.reset(r.rule);
        else if (r.kind == SetupRow::Kind::Mod) mod.clear();
        else rules.set_amount(r.key, 100);
    }
    // A ready-made map's "Normal" is a value of its own; in a new city it is the ordinary one (B110).
    if (new_city()) rules.set(Rule::Attitude, core::rivals_attitude(rules, false));
}

std::vector<std::string> CustomSetup::drop_unknown(core::CustomRules& r) const {
    std::vector<std::string> out;
    if (shops.empty()) return out;
    for (const auto& [kind, percent] : r.amounts())
        if (std::ranges::find(shops, kind) == shops.end()) out.emplace_back(kind);
    for (const std::string& kind : out) r.set_amount(kind, 100);
    return out;
}

int CustomSetup::preset_count() const { return kBuiltIn + static_cast<int>(saved_.size()); }

const SetupPreset& CustomSetup::preset_at(int i) const {
    return i < kBuiltIn ? kPresets[i] : saved_[static_cast<std::size_t>(i - kBuiltIn)];
}

// A preset that does not turn the bug fixes on leaves them as they are.
core::CustomRules CustomSetup::preset_rules(int i, const core::CustomRules& now) const {
    core::CustomRules r = core::CustomRules::parse_loose(preset_at(i).text);
    drop_unknown(r);
    if (match) r.rivals = {};
    if (match || r.elite_hoods > elite_limit) r.elite_hoods = 0;
    if (r.is_stock(Rule::FixOriginalBugs)) r.set(Rule::FixOriginalBugs, now.get(Rule::FixOriginalBugs));
    if (!history_found) r.reset(Rule::HistoricalRivals);   // a shared file does not unlock them
    return r;
}

int CustomSetup::preset_of(const core::CustomRules& r) const {
    for (int i = 0; i < preset_count(); ++i)
        if (preset_rules(i, r) == r) return i;
    return -1;
}

int CustomSetup::preset() const {
    if (turned_to_ >= 0 && turned_to_ < preset_count() && preset_rules(turned_to_, rules) == rules) return turned_to_;
    return preset_of(rules);
}

std::string CustomSetup::preset_name() const {
    const int p = preset();
    return p < 0 ? "My Own" : preset_at(p).name;
}

std::string CustomSetup::preset_help() const {
    const int p = preset();
    return p < 0 ? "Your own settings. Save As keeps them as a preset." : preset_at(p).help;
}

bool CustomSetup::preset_is_own() const { return preset() >= kBuiltIn; }

void CustomSetup::turn_preset(int by) {
    int at = preset();
    if (at < 0) {
        own_ = rules;
        at = preset_count();
    } else if (own_ && preset_of(*own_) >= 0) {
        own_.reset();   // saved as a preset meanwhile
    }
    const int all = preset_count() + (own_ ? 1 : 0);
    at = ((at + by) % all + all) % all;
    turned_to_ = at < preset_count() ? at : -1;
    rules = at < preset_count() ? preset_rules(at, rules) : *own_;
}

void CustomSetup::load_presets() {
    saved_.clear();
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(folder, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        std::error_code one;
        const std::filesystem::path& p = it->path();
        if (!it->is_regular_file(one) || !is_text_file(p) || it->file_size(one) > kPresetFileMax || one) continue;
        std::ifstream in(p, std::ios::binary);
        SetupPreset s;
        s.name = shown_name(p);
        s.text.assign(std::istreambuf_iterator<char>(in), {});
        s.file = p;
        std::vector<std::string> unknown;
        core::CustomRules r = core::CustomRules::parse_loose(s.text, &unknown);
        const std::vector<std::string> no_shops = drop_unknown(r);
        unknown.insert(unknown.end(), no_shops.begin(), no_shops.end());
        s.help = "One of your own presets.";
        if (!unknown.empty())
            s.help += " Not known here and left out: " + unknown.front() +
                      (unknown.size() > 1 ? " and " + std::to_string(unknown.size() - 1) + " more." : ".");
        if (r.changed() || !no_shops.empty()) saved_.push_back(std::move(s));
    }
    std::ranges::sort(saved_, {}, &SetupPreset::name);
}

bool CustomSetup::save_preset(const std::string& name) {
    const std::string text = "# OpenGangsters, a preset for New Custom Game\n" + rules.text();
    if (!core::CustomRules::parse_loose(text).changed()) return false;   // load_presets would leave it out
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    std::filesystem::path file = folder / (name + ".txt");
    // The same name in large or small letters is the same preset, also where the disk has both (Linux).
    for (const SetupPreset& s : saved_)
        if (small_letters(s.name) == small_letters(shown_name(file))) file = s.file;
    // Beside it first: a preset of this name stays as it is until the new one is whole.
    std::filesystem::path beside = file;
    beside += ".tmp";
    std::ofstream out(beside, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (out) std::filesystem::rename(beside, file, ec);
    if (!out || ec) {
        std::filesystem::remove(beside, ec);
        return false;
    }
    load_presets();
    for (int i = kBuiltIn; i < preset_count(); ++i)
        if (std::filesystem::equivalent(preset_at(i).file, file, ec) &&
            core::CustomRules::parse_loose(preset_at(i).text) == rules) {
            turned_to_ = i;
            return true;
        }
    return false;
}

bool CustomSetup::delete_preset() {
    const int p = preset();
    if (p < kBuiltIn) return false;
    std::error_code ec;
    if (!std::filesystem::remove(preset_at(p).file, ec)) return false;
    turned_to_ = -1;
    load_presets();
    return true;
}

void CustomSetup::load_mods() {
    mods_ = list_mods(mod_folder);
    if (std::ranges::none_of(mods_, [&](const ModInfo& m) { return m.name == mod; })) mod.clear();
}

bool CustomSetup::new_mod(const std::filesystem::path& game_root, std::string* problem) {
    std::string name = "My Mod";
    std::error_code ec;
    for (int i = 2; std::filesystem::exists(mod_folder / name, ec); ++i) name = "My Mod " + std::to_string(i);
    if (!make_mod(mod_folder, name, game_root, problem)) return false;
    mod = name;
    load_mods();
    return !mod.empty();
}

bool CustomSetup::mod_brings(const char* file) const {
    return std::ranges::any_of(mods_, [&](const ModInfo& m) {
        return m.name == mod && std::ranges::find(m.files, file) != m.files.end();
    });
}

std::string CustomSetup::memo() const {
    std::string s = "city=" + city + "\nnumber=" + number + "\nmod=" + mod + "\n";
    if (leader != 0) s += "leader=" + std::to_string(leader) + "\n";
    for (const core::CharacterId who : crew)
        if (who != 0) s += "crew=" + std::to_string(who) + "\n";
    s += rules.text();
    std::ranges::replace(s, '\n', '|');
    return s;
}

void CustomSetup::recall(const std::string& memo) {
    city.clear();
    number.clear();
    mod.clear();
    leader = 0;
    crew = {};
    const auto person = [](const std::string& number) {   // 0 for anything else
        int n = 0;
        const auto [end, ec] = std::from_chars(number.data(), number.data() + number.size(), n);
        const bool all = ec == std::errc{} && end == number.data() + number.size() && n > 0 && n < 256;
        const auto who = static_cast<core::CharacterId>(all ? n : 0);
        return core::is_template(who) || core::is_historical(who) ? who : core::CharacterId{0};
    };
    std::string rest;
    for (std::size_t at = 0; at < memo.size();) {
        const std::size_t end = std::min(memo.find('|', at), memo.size());
        const std::string line = memo.substr(at, end - at);
        at = end + 1;
        if (line.starts_with("city=")) {
            const std::string stem = line.substr(5);
            city = std::ranges::any_of(maps, [&](const auto& m) { return m.first == stem; }) ? stem : std::string();
        } else if (line.starts_with("mod=")) {
            mod = line.substr(4);   // load_mods drops one that is gone
        } else if (line.starts_with("leader=")) {
            leader = person(line.substr(7));
        } else if (line.starts_with("crew=")) {
            const core::CharacterId who = person(line.substr(5));
            if (core::is_template(who) && who != leader && !in_crew(who)) turn_crew(who);
        } else if (line.starts_with("number=")) {
            for (const char c : line.substr(7))
                if (c >= (number.empty() ? '1' : '0') && c <= '9' && number.size() < 9) number += c;
        } else {
            rest += line + "\n";
        }
    }
    rules = core::CustomRules::parse_loose(rest);
    drop_unknown(rules);
    if (new_city()) rules.set(Rule::Attitude, core::rivals_attitude(rules, false));   // B110: its map can be gone
}

bool CustomSetup::in_crew(core::CharacterId who) const { return who != 0 && std::ranges::find(crew, who) != crew.end(); }

bool CustomSetup::turn_crew(core::CharacterId who) {
    const auto at = std::ranges::find(crew, who);
    if (at != crew.end()) {
        std::move(at + 1, crew.end(), at);
        crew.back() = 0;
        return true;
    }
    const auto free = std::ranges::find(crew, 0);
    if (free == crew.end()) return false;
    *free = who;
    return true;
}

void CustomSetup::keep_found(const std::function<bool(core::CharacterId)>& may_lead,
                             const std::function<bool(core::CharacterId)>& may_join, bool history) {
    history_found = history;
    if (!history) {
        rules.reset(Rule::HistoricalRivals);
        if (own_) own_->reset(Rule::HistoricalRivals);
    }
    if (leader != 0 && !may_lead(leader)) leader = 0;
    for (std::size_t i = crew.size(); i-- > 0;)
        if (crew[i] != 0 && (crew[i] == leader || !may_join(crew[i]))) turn_crew(crew[i]);
}

std::string CustomSetup::pick() const {
    if (!new_city()) return city;
    return number.empty() ? kGeneratedCityPick : "new:" + number;
}

}  // namespace goc::game::ui
