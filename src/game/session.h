// The session lifecycle — every path that BUILDS the world
// a session plays on, moved out of app.cpp's run(): the table injection, the
// post-load view rebuild, the scenario / retail-save / tutorial loader, the
// procedural New Game generator, the in-session GOCS reload (the
// boot construction + snapshot), the boot session, and the world half of a
// menu start (the pick dispatch: generated city / native GOCS save /
// scenario). Session is the one owner-side handle of the World outside the
// frame driver and SimCommands (the UI layer holds `const World&`).
//
// The UI half of each path (camera, book, popups, newspaper baselines, the
// app state) stays in run() until the screens are modules.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <memory>
#include <string>

#include "core/map/city_gen.h"
#include "core/rules/rule_tables.h"
#include "core/sim/save_state.h"
#include "data/xtx/scenario_manifest.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/mp/match_save.h"
#include "game/mp/match_setup.h"
#include "present/views/iso_view.h"

namespace goc::core {
class World;
}
namespace goc::platform {
class Vfs;
}

namespace goc::game {

struct AppAssets;
struct AppConfig;
class Settings;
class SimCommands;

class Session {
public:
    // The shell's shared services arrive as the one AppContext (the
    // Session is a lifecycle owner: it takes the owner-side sim_world).
    explicit Session(const AppContext& ctx)
        : world_(ctx.sim_world), cmd_(ctx.cmd), vfs_(ctx.vfs),
          assets_(ctx.assets), settings_(ctx.settings), cfg_(ctx.cfg) {}

    // What makes a game custom, or null for a normal one (core/rules/custom_rules.h).
    using CustomGamePtr = std::shared_ptr<const core::CustomGame>;
    // The one the current world was started with; "Play this city again" hands it back.
    const CustomGamePtr& custom_game() const { return played_; }

    // The session's world view (rebuilt with every world build: the grid's
    // cell storage is reallocated on load and the view pre-sorts cell
    // pointers), the loaded scene's title ("New City #<seed>" for generated
    // cities) and the map's iso extent.
    std::unique_ptr<present::IsoView> view;
    std::string scene_name;
    int minx = 0, miny = 0, maxx = 0, maxy = 0;

    // Data-table injection shared by every world-build path.
    void inject_tables();
    // False (data_fail_file_ set) when a sim table is not loaded.
    bool require_sim_tables();
    // Post-load view rebuild — shared by the scenario loader and the
    // procedural New Game path (both end in the same in-memory World).
    void rebuild_view(const std::string& name);
    // "save:<file>" loads an original savegame, "tutorial:<stem>" a
    // Tutorials\<stem>.dat, anything else Scenarios\<name>.dat (the dialect
    // is sniffed per stream). false = unreadable / corrupt / refused.
    // `custom` = the custom game to start, null for a normal one; a save's `ident` brings its own.
    bool load_scene(const std::string& name, const core::SaveGenIdentity* ident = nullptr,
                    CustomGamePtr custom = nullptr);
    // Procedural New Game (core/map/city_gen — the 0x5330C0/0x654C50
    // port). `ai_difficulty` = the opponents byte the personality band roll
    // keys on; `ident` = a save's v24 generation identity (nullptr
    // for fresh starts / pre-v24 files).
    bool generate_scene(std::uint32_t seed, int difficulty, int ai_difficulty,
                        const std::string& player_name,
                        const core::SaveGenIdentity* ident = nullptr,
                        CustomGamePtr custom = nullptr);
    // G2B: the New Game identity blob a fresh generated city's human command
    // takes (0x6CBE10's named arm); the app sets it from the Change Details page.
    // Also the menu copy of the session start block's identity[0] (dword_902910 +0x34,
    // 0x63C090 @0x63DCB4); identity[1..3] are zero (0x633E50 L258). A restart does NOT call it:
    // 0x7047D0 applies the block as it stands.
    void set_leader_blob(const core::CityGenParams::LeaderIdentity& b) {
        start_ids_ = {b, {}, {}, {}};
    }
    // The leader gang g started with or was loaded with.
    const core::CityGenParams::LeaderIdentity& start_leader(std::size_t g) const { return start_ids_[g < 4 ? g : 0]; }
    // The scenario manifest (the session description of a scenario start is its
    // manifest text, 0x450F80). Owned by the app's catalog.
    void set_manifest(const std::optional<data::ScenarioManifest>* m) { manifest_ = m; }
    // The boot-path AI difficulty: --ai wins over DEFAULT_OPPONENTS.
    int boot_ai_difficulty() const;
    // The one-line "[sim] config" echo of the applied difficulty knobs.
    void echo_sim_config(const char* origin) const;
    // In-session GOCS loads rebuild the scene from disk like the
    // fresh-boot chain, then apply the snapshot; every refusing gate runs
    // before the teardown (a refused load keeps the live session).
    // `rebuilt` (optional) = the gates passed and the scene rebuild RAN
    // (whatever the snapshot then did): the old timeline is gone and the
    // caller's session UI must reset.
    bool reload_from_save(const std::string& spath, core::SaveView& sv,
                          bool* rebuilt = nullptr);
    // Apply a GOCS snapshot onto the scene just built (the cold menu
    // Continue chain; start_pick / reload_from_save apply their own).
    bool load_snapshot(const std::string& scene, const std::string& path,
                       core::SaveView* sv);
    // The boot session (--new-game / --scene + the settings defaults, the
    // --ai override, the "boot" config echo). false = the app exits 1.
    bool boot();

