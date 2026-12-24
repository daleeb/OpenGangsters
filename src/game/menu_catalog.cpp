#include "game/menu_catalog.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <array>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <ctime>
#include <string>
#include <system_error>
#include <utility>

#include "core/sim/save_state.h"
#include "data/xtx/data_file.h"
#include "game/cell_info.h"
#include "game/menu_flow.h"
#include "game/spr_font.h"
#include "game/ui/book/saveload_page.h"
#include "platform/short_date.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

namespace {

// All scenario file stems in the install's Scenarios dir, naturally sorted.
std::vector<std::string> list_scenarios(const platform::Vfs& vfs) {
    std::vector<std::string> names;
    auto dir = vfs.resolve("Scenarios");
    if (!dir) return names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(*dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const auto& p = e.path();
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".dat") names.push_back(p.stem().string());
    }
    std::sort(names.begin(), names.end(), natural_less);
    return names;
}

// Tutorial scenes (Tutorials/*.dat). Entries are "tutorial:<stem>". These are
// SAVE-dialect containers written by the retail b2r291098 build — routing
// them through the scenario parser desyncs (18_scenario_files §5.4); the
// loader sniffs the dialect per stream.
std::vector<std::string> list_tutorials(const platform::Vfs& vfs) {
    std::vector<std::string> names;
    auto dir = vfs.resolve("Tutorials");
    if (!dir) return names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(*dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (ext == ".dat")
            names.push_back("tutorial:" + e.path().stem().string());
    }
    std::sort(names.begin(), names.end(), natural_less);
    return names;
}

}  // namespace

bool natural_less(const std::string& a, const std::string& b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2]))) ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2]))) ++j2;
            // The runs as numbers of ANY length (std::stoll threw
            // past 19 digits, inside the boot scan's sort): leading zeros
            // off, then the longer run is the larger, then digit by digit.
            std::size_t ia = i, jb = j;
            while (ia < i2 && a[ia] == '0') ++ia;
            while (jb < j2 && b[jb] == '0') ++jb;
            const std::size_t la = i2 - ia, lb = j2 - jb;
            if (la != lb) return la < lb;
            const int c = a.compare(ia, la, b, jb, lb);
            if (c != 0) return c < 0;
            i = i2; j = j2;
        } else {
            const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
            const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() < b.size();
}

bool is_original_save_ext(const std::string& ext) {
    if (ext.size() != 3 && ext.size() != 4) return false;
    if (ext[0] != '.' || ext[1] != '0') return false;
    for (std::size_t i = 2; i < ext.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(ext[i]))) return false;
    // Slot number 1..12 (".00" is not a slot).
    const int slot = std::atoi(ext.c_str() + 1);
    return slot >= 1 && slot <= 12;
}

