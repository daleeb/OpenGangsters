// The front end's browsing model: the Scenarios (page 7), Load Game
// (page 10) and Tutorials (page 11) row lists and their display names, moved
// out of app.cpp's run() with the menu screen. Built once at boot from the
// install (read-only VFS: Scenarios\*.dat + Data\Scenario.xtx,
// Tutorials\*.dat + Data\Tutorial.xtx).
//
// The Load page's rows are retail's 12-slot scan 0x648C40: one row per slot 1..12,
// in slot order, packed, from the working directory's saves\ (the vault's folder) and, for a
// slot it has no file for, the install's Saved Games\. Run at boot and at every menu entry
// (0x634B20 @0x634D7C: `rescan_load_slots`), never on opening the page.
//
// Row tokens: a scenario stem ("Scene2"), "save:<file>" (an install slot file, loaded through
// the save dialect), "gocsave:<file>" (a saves\ slot file), "tutorial:<stem>".
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "data/scenario/retail_save.h"
#include "data/xtx/scenario_manifest.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game {

// Natural sort ("Scene2" < "Scene10") for the scenario menu.
bool natural_less(const std::string& a, const std::string& b);

// Original savegames (Saved Games/<name>.0%i, slots 1..12). Slots 1-9 use a
// THREE-char extension (".01".."".09"), 10-12 a four-char one (".010"..".012")
// — the scan accepts both (the ==4 filter hid slots 1-9).
bool is_original_save_ext(const std::string& ext);

class MenuCatalog {
public:
    // The boot scan. `fallback_scene` = the --scene stem listed when the
    // install holds no scenario at all.
    MenuCatalog(const platform::Vfs& vfs, const std::string& fallback_scene);

    // Data/Scenario.xtx (the city display names + the page-7 descriptions;
    // the book's objectives page reads the briefing tail from it too).
    std::optional<data::ScenarioManifest> manifest;
    // Data/Tutorial.xtx (the page-11 titles + descriptions).
    std::optional<data::ScenarioManifest> tut_manifest;
    // Data/ScenarioMultiplayer.xtx, the ten cities of "Multiplayer Scenarios".
    std::optional<data::ScenarioManifest> mp_manifest;
    std::vector<std::string> mp_entries;   // their stems, in the file's order, those on disk
    // Page 7 rows: the authored scenarios only (retail page 7 builds from
    // Data\Scenario.txt; the generated-city start
    // is the New Game page's Start Game button, never a list row).
    std::vector<std::string> scen_entries;
    // Page 10, one entry per found slot file (0x648C40; packed, slot order, at most 12).
    struct LoadSlot {
        int slot = 0;           // 1..12 (the file's extension .0<slot>)
        std::string file;       // the file name inside its folder
        bool native = false;    // true: saves\ ("gocsave:"); false: the install's Saved Games\ ("save:")
        std::string name;       // the file name up to its last '.' (0x648C40)
        std::string date;       // platform::short_date of the file's write time
        std::string token() const { return (native ? "gocsave:" : "save:") + file; }
    };
    std::vector<LoadSlot> load_slots;
    // The Load page's list tokens, derived from load_slots (same order; rows = the count at
    // +0x1028, the main menu's Load Game gate 0x635480 @0x6355E1).
    std::vector<std::string> load_entries;
    // Page 11 rows ("tutorial:<stem>").
    std::vector<std::string> tut_entries;
    // The Continue target = the vault's slot 12 ("saves/<first *.012>", 0x648C40
    // Only the 12th slot bumps the enable count and records +0x1044).
    // Empty = Continue disabled (0x635480). Rescanned at every menu entry (0x634B20 @0x634D7C).
    std::string continue_target;
    bool continue_enabled() const { return !continue_target.empty(); }
    void rescan_continue();

    // The row label for a list token (a slot row: "[date] - name", 0x6399B0 L72).
    std::string display_name(const std::string& stem) const;
    // 0x648C40: rebuild load_slots / load_entries. Boot and every menu entry; also refreshes
    // Continue's slot-12 target.
    void rescan_load_slots();
    // 0x6495F0: the description text of the Load page's row `token` (read on the row's
    // selection; cached per scan - files only change between scans, from the menu's side).
    // "" when the read fails (retail: the static is empty).
    const std::string& load_description(const std::string& token);

private:
    const platform::Vfs& vfs_;
    std::map<std::string, std::string> labels_;   // slot token -> the row label
    std::map<std::string, std::string> desc_cache_;
};

// 0x6495F0: the description text of a settings blob (section 25, GameSettings layout:
// +0 gametype, +4 blocks, +8 wealth, +0xC weeks, +0x14 economy, +0x15 opponents). nullptr (a
// failed read) = "". A gametype above 3 writes nothing in retail (the buffer is uninitialised);
// the recode starts the text with the two settings lines.
std::string load_slot_description(const std::array<std::uint8_t, 40>* blob);

}  // namespace goc::game