    // The world half of a menu start: dispatch the pick ("new:<seed>" /
    // "gocsave:<file>" / a scenario, save or tutorial entry).
    struct StartResult {
        bool started = false;
        core::SaveView gsv;            // gocsave loads: the saved view
        bool gsv_loaded = false;       // a native GOCS snapshot applied
        bool scenario_start = false;   // a stock scenario file, not a new city or a save
        std::string load_fail_detail;  // F2: a diagnosed refusal
        std::string restart_pick;      // "play this city again"
        // A save's scene was rebuilt and its snapshot then refused.
        // The world behind the menu is a fresh scene nobody asked for and the
        // session that was live is gone: the caller drops it.
        bool rebuilt = false;
        // A new city (or a New City save's rebuild) stopped by a data
        // table: the table's name as retail asks for it ("Data\\economics.txt";
        // "Data" when the folder itself is missing). Empty otherwise. The full
        // reason went to stderr, and so to log.txt.
        std::string data_fail_file;
    };
    // `economy` = the New Game economy band (0..2), `opponents` the AI
    // difficulty, `leader` the "F. Last" session name (generated cities).
    // The session's two knobs are settled here for every pick: a
    // generated city has the menu's (generate_scene), a scenario the menu's
    // economy and opponents AI 0, a save its own.
    // A custom game's settings replace the menu's; a save has its own and ignores `custom`.
    // `again`: from the game that is played (0x7047D0 / 0x7045F0), with its settings and not the menu's.
    StartResult start_pick(const std::string& pick, int economy, int opponents, const std::string& leader,
                           CustomGamePtr custom = nullptr, bool again = false);
    // The GOCS file load every topology shares (the menu's "gocsave:" pick,
    // the cold Continue): the gates that need no world run before
    // the scene is rebuilt; a v62 file brings its own knobs,
    // generator inputs and victory block, an older one takes the menu's
    // (`economy` / `opponents`), as every load did.
    StartResult start_save(const std::string& file, int economy,
                           int opponents, const std::string& leader);

    // A multiplayer start: the host's setup and nothing of this PC's settings. Leaves the
    // world parked in the first planning window. false = `error` says why, in the player's words.
    // With `copy` the city goes on from there instead; a file of it stands in `saves/` meanwhile.
    bool start_match(const mp::MatchSetup& m, int local_seat, std::string& error,
                     const mp::CityCopy* copy = nullptr);

private:
    bool put_copy(const mp::CityCopy& copy, std::uint8_t mask, int local_seat, std::string& error);
    // A session rule: the match's while start_match runs, the played game's own while it is started again,
    // otherwise this PC's setting.
    int rule(const char* key, int fallback) const;
    std::map<std::string, int> own_rules_;
    std::map<std::string, int> played_rules() const;
    // The gangs that get a player's start in a custom new city; a match's while start_match runs.
    std::uint8_t player_gangs_ = 1;
    // The tables of a game with changed settings, null when the player's own files serve as they are.
    std::shared_ptr<const core::CustomTables> tables_for(const CustomGamePtr& custom) const;
    // False when a data file of the custom game's mod cannot be used: says which and why on stderr, and keeps
    // both for StartResult.
    bool check_mod(const CustomGamePtr& custom);
    std::string mod_problem_;
    // B115: the people file of the match's language when that is not this PC's.
    std::unique_ptr<const PeopleFile> other_people_;
    bool use_other_people_ = false;
    // B135: the original's save `file` ("save:" scenes). A game that goes on from one keeps a copy of it, and its
    // scene has the copy's name: `scene` gets it.
    std::optional<std::vector<std::uint8_t>> original_save(const std::string& file, std::string& scene) const;
    CustomGamePtr played_;
    std::shared_ptr<const core::CustomTables> custom_;
    core::World& world_;
    SimCommands& cmd_;
    const platform::Vfs& vfs_;
    const AppAssets& assets_;
    Settings& settings_;
    const AppConfig& cfg_;
    // Stepped where a build starts replacing the World (load_scene
    // / generate_scene): start_save reads whether its attempt got that far.
    std::uint32_t world_builds_ = 0;
    // The data table that stopped the last generate_scene (empty
    // when it did not stop on one): StartResult::data_fail_file.
    std::string data_fail_file_;
    // The session start block's four identities (dword_902910 +0x34 / +0x88 / +0xDC /
    // +0x130). [0] is the menu's Change Details blob (G2B) until a master load
    // overwrites all four from the loaded commands (0x657D90).
    std::array<core::CityGenParams::LeaderIdentity, 4> start_ids_{};
    const std::optional<data::ScenarioManifest>* manifest_ = nullptr;
    void capture_start_ids();   // 0x657D90: identity[g] = command g's identity
    void apply_start_ids();     // 0x669190: 0x669210 over the four commands
};

}  // namespace goc::game