MenuCatalog::MenuCatalog(const platform::Vfs& vfs,
                         const std::string& fallback_scene)
    : vfs_(vfs) {
    // Scenario list + display names (Data/Scenario.xtx manifest) +
    // originals' savegames (loaded via the save dialect). Tutorials moved
    // OFF this list to their own page-11 flow (retail page 7 lists
    // Scenario.txt entries only; the "tutorial:" rows here were the pre-K1
    // stopgap).
    std::vector<std::string> scenarios = list_scenarios(vfs);
    if (scenarios.empty()) scenarios.push_back(fallback_scene);
    // 0x647C20 @0x647C6B "Data\\Scenario.txt" and 0x648500 @0x64854B
    // "Data\\Tutorial.txt", both through 0x701470's rule (read_data_file).
    if (const data::DataFile f = data::read_data_file(vfs.root(), data::retail_name(0x7B83F4, "Data\\Scenario.txt"));
        f.ok() && !f.text.empty())
        manifest = data::ScenarioManifest::parse(f.text);
    // Tutorials page (11) rows: Data/Tutorial.xtx manifest order (loader
    // 0x648500 — same grammar as Scenario.xtx; 4 stock entries with titles
    // + bracketed descriptions), each verified on disk; unmanifested
    // Tutorials/*.dat stems appended after (mod tolerance). Entries are
    // "tutorial:<stem>" like the loader expects.
    if (const data::DataFile f = data::read_data_file(vfs.root(), data::retail_name(0x7B8430, "Data\\Tutorial.txt"));
        f.ok() && !f.text.empty())
        tut_manifest = data::ScenarioManifest::parse(f.text);
    if (const data::DataFile f = data::read_data_file(vfs.root(), "Data\\ScenarioMultiplayer.txt");
        f.ok() && !f.text.empty())
        mp_manifest = data::ScenarioManifest::parse(f.text);
    if (mp_manifest)
        for (const data::ScenarioEntry& e : mp_manifest->entries()) {
            const std::string stem = e.dat_file.substr(0, e.dat_file.find_last_of('.'));
            if (vfs.resolve("Multiplayer Scenarios/" + stem + ".dat")) mp_entries.push_back(stem);
        }
    {
        std::vector<std::string> scanned = list_tutorials(vfs);
        if (tut_manifest) {
            for (const data::ScenarioEntry& e : tut_manifest->entries()) {
                std::string stem = e.dat_file;
                const std::size_t dot = stem.find_last_of('.');
                if (dot != std::string::npos) stem = stem.substr(0, dot);
                if (vfs.resolve("Tutorials/" + stem + ".dat"))
                    tut_entries.push_back("tutorial:" + stem);
            }
        }
        for (const std::string& s : scanned) {
            const bool listed =
                tut_manifest && tut_manifest->by_stem(s.substr(9)) != nullptr;
            if (!listed) tut_entries.push_back(s);
        }
    }
    // Menu-list hygiene (QA P2c): the install accumulates dev scene dumps
    // (_bisect/_zero/_selftest/_stock/_BROKEN/.orig). With a manifest the
    // menu lists only manifest scenarios; without one just drop the known
    // debug suffixes (keeps custom maps). --scene still loads any stem.
    {
        const auto is_debug_stem = [](const std::string& s) {
            std::string l = s;
            std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            static const char* kSuffix[] = {".orig",     "_bisect", "_zero",
                                            "_selftest", "_stock",  "_broken"};
            for (const char* suf : kSuffix) {
                const std::size_t n = std::char_traits<char>::length(suf);
                if (l.size() >= n && l.compare(l.size() - n, n, suf) == 0)
                    return true;
            }
            return false;
        };
        std::vector<std::string> keep;
        bool has_scen = false;
        for (const std::string& s : scenarios) {
            if (s.rfind("save:", 0) == 0 || s.rfind("tutorial:", 0) == 0) {
                keep.push_back(s);
                continue;
            }
            const bool ok = manifest ? manifest->by_stem(s) != nullptr
                                     : !is_debug_stem(s);
            if (ok) {
                keep.push_back(s);
                has_scen = true;
            }
        }
        // Never empty the scenario page (e.g. custom-only install whose
        // manifest lists none of the local maps).
        if (has_scen) scenarios = std::move(keep);
    }
    rescan_load_slots();   // 0x634B20 @0x634D7C, at boot too
    // Rescue note: saves written BEFORE the stem sanitiser landed in
    // NTFS alternate data streams — the visible host is a 0-byte carrier
    // file and the payload is invisible to every scan. Flag them once at
    // boot so the loss isn't silent (recover the stream via PowerShell:
    // Get-Item saves\<file> -Stream *).
    {
        std::error_code aec;
        for (const auto& de :
             std::filesystem::directory_iterator("saves", aec)) {
            if (!de.is_regular_file(aec)) continue;
            if (de.file_size(aec) != 0) continue;
            std::printf(
                "[save] NOTE: saves/%s is a 0-byte carrier - likely a "
                "pre-fix save trapped in an NTFS alternate data stream "
                "(inspect: Get-Item -Stream *)\n",
                de.path().filename().string().c_str());
        }
    }
    // R2: the Scenarios page lists ONLY the authored
    // .dat scenarios (retail page 7 builds from Data\Scenario.txt). The
    // generated-city start is NOT a list row — it is the New Game page's
    // Start Game button (pending-start mode 2).
    scen_entries = scenario_menu_entries(scenarios);
}

std::string MenuCatalog::display_name(const std::string& stem) const {
    if (stem.rfind("new:", 0) == 0) return "NEW CITY  (random map)";
    if (stem.rfind("save:", 0) == 0 || stem.rfind("gocsave:", 0) == 0) {
        // 0x6399B0 L72: wsprintfA("[%s] - %s", date, name); resolved at the scan.
        const auto it = labels_.find(stem);
        return it != labels_.end() ? it->second : stem.substr(stem.find(':') + 1);
    }
    if (stem.rfind("tutorial:", 0) == 0) {
        // Page-11 rows carry the Tutorial.xtx titles ("Tutorial 1: The
        // Gang Organizer.") — the retail listbox content (K2/K3).
        if (tut_manifest)
            if (const data::ScenarioEntry* te =
                    tut_manifest->by_stem(stem.substr(9)))
                return te->display;
        return "[TUTORIAL] " + stem.substr(9);
    }
    if (manifest) {
        if (const data::ScenarioEntry* e = manifest->by_stem(stem))
            return e->display + "  (" + stem + ")";
    }
    return stem;
}

