// The New Custom Game page: what it lists and what its controls do. Nothing is drawn here, so a
// test can turn every control; menu_custom_pages.cpp draws it.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/rules/custom_rules.h"
#include "game/mods.h"

namespace goc::game::ui {

// One line of the page: a value on a slider, or a name, each between two arrows.
struct SetupRow {
    enum class Kind : std::uint8_t { City, Number, Rule, Amount, Mod };   // Number: the page types it
    Kind kind = Kind::Rule;
    core::Rule rule{};           // Kind::Rule
    std::string key;             // Kind::Amount: the business's name in Economics; Kind::Mod: the folder, "" = none
    std::string label, value, help;
    int at = 0, steps = 1;       // where it stands, 0 to steps
    bool named = false;          // a name instead of a slider; it goes round
    bool live = true;            // false: the chosen map has its own, or the goal does not use it
    bool changed = false;
};

struct SetupPreset {
    std::string name, help;
    std::string text;            // CustomRules lines
    std::filesystem::path file;  // one of the player's own; empty for a built-in one
};
// "Original" first: nothing changed.
std::span<const SetupPreset> built_in_presets();

class CustomSetup {
public:
    static constexpr int kShops = static_cast<int>(core::RulePage::Eggs);     // the tab after the other rules'
    static constexpr int kMods = kShops + 1;
    static constexpr int kEggs = kMods + 1;                                   // Not in a match
    static constexpr int kOpponents = kEggs + 1;
    static constexpr int kTabs = kOpponents + 1;
    int rival_count() const { return (new_city() ? rules.get(core::Rule::Gangs) : kGangs) - 1; }

    core::CustomRules rules;
    std::string city;                                          // "" = a new one, else a map's stem
    std::string number;                                        // the new city's number; "" = any
    std::vector<std::pair<std::string, std::string>> maps;     // the ready-made ones: stem, name
    std::vector<std::string> shops;                            // the businesses a new city can have
    std::filesystem::path folder;                              // the player's own presets, a text file each
    std::filesystem::path mod_folder;                          // the mods, a folder each
    std::string mod;                                           // the one this game uses; "" = none
    core::CharacterId leader = 0;                              // He leads in the player's place
    std::array<core::CharacterId, core::kCrewMax> crew{};      // and these start in the gang, the first ones first
    int elite_limit = 0;   // highest unlocked recruit bonus, set from local discoveries
    bool history_found = false;                                // the men of the Hall of Fame can be used
    bool names_file = true, excuses_file = true;               // the original's files are there
    bool match = false;                                        // a match's settings: the lobby picks the city

    bool new_city() const { return city.empty(); }
    static const char* tab_name(int tab);
    std::vector<SetupRow> rows(int tab) const;
    int changes(int tab) const;                                // settings of a tab that are not the original's
    void turn(const SetupRow& row, int at);                    // the slider's place, or an arrow's at -/+ 1
    void reset(int tab);

    // The preset whose settings these are, or -1. The player's own come after the built-in ones, by name.
    int preset() const;
    std::string preset_name() const;
    std::string preset_help() const;
    bool preset_is_own() const;                                // it can be deleted
    // To the next or the last preset, round and round. Settings that are no preset's are one stop of the round.
    void turn_preset(int by);
    void load_presets();                                       // reads the folder
    // These settings as a preset, in the place of one of that name. False: the file cannot be written.
    bool save_preset(const std::string& name);
    bool delete_preset();                                      // the chosen one's file; the settings stay

    void load_mods();                                          // reads the mod folder
    const std::vector<ModInfo>& mods() const { return mods_; }
    // A new mod to start from, with the original's tables as text, and this game's from now on. False: the problem.
    bool new_mod(const std::filesystem::path& game_root, std::string* problem);

    std::string pick() const;                                  // what the menu's start takes

    bool in_crew(core::CharacterId who) const;
    bool turn_crew(core::CharacterId who);                     // in or out; false: the crew is full
    // Everything that needs a secret the player has not found is taken out.
    void keep_found(const std::function<bool(core::CharacterId)>& may_lead,
                    const std::function<bool(core::CharacterId)>& may_join, bool history);

    // The page in one line, for the settings file.
    std::string memo() const;
    void recall(const std::string& memo);

private:
    std::vector<SetupPreset> saved_;
    std::vector<ModInfo> mods_;
    std::optional<core::CustomRules> own_;                     // settings that are no preset's
    int turned_to_ = -1;                                       // the preset the arrows chose: two can be alike
    int preset_count() const;
    const SetupPreset& preset_at(int i) const;
    core::CustomRules preset_rules(int i, const core::CustomRules& now) const;
    // Takes the amounts of businesses out that a new city here cannot have: a preset's typing error, or its names
    // are another language's. Their names.
    std::vector<std::string> drop_unknown(core::CustomRules& r) const;
    int preset_of(const core::CustomRules& r) const;
    bool mod_brings(const char* file) const;                   // the chosen mod has a table of its own
};

}  // namespace goc::game::ui