// 0x648C40 (thunk 0x402A59): for slot = 1..12 `_findfirst("Saved Games\\*.0<slot>")`; a match fills
// the next packed row {file, name = file up to its last '.', date = the short date of st_mtime}.
// The recode's `Saved Games` is two folders after the approved %APPDATA% move: the vault's
// saves\ (the 0x703730 model, ui::book::listed_slot_file) first, then the install's read-only
// folder for a slot saves\ has no file for (the first in name order). No sort, no legacy files.
void MenuCatalog::rescan_load_slots() {
    load_slots.clear();
    load_entries.clear();
    labels_.clear();
    desc_cache_.clear();
    const auto stamp = [](const std::filesystem::path& p) {
        std::error_code ec;
        const auto ft = std::filesystem::last_write_time(p, ec);
        if (ec) return std::string();
        const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
        return platform::short_date(std::chrono::system_clock::to_time_t(sys));
    };
    const std::optional<std::filesystem::path> install = vfs_.resolve("Saved Games");
    for (int i = 0; i < 12; ++i) {
        LoadSlot ls;
        ls.slot = i + 1;
        std::filesystem::path found;
        const std::string nat = ui::book::listed_slot_file(i);
        if (!nat.empty()) {
            found = nat;
            ls.native = true;
        } else if (install) {
            const std::string ext = ".0" + std::to_string(i + 1);
            std::error_code ec;
            for (const auto& de : std::filesystem::directory_iterator(*install, ec)) {
                if (!de.is_regular_file(ec) || de.path().extension().string() != ext ||
                    de.path().stem().empty())
                    continue;
                if (found.empty() ||
                    natural_less(de.path().filename().string(), found.filename().string()))
                    found = de.path();
            }
        }
        if (found.empty()) continue;
        ls.file = found.filename().string();
        ls.name = found.stem().string();
        ls.date = stamp(found);
        // The label's text goes through the Font.spr byte mapper (owns the font).
        labels_[ls.token()] = "[" + ls.date + "] - " + to_font_bytes(std::filesystem::path(ls.name));
        load_entries.push_back(ls.token());
        load_slots.push_back(std::move(ls));
    }
    rescan_continue();
}

// 0x648C40 also records Continue's target (the 12th slot only). Continue needs the
// 12th slot's file with a file time > 0; nothing else (no newest-by-mtime, no
// original-save fallback, no legacy auto_* files - those stay Load Game rows).
void MenuCatalog::rescan_continue() {
    continue_target = ui::book::listed_slot_file(11);
    if (continue_target.empty()) return;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(continue_target, ec);
    // The time is _findfirst's time_t (1970-based). file_clock's own epoch differs per library:
    // libstdc++ counts from 2174, so a raw count is negative for every real file there.
    if (ec || std::chrono::system_clock::to_time_t(
                  std::chrono::clock_cast<std::chrono::system_clock>(t)) <= 0)
        continue_target.clear();
}

const std::string& MenuCatalog::load_description(const std::string& token) {
    const auto it = desc_cache_.find(token);
    if (it != desc_cache_.end()) return it->second;
    // 0x6495F0: the file at "Saved Games\<file>", its first section tagged 25, 40 bytes.
    // The IDC_WAIT cursor around the read is not ported (the read ends inside one frame).
    // The 40 bytes overwrite the front end's active settings (+0xA50) in retail; nothing ever
    // shows that (0x63AC90 re-reads all ten DEFAULT_* values at the next page build and
    // the mode-3 start copies only the path), so it is not ported.
    std::optional<std::array<std::uint8_t, 40>> blob;
    if (token.rfind("gocsave:", 0) == 0) {
        std::array<std::uint8_t, 40> b{};
        if (core::peek_settings_blob("saves/" + token.substr(8), &b)) blob = b;
    } else if (token.rfind("save:", 0) == 0) {
        if (auto dat = vfs_.read("Saved Games/" + token.substr(5)))
            blob = data::peek_retail_save_file(*dat).settings_blob;
    }
    return desc_cache_.emplace(token, load_slot_description(blob ? &*blob : nullptr)).first->second;
}

std::string load_slot_description(const std::array<std::uint8_t, 40>* blob) {
    if (!blob) return std::string();
    const auto i32at = [&](std::size_t off) {
        std::int32_t v;
        std::memcpy(&v, blob->data() + off, 4);
        return v;
    };
    std::string out;
    switch ((*blob)[0]) {   // 0x6495F0
        case 0: out = "Normal length game."; break;
        case 1:
            out = "Short game. The winner will be the first Gang Leader to control " +
                  std::to_string(i32at(4)) + " blocks.";
            break;
        case 2:   // +8 through 0x6A3C50 (format_money)
            out = "Short game. The winner will be the first Gang Leader to possess " +
                  format_money(i32at(8)) + " of assets.";
            break;
        case 3:
            out = "Short game. The winner will be the most powerful Gang Leader after " +
                  std::to_string(i32at(0xC)) + " game weeks.";
            break;
        default: break;   // > 3: retail writes nothing; its buffer is uninitialised
    }
    const std::uint8_t eco = (*blob)[0x14];
    out += std::string("\nEconomy=") + (eco == 0 ? "Weak" : eco == 1 ? "Normal" : "Strong") + "\n";
    const std::uint8_t opp = (*blob)[0x15];
    out += std::string("Opponents=") +
           (opp == 0 ? "Passive" : opp == 1 ? "Normal" : opp == 2 ? "Aggressive" : "Random");
    return out;
}

}  // namespace goc::game
