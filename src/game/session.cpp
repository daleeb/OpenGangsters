// The session lifecycle (session.h), moved verbatim out of app.cpp's
// run(): inject_tables, rebuild_view, load_scene, generate_scene,
// boot_ai_difficulty, echo_sim_config, reload_session_from_save, the boot
// session and start_scene's pick dispatch (code-only renames; each body's
// comments are its own).
#include "game/session.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "core/map/city_gen.h"
#include "core/map/territory_planes.h"
#include "core/rules/characters.h"
#include "core/sim/sim_log.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/data_file.h"
#include "data/xtx/xtx_tables.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/easter_eggs.h"
#include "game/app_dumps.h"
#include "game/mods.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book_tables.h"
#include "game/world_queries.h"
#include "platform/host_language.h"
#include "platform/vfs/vfs.h"
#include "util/path_text.h"

namespace goc::game {

namespace {
// The loaded scene's own section-1 economy byte (city+0xA04; 100 in every stock file).
int scene_economy_pct(const core::World& w) {
    return w.econ_state() ? w.econ_state()->strength_pct : 100;
}
// The garage rule a refused scenario file is rebuilt under, once: the other
// one. The first boot follows the file's stamp. A pre-v119 stamp on a new-rule body (a restamped
// file) retries the current rule. A v119+ stamp on a staged body retries the staged rule: a
// pre-v119 game continued in a v119+ session keeps the staged store it booted with, and that
// session's saves carry its own stamp (the writer stamps kVersion), so a 1.2 (v108) game re-saved
// by 1.3 is a v161 file holding the staged store. A real file loads on the first pass.
// `first` is the stamp the first boot used (first_garage_stamp).
std::uint32_t retry_garage_stamp(std::uint32_t first) {
    return first < core::World::kExactScenarioGarageStamp
               ? 0
               : core::World::kStagedScenarioGarageStamp;
}
// The stamp a scenario file's first boot uses. A v193+ file names the rule its
// store was built under (SaveGenIdentity::garage_staged); an older one follows its own stamp.
std::uint32_t first_garage_stamp(const core::SaveGenIdentity& gi) {
    return gi.has_garage_rule && gi.garage_staged ? core::World::kStagedScenarioGarageStamp
                                                  : gi.version;
}
// A pre-v193 scenario file of v119+ that loaded on the first pass may still
// hold the other rule's store (a 1.2 game re-saved by 1.3 stamps 161; Scene10's staged and exact
// stores are equal in count and differ in 13 entities, so nothing refuses). The loader counts the
// garage vehicles that disagree with the store it booted (World::last_load_garage_mismatch): 0
// under the rule the file was built with. A file that disagrees is loaded once under the other
// rule and kept there only when that fits strictly better, else reloaded as it was.
// `load(stamp)` rebuilds the scene under a boot stamp and loads the file; `cur` is the stamp the
// last load used.
template <typename LoadFn>
bool settle_garage_rule(core::World& w, const core::SaveGenIdentity& gi, std::uint32_t cur,
                        LoadFn load) {
    if (gi.has_garage_rule || gi.version < core::World::kExactScenarioGarageStamp) return true;
    const int m1 = w.last_load_garage_mismatch();
    if (m1 <= 0) return true;
    const std::uint32_t other =
        w.scenario_garage_staged() ? 0 : core::World::kStagedScenarioGarageStamp;
    const bool l2 = load(other);
    if (l2 && w.last_load_garage_mismatch() < m1) return true;
    return load(cur);
}

// The 1.3 release and the first builds both stamped v161.
// Also accept a downgraded fixture with the newer traffic layout. Each
// attempt rebuilds the whole scene before reading any positional records.
template <typename LoadFn>
bool load_scenario_layout(core::World& w, const core::SaveGenIdentity& gi,
                          bool& scene_ok, LoadFn load) {
    const auto attempt = [&](bool full_traffic) {
        const auto boot = [&](std::uint32_t stamp) {
            w.set_scenario_boot_stamp(stamp, full_traffic);
            return load();
        };
        auto stamp = first_garage_stamp(gi);
        if (!boot(stamp)) {
            if (!scene_ok || !gi.version || gi.has_garage_rule) return false;
            stamp = retry_garage_stamp(stamp);
            if (!boot(stamp)) return false;
        }
        return settle_garage_rule(w, gi, stamp, boot);
    };
    if (attempt(gi.full_traffic)) return true;
    return scene_ok && gi.version <= 161 && gi.full_traffic && attempt(false);
}
}  // namespace

// Data-table injection shared by every world-build path (the session
// lifecycle writes the World itself).
void Session::inject_tables() {
    // dword_902860 == 7, read in the app layer only; logged so a report from a
    // German host can be attributed (a person set on fire dies at once there, as in retail).
    const bool german = rule("HOST_GERMAN", platform::host_is_german() ? 1 : 0) == 1;
    world_.set_host_german(german);
    if (german) core::sim_log("host language: German (0x5DC080 set-on-fire dies at once)");
    if (assets_.actions) world_.set_actions_table(&*assets_.actions);
    // A custom game's own copy of a table, else the player's file.
    const auto pick = [](const auto* own, const auto& file) {
        return own && *own ? &**own : file ? &*file : nullptr;
    };
    const core::CustomTables* own = custom_.get();
    const core::ModTables* mod = own ? &own->mod : nullptr;
    if (assets_.combat) world_.set_combat_tables(pick(own ? &own->combat : nullptr, assets_.combat));
    if (assets_.crime_table) world_.set_crime_table(pick(own ? &own->crime : nullptr, assets_.crime_table));
    // VehicleScript.vs is process-wide in retail (city+0x2590, read once at start): keep a copy that
    // outlives this Session (a World or a later Session may still drive with it).
    static std::optional<data::VehicleScriptTable> process_scripts;
    if (assets_.vehicle_scripts && !process_scripts) process_scripts = *assets_.vehicle_scripts;
    if (process_scripts) core::TrafficSystem::default_vehicle_scripts() = &*process_scripts;
    if (assets_.game_constants)
        world_.set_constants(pick(own ? &own->constants : nullptr, assets_.game_constants));
    world_.set_custom(custom_);
    if (assets_.suspicion_table)
        world_.set_suspicion_table(pick(mod ? &mod->suspicion : nullptr, assets_.suspicion_table));
    if (assets_.cart_table) world_.set_cart_table(pick(own ? &own->cart : nullptr, assets_.cart_table));
    if (assets_.chargen_table)
        world_.set_chargen_table(pick(mod ? &mod->chargen : nullptr, assets_.chargen_table));
    if (assets_.hoods_table) world_.set_hoods_table(pick(mod ? &mod->hoods : nullptr, assets_.hoods_table));
    if (assets_.names_dat) world_.set_names(pick(mod ? &mod->names : nullptr, assets_.names_dat));
    // The exact locations.dat registry (0x727660's content object); the
    // grid-derived stand-in is no longer what the game's rolls read.
    if (assets_.appearance_registry) world_.set_appearance_registry(&*assets_.appearance_registry);
    // Police roster formers read the Economics.xtx guard/patrol/post
    // quota columns; without the table they fall back to civic defaults.
    world_.set_economics_table(pick(mod ? &mod->economics : nullptr, assets_.econ));
    world_.set_illegal_economics_table(pick(mod ? &mod->illegal_economics : nullptr, assets_.illegal_econ));
    // B115: 0x5C2780 picks the people file by the PC's language. In a match that is the host's; one movement
    // has other lengths there.
    const PeopleBankFile people = people_bank_file(german, true);
    use_other_people_ = assets_.people && assets_.pal && people.addr != assets_.people_file.addr;
    if (use_other_people_ && !other_people_)
        if (auto p = load_people(vfs_, people, *assets_.pal)) other_people_ = std::make_unique<const PeopleFile>(std::move(*p));
    use_other_people_ = use_other_people_ && other_people_;
    if (use_other_people_) world_.set_anim_shapes(other_people_->shapes);
    else if (!assets_.anim_shapes.empty()) world_.set_anim_shapes(assets_.anim_shapes);
    // The 0x666CC0 appearance tables — the in-game
    // portrait catalog dword_7C0018 (Interface\640\Heads.dat; the shipped
    // Menu\Heads.dat the app already parses is byte-identical, SHA-256
    // 2A52E161...) and the PeopleSprites pools (map+0x930). Copied in once;
    // runtime civilians / hires / citygen then retire the rand%400 row.
    if (!world_.appearance_tables().ready() && assets_.heads_cat &&
        assets_.people) {
        core::PersonLookTables t;
        for (const auto& cat : assets_.heads_cat->categories())
            t.categories.push_back({cat.male_heads, cat.female_heads});
        for (const auto& h : assets_.heads_cat->heads()) {
            core::PersonLookTables::Head th;
            for (std::size_t k = 0;
                 k < th.feat_count.size() && k < h.feat_count.size(); ++k)
                th.feat_count[k] = h.feat_count[k];
            th.pool = static_cast<std::int16_t>(h.pool);
            t.heads.push_back(th);
        }
        for (const auto& pl : assets_.people->pools())
            t.pools.push_back({pl.a, pl.b});
        world_.set_appearance_tables(std::move(t));
    }
    // 9d: the per-(type, part, facing) phase counts of the
    // Furniture.dat type records (city+0x940 [16*type + 12] byte +2).
    if (!world_.vehicle_aux_table().ready() && assets_.furniture) {
        core::VehicleAuxTable t;
        t.max.resize(assets_.furniture->type_count());
        t.off.resize(t.max.size());
        for (std::size_t ty = 0; ty < t.max.size(); ++ty)
            for (const auto& aux : assets_.furniture->type(ty).aux) {
                std::vector<std::uint8_t> per;
                std::vector<core::VehicleAuxTable::Off> offs;
                for (const auto& sub : aux.subs) {
                    per.push_back(static_cast<std::uint8_t>(
                        sub.parts.size() > 255 ? 255 : sub.parts.size()));
                    offs.push_back({static_cast<std::int8_t>(sub.s0),
                                    static_cast<std::int8_t>(sub.s1)});
                }
                t.max[ty].push_back(std::move(per));
                t.off[ty].push_back(std::move(offs));
            }
        world_.set_vehicle_aux_table(std::move(t));
    }
}

std::shared_ptr<const core::CustomTables> Session::tables_for(const CustomGamePtr& custom) const {
    if (!custom || !custom->changed()) return nullptr;
    const auto file = [](const auto& table) { return table ? &*table : nullptr; };
    return core::make_custom_tables(*custom, file(assets_.game_constants), file(assets_.crime_table),
                                    file(assets_.combat), file(assets_.cart_table),
                                    {file(assets_.hoods_table), assets_.unused, assets_.historical});
}

bool Session::check_mod(const CustomGamePtr& custom) {
    mod_problem_.clear();
    core::ModTables tables;
    std::string file;
    if (!custom || core::read_mod_tables(custom->files, tables, &mod_problem_, &file)) return true;
    std::fprintf(stderr, "[app] mod: %s\n", mod_problem_.c_str());
    data_fail_file_ = file;
    return false;
}

// Post-load view rebuild — shared by the scenario loader and the
// procedural New Game path (both end in the same in-memory World).
void Session::rebuild_view(const std::string& name) {
    // The grid's cell storage is reallocated on load; the view pre-sorts
    // cell pointers, so it must be rebuilt.
    view = std::make_unique<present::IsoView>(*world_.grid(), *assets_.tiles, *assets_.templates);
    if (assets_.furniture) view->set_furniture(&*assets_.furniture);
    if (assets_.people) view->set_people(use_other_people_ ? &other_people_->bank : &*assets_.people);
    if (assets_.shadow) view->set_shadow(&*assets_.shadow);
    if (assets_.damage) view->set_damage(&*assets_.damage);   // Fire decals
    // The session's street window starts with the cut-away master ON
    // (0x72BA90 -> 0x650EE0 sets map+0x2534 = 1 at 0x651AAD; B toggles it,
    // 0x709380). Every scene (re)load rebuilds the view, so a load
    // resets it like retail's per-session window construction.
    view->set_cutaway(true);
    view->set_entities(&world_.entities());
    view->set_projectiles(&world_.fire().projectiles());
    view->set_fire_visuals(&world_.fire().fire_visuals());
    view->set_birds(&world_.birds().flocks());
    // The +3 kerb drop reads the movement system's section-11
    // quadrant masks (same plane 0x606450 consults).
    view->set_walk_quadrants(world_.movement().walk_quad_rows().data());
    view->iso_extent(minx, miny, maxx, maxy);
    // No building icons or vehicle blips on the street view: retail draws
    // them only in its Rooftop view (user reports 2026-11-12; the Rooftop and
    // City Plan windows wire their own). the always-on world
    // minimap and its supersampled ground cache are gone (recode-only;
    // retail's whole-city views are the on-demand type-0 panel / the book
    // City-Maps child).
    // 0x5FD8A0 -> 0x5C3C80 at the HUD's creation (session start, a
    // load, a new city, a restart: 0x72BA90 / 0x703BC0 / 0x7045F0 / 0x7047D0).
    core::rebuild_territory_planes(*world_.grid(), human_gang_idx(world_));
    scene_name = name;
    std::printf("[app] %s: %ux%u blocks, %zu cells, %zu gangs, %zu entities%s\n",
                name.c_str(), world_.grid()->width(), world_.grid()->height(),
                world_.grid()->cell_count(), world_.gangs().size(),
                world_.entities().size(),
                world_.economy() ? "" : " (no section-1 economy)");
    for (const core::GangDef& g : world_.gangs())
        std::printf("[app]   gang '%s' HQ %d,%d%s\n", g.name.c_str(),
                    g.hq_col, g.hq_row, g.human ? " (human)" : "");
}

// The engine's one code path is the retail one, always fed by the real tables
// (0x650EE0 / 0x654C50 read each raw; no table-absent arm exists). A missing sim table
// stops the start and names the file on DL1's banner / log.txt line. Retail has no
// message for a non-economics table (it would crash or read garbage): DL1's reporting
// extended. The loader's .txt / .xtx twin acceptance is unchanged (the table loaded or
// it did not).
bool Session::require_sim_tables() {
    data_fail_file_.clear();
    mod_problem_.clear();
    const std::string missing = assets_.first_missing_sim_table();
    if (missing.empty()) return true;
    std::fprintf(stderr, "[app] %s could not be read: the game needs it (no tables-less game)\n",
                 missing.c_str());
    data_fail_file_ = missing;
    return false;
}

bool Session::load_scene(const std::string& name, const core::SaveGenIdentity* ident, CustomGamePtr custom) {
    if (!require_sim_tables()) return false;
    if (ident && ident->present) custom = ident->custom;
    if (!check_mod(custom)) return false;
    // "save:<file>" entries load original savegames; "tutorial:<stem>"
    // entries load Tutorials\<stem>.dat (save-dialect containers,
    // 18_scenario_files §5.4). The dialect is sniffed per stream below,
    // so a mislabeled or re-authored file still routes correctly.
    const bool is_save = name.rfind("save:", 0) == 0;
    const bool is_tutorial = name.rfind("tutorial:", 0) == 0;
    std::optional<std::vector<std::uint8_t>> dat;
    // A scenario / tutorial file opens through 0x403067 like every binary
    // (0x450F80 L671 / 0x657D90 -> 0x42C8F0 on the heap buffer dword_90293C): a
    // miss re-spells the name "...txt" and reads that plain. The buffer is rebuilt
    // per selection, so the rewrite does not persist (string_view overload). Saves
    // are the retail-save import.
    const auto route = [&](const std::string& rel) -> std::optional<std::vector<std::uint8_t>> {
        const data::DataFile f = data::read_data_file(vfs_.root(), rel);
        if (!f.ok()) return std::nullopt;
        return std::vector<std::uint8_t>(f.text.begin(), f.text.end());
    };
    std::string scene = name;
    if (is_save)
        dat = original_save(name.substr(5), scene);
    else if (is_tutorial)
        dat = route("Tutorials\\" + name.substr(9) + ".dat");
    else if (name.rfind("mp:", 0) == 0)   // The original's own multiplayer cities
        dat = route("Multiplayer Scenarios\\" + name.substr(3) + ".dat");
    else
        dat = route("Scenarios\\" + name + ".dat");
    if (!dat) { std::fprintf(stderr, "[app] cannot read %s\n", name.c_str()); return false; }
    std::vector<data::Section> secs;
    try {   // decompress/parse throw on corrupt containers (size caps)
        data::Bytes decomp = data::decompress(*dat);
        data::parse_sections(decomp, secs);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "[app] corrupt scenario %s: %s\n",
                     name.c_str(), ex.what());
        return false;
    }
    // Dialect routing: tutorials fingerprint as saves; a path-based
    // default covers containers too damaged to sniff.
    const bool dialect_save =
        data::detect_save_dialect(secs, is_save || is_tutorial);
    if (dialect_save != (is_save || is_tutorial))
        std::printf("[app] %s: dialect sniff says %s-dialect, routing so\n",
                    name.c_str(), dialect_save ? "save" : "scenario");
    played_ = std::move(custom);
    custom_ = tables_for(played_);
    inject_tables();
    ++world_builds_;   // The live scene is torn down from here
    world_.set_fix_original_bugs(ident ? ident->fix_original_bugs
                                 : played_ ? played_->rules.get(core::Rule::FixOriginalBugs) == 1
                                           : rule("SP_FIX_ORIGINAL_BUGS", 0) == 1);
    if (!world_.load(secs, dialect_save) || !world_.grid()) {
        std::fprintf(stderr, "[app] world load failed for %s\n", name.c_str());
        return false;
    }
    // Retail-save runtime overlay (the "save:"
    // import lane + item 10 for the week-1 tutorials): the
    // filed world-side appliers landed as World::apply_retail_overlay
    // (world-state lane) — week counter (s2+42), RNG reseed
    // (s2+0), per-gang weekly ledger rows, the mayor/
    // runsForOffice/convicted/straight-weeks latches, the +1324
    // hostility-event window (all-zero in authentic
    // saves), and the section-18 graphs history.
    if (dialect_save) {
        world_.apply_retail_overlay(is_save);
        if (is_save) {
            std::string hg;
            long long cash = 0;
            for (const core::GangDef& g : world_.gangs())
                if (&g == local_gang_def(world_)) { hg = g.name; cash = g.cash; break; }
            std::printf(
                "[import] %s: week %u, human gang '%s' $%lld, mayor %d "
                "(retail runtime overlay incl. ledger/history/RNG; "
                "saves forward as GOCS)\n",
                name.c_str(), world_.week(), hg.c_str(), cash,
                world_.politics().mayor_gang);
        }
    }
    // The session description city[8630]. A scenario-dialect start takes the manifest
    // entry's text (0x450F80 overwrites the file's own with strdup(dword_902940));
    // a file with no entry (a CLI --scene of an unlisted stem) and every save-dialect load
    // (tutorial, retail save: 0x657D90) take the section-25 string when the file
    // flags one. A flagged empty string still counts as set.
    {
        const core::VictoryInfo& vic = world_.victory();
        std::optional<std::string> desc;
        const data::ScenarioEntry* me = nullptr;
        if (!dialect_save && manifest_ && *manifest_) me = (*manifest_)->by_stem(name);
        if (me)
            desc = me->description;
        else if (vic.has_briefing)
            desc = vic.briefing;
        world_.set_description(std::move(desc));
    }
    rebuild_view(scene);
    return true;
}

// The copy is saves/originals/<file>#<what is in it>, and so is the scene's name in our saves from 1.7 on. The
// original takes its weekly saves away itself (0x7041E0), and another one can come to stand under the same name.
std::optional<std::vector<std::uint8_t>> Session::original_save(const std::string& file, std::string& scene) const {
    namespace fs = std::filesystem;
    const auto stamp = [](const std::vector<std::uint8_t>& bytes) {
        std::uint32_t h = 2166136261u;
        for (const std::uint8_t c : bytes) h = (h ^ c) * 16777619u;
        char s[12];
        std::snprintf(s, sizeof s, "#%08x", h);
        return std::string(s);
    };
    const fs::path folder = fs::path("saves") / "originals";
    const bool marked = file.size() > 9 && file[file.size() - 9] == '#';
    const std::string plain = marked ? file.substr(0, file.size() - 9) : file;
    std::vector<std::uint8_t> kept;
    if (marked && mp::read_file(folder / util::text_path(file), kept) && stamp(kept) == file.substr(plain.size()))
        return kept;
    auto dat = vfs_.read("Saved Games/" + plain);
    if (marked && dat && stamp(*dat) != file.substr(plain.size())) return std::nullopt;
    if (!dat && !marked) {
        // A save of 1.6 or before names the file only. The one copy there is of it is the right one.
        std::error_code ec;
        fs::path only;
        int n = 0;
        for (const auto& e : fs::directory_iterator(folder, ec)) {
            const std::string f = util::path_text(e.path().filename());
            if (f.size() != plain.size() + 9 || f.rfind(plain + '#', 0) != 0) continue;
            only = e.path();
            ++n;
        }
        if (n == 1 && mp::read_file(only, kept)) dat = std::move(kept);
    }
    if (!dat || plain.size() > 200) return dat;   // a save's header has room for 255 letters
    scene = "save:" + plain + stamp(*dat);
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path copy = folder / util::text_path(scene.substr(5));
    if (!fs::exists(copy, ec) && !mp::write_file(copy, *dat))
        std::fprintf(stderr, "[app] no copy could be kept of the original's save %s\n", plain.c_str());
    return dat;
}

// 0x657D90 (0x65D200 x4): after a master load identity[g] is the loaded
// command g's own identity (strings, gender, ethnic, face bits).
void Session::capture_start_ids() {
    for (std::size_t g = 0; g < 4; ++g) {
        core::CityGenParams::LeaderIdentity id;
        const std::uint32_t b1 = world_.designated_boss_index1(g);
        std::string first, nick, last;
        if (g < world_.gangs().size() && b1 != 0 &&
            world_.command_identity(g, first, nick, last, id.female, id.ethnic, id.face)) {
            id.first = first;
            id.nick = nick;
            id.last = last;
        }
        start_ids_[g] = id;
    }
}

// 0x669190 - 0x669210 over the four commands (a forename-less block entry is a no-op).
void Session::apply_start_ids() {
    for (std::size_t g = 0; g < 4; ++g) {
        if (const auto* c = world_.custom_game(); g > 0 && c && c->rules.rivals[g].leader) continue;
        const auto& id = start_ids_[g];
        world_.apply_start_identity(g, id.first, id.nick, id.last, id.female, id.ethnic, id.face);
    }
}

// Procedural New Game (core/map/city_gen — the 0x5330C0/0x654C50 port):
// generate a city from the Data\*.xtx economics tables + the street-name
// pools and drop into it exactly like a loaded scenario.
// `ai_difficulty` = the opponents byte (city+0x25BD) the GangCommand
// ctor's personality band roll keys on (0x6CAB20 @0x6CB1DD:
// the band used to read the ECONOMY selector, and the --ai/settings
// override only landed AFTER generation, so it could never reach the
// personality rolls).
// `ident` (GOCS v24 generation identity): a save's recorded generation
// inputs — when the regeneration chain (cold menu-load / Continue /
// in-session F9) rebuilds a "New City #<seed>" scene, the FILE's leader
// name + garage stock vector replay instead of the live session's
// settings/leftovers, so the rebuilt store matches the save
// byte-for-byte whatever topology loads it (the v0.13.132
// caveat, closed v0.13.134/135). nullptr (fresh starts, pre-v24 files)
// keeps the legacy knobs.
// F4 (GOCS v62): the identity also carries the generator's other
// inputs — the economy band, the opponents AI (0x6CAB20's band byte: it
// rolls the gangs' profiles), the starting cash and the starting crew.
// They came from the menu and the settings store as they stood at LOAD
// time, so a save reloaded under another menu grew another city beneath
// its snapshot. With `ident->has_session` the file's four replace the
// arguments and the settings; an older file keeps the caller's.
bool Session::generate_scene(std::uint32_t seed, int difficulty,
                             int ai_difficulty,
                             const std::string& player_name,
                             const core::SaveGenIdentity* ident, CustomGamePtr custom) {
    if (!require_sim_tables()) return false;
    auto data_dir = vfs_.resolve("Data");
    if (!data_dir) {
        std::fprintf(stderr, "[app] new-game: no Data dir\n");
        data_fail_file_ = "Data";
        return false;
    }
    data::DataLoadError data_err;
    auto econ_tables = data::EconomyTables::load_from_dir(*data_dir, &data_err);
    if (!econ_tables) {
        // The original aborts the same way: 0x5330C0 @0x5331AC / 0x53321F,
        // MessageBoxA "Sorry..\n\nUnable to start game as I can't access the
        // economic model" (or "... the illegal economics"). Its text,
        // then which table and why (the names tried; not found / short read /
        // the line the parse stopped on), to stderr and so to log.txt.
        std::string retail = data_err.retail_text;
        for (char& c : retail)
            if (c == '\n') c = ' ';
        std::fprintf(stderr, "[app] new-game: economics tables failed - %s\n",
                     retail.c_str());
        for (const std::string& d : data_err.details)
            std::fprintf(stderr, "[app] new-game: %s\n", d.c_str());
        data_fail_file_ = data_err.file;
        return false;
    }
    if (!assets_.templates) {
        data_fail_file_ = "Templates";
        return false;
    }
    core::AppearanceTables app_tables;
    app_tables.cat_base = assets_.templates->category_base();
    app_tables.table_d = assets_.templates->table_d();
    app_tables.table_e = assets_.templates->table_e();
    app_tables.defs.reserve(assets_.templates->build_templates().size());
    for (const auto& bt : assets_.templates->build_templates())
        app_tables.defs.push_back({bt.variants, bt.base_tile});
    for (const auto& cg : assets_.templates->choice_groups())
        app_tables.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
    std::vector<std::string> ver_pool, hor_pool;
    core::load_street_pools(*data_dir, ver_pool, hor_pool);
    core::CityGenParams params;
    // A custom game's settings stand in for the New Game page's, all of them.
    if (ident && ident->present) custom = ident->custom;
    if (!check_mod(custom)) return false;
    const core::CustomRules* rules = custom ? &custom->rules : nullptr;
    const auto setting = [&](core::Rule id, int otherwise) { return rules ? rules->get(id) : otherwise; };
    const std::shared_ptr<const core::CustomTables> tables = tables_for(custom);
    const core::ModTables* mod = tables ? &tables->mod : nullptr;
    bool mod_money = false;
    if (mod) {   // the mod's economy files and street names make this city
        mod_money = mod->changes_money(*econ_tables);
        mod->overlay(*econ_tables);
        if (!mod->street_ver.empty()) ver_pool = mod->street_ver;
        if (!mod->street_hor.empty()) hor_pool = mod->street_hor;
    }
    params.rules = rules;
    params.player_gangs = player_gangs_;
    params.fix_original_bugs =
        ident ? ident->fix_original_bugs
              : setting(core::Rule::FixOriginalBugs, rule("SP_FIX_ORIGINAL_BUGS", 0)) == 1;
    params.debug_before_spy_pick = world_.debug_before_spy_pick;
    params.width = setting(core::Rule::MapWidth, rule("MAP_W", cfg_.new_game_w));
    params.height = setting(core::Rule::MapHeight, rule("MAP_H", cfg_.new_game_h));
    params.opponents = setting(core::Rule::Gangs, 4) - 1;
    if (rules) {
        difficulty = 1;   // the economy is a percentage of its own (below)
        ai_difficulty = core::rivals_attitude(*rules, false);
    }
    params.seed = seed ? seed : 1u;
    // Separate the generator from the container version. A re-save must
    // reproduce the original grid and store before applying the new tails.
    core::SaveGenIdentity recipe;
    if (ident && ident->generator_stamp) {
        recipe = *ident;
        recipe.version = ident->generator_stamp;
        ident = &recipe;
    }
    const bool own_inputs = ident && ident->present && ident->has_session;
    params.difficulty =
        std::clamp(own_inputs ? ident->gen_economy : difficulty, 0, 2);
    params.ai_difficulty =
        std::clamp(own_inputs ? ident->opponents_ai : ai_difficulty, 0, 3);
    params.player_name =
        ident && ident->present && !ident->leader_name.empty()
            ? ident->leader_name
            : player_name;
    // (GOCS v80): a pre-v80 save's city is the merged-roster generator's.
    params.merged_roster_pre_v80 = ident && core::regen_merged_roster(*ident);
    // G2B (GOCS v88): a pre-v88 save's city is the pre-v88 generator's; a v88 save
    // replays its own blob identity, a fresh start takes the menu's (set_leader_blob).
    params.generator_pre_v88 = ident && core::regen_pre_v88(*ident);
    // V3 (GOCS v91): a pre-v91 save's city is the pre-v91 generator's. A save's
    // blob carries no face word (the body's v38 tail restores the command's +0x24).
    params.generator_pre_v91 = ident && core::regen_pre_v91(*ident);
    // Y4 ((3), GOCS v93): a pre-v93 save's starting cars are on the lane berth.
    params.generator_pre_v93 = ident && core::regen_pre_v93(*ident);
    // PT3 (GOCS v105): a pre-v105 save's roster has the old rows.
    params.generator_pre_v105 = ident && core::regen_pre_v105(*ident);
    // (GOCS v139): a pre-v139 save's roster has the old CharGen draw order and mapping.
    params.generator_pre_v139 = ident && core::regen_pre_v139(*ident);
    // W51L29 (GOCS v165): a pre-v165 save's city has the old band tail, roster +0x20 and gang name.
    params.generator_pre_v165 = ident && core::regen_pre_v165(*ident);
    // PT12 (GOCS v108): a pre-v108 save's department is the old 200 with two
    // sergeants.
    params.generator_pre_v108 = ident && core::regen_pre_v108(*ident);
    // (GOCS v196): a pre-v196 save's city had no F.B.I. agent roll.
    params.generator_pre_v196 = ident && core::regen_pre_v196(*ident);
    // Lane gapcity (GOCS v204): a pre-v204 save's parks and civics are the old builders'.
    params.generator_pre_v204 = ident && core::regen_pre_v204(*ident);
    // Lane people2 (GOCS v215): a pre-v215 save's city has the old civilian count, and its
    // bootstrap kept the generator's constable row, quartet and pairs.
    params.generator_pre_v215 = ident && core::regen_pre_v215(*ident);
    world_.set_generated_pre_v215(params.generator_pre_v215);
    // (lane simrest, GOCS v254 placeholder): a pre-v254 save's warehouse
    // blocks are the old shed / yard stand-in.
    params.generator_pre_v254 = ident && core::regen_pre_v254(*ident);
    // CITYGEN-PREMIUM-0x54E450 (lane simrest round 4, GOCS v258 placeholder): a pre-v258 save's
    // premium corner blocks are the old stand-in.
    params.generator_pre_v258 = ident && core::regen_pre_v258(*ident);
    // (lane simrest round 5, GOCS v259 placeholder): a pre-v259 save's city
    // has the old class-24 records (civic anchors, keepers as props) and no keeper init.
    params.generator_pre_v259 = ident && core::regen_pre_v259(*ident);
    // B-KITCHEN-BUILDERS (lane simrest round 6, GOCS v272 placeholder): a pre-v272 save's
    // mixed blocks are the stand-in and its kitchens the stand-in phase.
    params.generator_pre_v272 = ident && core::regen_pre_v272(*ident);
    // B-KITCHEN-BUILDERS / (lane simrest round 8, GOCS v276 placeholder): a pre-v276
    // save's generated kitchens made no M occupier record.
    params.generator_pre_v276 = ident && core::regen_pre_v276(*ident);
    // (lane simrest round 9, GOCS v277 placeholder): a pre-v277 save's city has the old
    // shop rolls and the step-28 occupier fixup.
    params.generator_pre_v277 = ident && core::regen_pre_v277(*ident);
    params.generator_pre_v288 = ident && ident->version && ident->version < 288;
    params.generator_pre_v301 = ident && ident->version && ident->version < 301;
    params.generator_pre_v299 = ident && ident->version && ident->version < 299;
    params.generator_pre_v294 = ident && ident->version && ident->version < 294;
    params.generator_pre_v308 = ident && ident->version && ident->version < 308;
    params.mod_street_ver = mod && !mod->street_ver.empty();
    params.mod_street_hor = mod && !mod->street_hor.empty();
    world_.set_generated_pre_v288(params.generator_pre_v288);
    world_.set_generated_pre_v259(params.generator_pre_v259);
    // (GOCS v238): a pre-v238 save's bootstrap had no bird draws.
    world_.set_generated_pre_v238(ident && core::regen_pre_v238(*ident));
    if (ident && ident->version >= 88) {
        params.leader.first = ident->leader_first;
        params.leader.nick = ident->leader_nick;
        params.leader.last = ident->leader_last;
        params.leader.female = ident->leader_female;
        params.leader.ethnic = ident->leader_ethnic;
    } else if (!ident || ident->version == 0) {
        params.leader = start_ids_[0];   // 0x654C50 @0x656177: identity[0]
    }
    // New Game knobs (F6 sliders / §A.8): DEFAULT_MONEY -> city[2416],
    // DEFAULT_HOODS -> city[2417] (2..50 clamp inside the generator).
    // The store is the single source of truth — the menu persists every
    // slider change before a game can start.
    params.starting_cash =
        std::clamp(rule("DEFAULT_MONEY", 6000), 3000, 10000);
    params.starting_crew =
        std::clamp(rule("DEFAULT_HOODS", 6), 6, 10);
    if (own_inputs) {   // The writer's own, as its victory block kept them
        params.starting_cash = ident->starting_cash;
        params.starting_crew = ident->starting_hoods;
    } else if (rules) {
        params.starting_cash = rules->get(core::Rule::Money);
        params.starting_crew = rules->get(core::Rule::Hoods);
    }
    // The generator rolls the citizens' looks through 0x666CC0 too.
    inject_tables();
    if (world_.appearance_tables().ready())
        params.person_looks = &world_.appearance_tables();
    auto result = core::generate_city(
        params, *econ_tables, &app_tables,
        mod && mod->names ? &*mod->names : assets_.names_dat ? &*assets_.names_dat : nullptr, ver_pool,
        hor_pool,
        tables && tables->constants ? &*tables->constants : assets_.game_constants ? &*assets_.game_constants : nullptr,
        mod && mod->chargen ? &*mod->chargen : assets_.chargen_table ? &*assets_.chargen_table : nullptr,
        tables && tables->crime ? &*tables->crime : assets_.crime_table ? &*assets_.crime_table : nullptr,
        mod && mod->suspicion ? &*mod->suspicion : assets_.suspicion_table ? &*assets_.suspicion_table : nullptr);
    if (!result) {
        std::fprintf(stderr, "[app] new-game: generation failed\n");
        return false;
    }
    // As with changed money settings (apply_rules): a week's money stops at the ends of its 16 bits.
    if (mod_money) result->econ.money_stops_at_top = true;
    std::printf(
        "[citygen] seed %u: %dx%d, layout %d (river %d rail %d), "
        "aveC {%d,%d,%d,%d} aveR {%d,%d,%d,%d}, centre (%d,%d), "
        "%zu POIs, %d district blocks, %d masters, %zu road vertices\n",
        params.seed, params.width, params.height, result->layout,
        result->has_river ? 1 : 0, result->has_rail ? 1 : 0,
        result->avenue_cols[0], result->avenue_cols[1],
        result->avenue_cols[2], result->avenue_cols[3],
        result->avenue_rows[0], result->avenue_rows[1],
        result->avenue_rows[2], result->avenue_rows[3], result->centre_bx,
        result->centre_by, result->pois.size(), result->district_blocks,
        result->business_masters, result->vertex_slots.size());
    // --dump-citygen: the oracle's block map (game/app_dumps).
    if (!cfg_.dump_citygen.empty())
        write_citygen_dump(cfg_.dump_citygen, params, *result);
    // Short Game victory override (H9 sim consumer): DEFAULT_GAMETYPE
    // 1/2/3 replaces the sandbox victory with the territory/wealth/power
    // targets — World::evaluate_weekly_outcome already scores types 1-3.
    // DEFAULT_TERRITORY ("Businesses") is staged on the victory block for
    // the generator's start-business pass (not consumed yet).
    {
        const int gametype =
            rules ? 0 : std::clamp(rule("DEFAULT_GAMETYPE", 0), 0, 3);
        if (rules && rules->get(core::Rule::Goal) != 0) {
            result->victory.type = rules->get(core::Rule::Goal);
            result->victory.target_blocks = rules->get(core::Rule::GoalBlocks);
            result->victory.target_assets = rules->get(core::Rule::GoalWealth);
            result->victory.target_weeks = rules->get(core::Rule::GoalWeeks);
        }
        if (gametype != 0) {
            result->victory.type = gametype;
            result->victory.target_blocks = std::clamp(
                rule("DEFAULT_SGTERRITORY", 100), 100, 500);
            result->victory.target_assets = std::clamp(
                rule("DEFAULT_SGWEALTH", 100000), 100000,
                500000);
            result->victory.target_weeks = std::clamp(
                rule("DEFAULT_SGPOWER", 20), 20, 100);
            std::printf(
                "[citygen] short game type %d (blocks %d / assets %lld / "
                "weeks %d)\n",
                result->victory.type, result->victory.target_blocks,
                static_cast<long long>(result->victory.target_assets),
                result->victory.target_weeks);
        }
        result->victory.starting_blocks =
            setting(core::Rule::Businesses, std::clamp(rule("DEFAULT_TERRITORY", 1), 1, 10));
    }
    played_ = std::move(custom);
    custom_ = tables;
    inject_tables();
    PerGang<int> ident_garage{};
    const PerGang<int>* garage_seed = nullptr;
    if (ident && ident->present) {
        for (std::size_t g = 0; g < ident_garage.size(); ++g)
            ident_garage[g] = static_cast<int>(ident->garages[g]);
        garage_seed = &ident_garage;
        std::printf(
            "[app] regen identity (v24): leader '%s', garages "
            "%d/%d/%d/%d\n",
            params.player_name.c_str(), ident_garage[0], ident_garage[1],
            ident_garage[2], ident_garage[3]);
        if (own_inputs)
            std::printf(
                "[app] regen identity (v62): economy band %d, opponents AI "
                "%d, cash %d, crew %d\n",
                params.difficulty, params.ai_difficulty, params.starting_cash,
                params.starting_crew);
    }
    ++world_builds_;   // The live scene is torn down from here
    world_.set_fix_original_bugs(params.fix_original_bugs);
    if (!world_.load_generated(std::move(result->grid),
                              std::move(result->econ),
                              std::move(result->gangs),
                              std::move(result->entities),
                              result->victory, garage_seed,
                              &result->civic_door, &result->fbi_zeal,
                              &result->fbi_pool, &result->press_orgs,
                              std::move(result->name_grids),
                              result->boot ? &*result->boot : nullptr) ||
        !world_.grid()) {
        std::fprintf(stderr, "[app] new-game: world install failed\n");
        return false;
    }
    if (params.generator_pre_v301)
        world_.set_city_generator_stamp(static_cast<std::uint16_t>(ident->version));
    // Legacy cities finish their names inside generate_city.
    if (!result->boot)
        const_cast<core::CityGrid*>(world_.grid())
            ->set_street_names(std::move(result->street_ver), std::move(result->street_hor));
    cmd_.set_economy_strength({setting(core::Rule::Economy, ui::kEconomyPct[params.difficulty])});
    // The session AI-difficulty byte = the SAME value generation just
    // rolled the personality bands with (the two must agree —
    // the old post-generation settings read let them diverge).
    cmd_.set_opponents_ai({params.ai_difficulty});
    // 0x654C50's last step (@0x6565C3, `0x43B370(stats)`) samples the finished city,
    // economy strength included, as the ring's first frame.
    world_.push_setup_stats_frame();
    const std::string title =
        "New City #" + std::to_string(params.seed);
    rebuild_view(title);
    return true;
}

// Effective boot-path AI difficulty: the --ai override (QA session
// knob, v0.13.35) wins over the settings default — resolved BEFORE
// generation so the personality band roll sees it.
int Session::boot_ai_difficulty() const {
    if (cfg_.ai_override >= 0) return std::clamp(cfg_.ai_override, 0, 3);
    return std::clamp(settings_.get_int("DEFAULT_OPPONENTS", 1), 0, 3);
}

// One-line "[sim] config" echo of the session difficulty knobs actually
// applied (observability: soak logs previously could not tell a
// Passive-floor run from a Normal one without code forensics).
void Session::echo_sim_config(const char* origin) const {
    core::sim_log("config[%s]: scene '%s' opponents %d (%s) economy %d%%",
                  origin, scene_name.c_str(), world_.opponents_ai(),
                  ui::kOpponentNames[std::clamp(world_.opponents_ai(), 0,
                                                3)],
                  world_.economy_strength());
}

// In-session GOCS loads (F9 quickload + the book's Save&Load
// LOAD plate) run the BOOT construction, not just the snapshot apply.
// load_world_state alone patches the save's record sets onto the LIVE
// world, so live state outside the serialized image — cells the session
// churned/burned/drifted AFTER the save was written, the justice alert
// queue, fire-pass scratch — survived an in-session load and shifted the
// replay: the round-4 cert measured 50/77 divergent digest lines from a
// one-cell-shifted kill onward, while a FRESH PROCESS loading the same
// file replayed 0/79 (its base state is the freshly-built scene). Rebuild
// the scene from disk exactly like the fresh-boot/menu-load/Continue
// chain (regenerate for "New City #<seed>" titles), then apply the
// snapshot — the v0.13.16 "New Game always reloads" fix is the same
// de-shortcutting one lane over. Session knobs the scene rebuild resets
// (economy %, opponents AI, the human gang colour) are captured and
// re-applied; the snapshot owns everything else. Failure contract: every
// gate that can refuse (missing file, foreign scene, corrupt v14 body)
// runs BEFORE the teardown, so a refused load keeps the live session
// (the old in-place apply could refuse mid-parse and leave a
// half-written world — strictly worse).
bool Session::reload_from_save(const std::string& spath,
                               core::SaveView& sv, bool* rebuilt) {
    if (rebuilt) *rebuilt = false;
    std::string sscene;
    std::uint32_t sweek = 0;
    if (!core::peek_save_state(spath, &sscene, &sweek)) return false;
    if (sscene != scene_name) return false;   // stale cross-scene file
    if (!core::verify_save_state(spath)) return false;
    const int eco = world_.economy_strength();
    const int opp = world_.opponents_ai();
    // "New City #" regeneration must re-run the generator with the
    // ORIGINAL difficulty band (it shapes generation, not just the
    // economy knob); the live victory block still carries it.
    const int gen_diff =
        std::clamp(world_.victory().economy_strength, 0, 2);
    std::string player;
    int colour = -1;
    for (const core::GangDef& g : world_.gangs())
        if (&g == local_gang_def(world_)) {
            player = g.name;
            colour = g.colour_index;
            break;
        }
    bool scene_ok;
    // v24: rebuild with the FILE's generation identity (pre-v24 files
    // carry none — the live-session knobs stand). A v62 file
    // also names its own knobs, for either kind of scene.
    core::SaveGenIdentity gi;
    core::peek_generation_identity(spath, &gi);
    bool ok;
    if (sscene.rfind("New City #", 0) == 0) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        // (any generate / load attempt tears the live scene down)
        if (rebuilt) *rebuilt = seed != 0;
        scene_ok =
            seed != 0 && generate_scene(seed, gen_diff, opp, player, &gi);
        ok = scene_ok && core::load_world_state(world_, scene_name, spath, &sv);
    } else {
        if (rebuilt) *rebuilt = true;
        ok = load_scenario_layout(world_, gi, scene_ok, [&] {
            scene_ok = load_scene(sscene, &gi);
            return scene_ok && core::load_world_state(world_, scene_name, spath, &sv);
        });
    }
    // Merge 36: a "New City" file stamped below v80 whose body holds the v80 roster (a
    // restamped file) refuses the merged regeneration; retry with the v80 generator. A real
    // pre-v80 file loads on the first pass and never reaches this.
    if (!ok && scene_ok && sscene.rfind("New City #", 0) == 0 && core::regen_pre_v93(gi)) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        core::SaveGenIdentity gi80 = gi;
        gi80.version = core::current_save_version();   // G2B: the current generator
        scene_ok = generate_scene(seed, gen_diff, opp, player, &gi80);
        ok = scene_ok && core::load_world_state(world_, scene_name, spath, &sv);
    }
    // After every load, as start_save does. The scene's own planes are those of its first day.
    if (ok) core::rebuild_territory_planes(*world_.grid(), human_gang_idx(world_));
    if (scene_ok) {
        // Applied even when the snapshot itself refused (exotic: the
        // scenario file changed on disk since the save) so the fallback
        // fresh scene still runs the session difficulty.
        // A v62 snapshot brought the save's own two knobs (the
        // loader applied them); they go through the command surface as
        // they stand. Only an older file takes the live session's.
        const bool own = ok && gi.has_session;
        cmd_.set_economy_strength({own ? world_.economy_strength() : eco});
        cmd_.set_opponents_ai({own ? world_.opponents_ai() : opp});
        // A v104 file carries every gang's colour row (the loader
        // applied them); an older one keeps the live session's pick, as before. Only a
        // generated city takes the pick at all (0x46B7C0 runs on the mode-2 build alone; a
        // scenario's colours are its section-6 map).
        const bool own_colours = ok && gi.version >= 104;
        if (colour >= 0 && !own_colours && sscene.rfind("New City #", 0) == 0)
            cmd_.set_gang_colour({colour});
    }
    if (ok) capture_start_ids();   // 0x657D90 after any master load
    return ok;
}

// The boot session: shared by every dump and by autoplay (the menu's
// own starts rebuild through start_pick).
bool Session::boot() {
    if (!cfg_.load_save.empty()) {
        const StartResult r = start_save(cfg_.load_save, 1, boot_ai_difficulty(), "");
        if (!r.started) std::fprintf(stderr, "[app] --load %s: %s\n", cfg_.load_save.c_str(), r.load_fail_detail.c_str());
        return r.started;
    }
    // --mod <folder>, the data files the boot game takes.
    std::vector<core::ModFile> mod_files;
    if (!cfg_.mod.empty()) {
        std::filesystem::path dir = std::filesystem::path(cfg_.mod).lexically_normal();
        if (!dir.has_filename()) dir = dir.parent_path();   // a trailing separator
        std::string problem;
        auto files = load_mod(dir.has_parent_path() ? dir.parent_path() : std::filesystem::path("."),
                              dir.filename().string(), &problem);
        if (!files) {
            std::fprintf(stderr, "[app] --mod %s: %s\n", cfg_.mod.c_str(), problem.c_str());
            return false;
        }
        mod_files = std::move(*files);
    }
    if (cfg_.new_game) {
        const std::uint32_t boot_seed =
            cfg_.new_game_seed
                ? cfg_.new_game_seed
                : static_cast<std::uint32_t>(
                      std::chrono::steady_clock::now().time_since_epoch().count() &
                      0x7FFFFFFF);
        CustomGamePtr custom;
        if (!cfg_.custom_game.empty()) {   // --custom-game <file of "key=value" lines>
            const data::DataFile f = data::read_data_file(cfg_.custom_game);
            std::string problem = f.ok() ? std::string{} : f.why();
            auto rules = f.ok() ? core::CustomRules::parse(f.text, &problem) : std::nullopt;
            if (!rules) {
                std::fprintf(stderr, "[app] --custom-game %s: %s\n", cfg_.custom_game.c_str(), problem.c_str());
                return false;
            }
            custom = std::make_shared<const core::CustomGame>(core::CustomGame{std::move(*rules), mod_files});
        } else if (!mod_files.empty()) {
            custom = std::make_shared<const core::CustomGame>(core::CustomGame{{}, mod_files});
        }
        if (!generate_scene(boot_seed, 1, boot_ai_difficulty(), "", nullptr, std::move(custom))) return false;
    } else {
        CustomGamePtr custom;
        if (!mod_files.empty())
            custom = std::make_shared<const core::CustomGame>(core::CustomGame{{}, std::move(mod_files)});
        if (!load_scene(cfg_.scene, nullptr, std::move(custom))) return false;
        // (residual): the CLI --scene boot path applies the same
        // session defaults as an interactive scenario start. A retail
        // scenario started from the Scenarios page reads city+0x25BD = 0 with the
        // menu on Normal (live read, and +0x518 takes the /2 arm in all three runs),
        // so a scenario keeps the byte at 0. the "copies the menu record at
        // every start" doesn't hold on this path. generate_scene already covers the
        // --new-game boot branch above.
        // The scenario's own section-1 economy byte (0x450F80); the menu's
        // Economy reaches only a generated city (0x654C50).
        cmd_.set_economy_strength({scene_economy_pct(world_)});
        cmd_.set_opponents_ai({0});
    }
    // --ai passive|normal|aggressive (QA): explicit boot-session override
    // on top of the settings default (both boot branches).
    if (cfg_.ai_override >= 0) cmd_.set_opponents_ai({cfg_.ai_override});
    echo_sim_config("boot");
    return true;
}

int Session::rule(const char* key, int fallback) const {
    const auto it = own_rules_.find(key);
    return it != own_rules_.end() ? it->second : settings_.get_int(key, fallback);
}

// SAVE-04: the settings block dword_902914 (40 bytes) of the game that is played. A load puts the loaded game's in
// place of the menu's (0x657D90 L4218), and Restart (0x7047D0) and Start a New City (0x7045F0) begin from it.
std::map<std::string, int> Session::played_rules() const {
    const core::VictoryInfo& v = world_.victory();
    return {{"SP_FIX_ORIGINAL_BUGS", world_.fix_original_bugs() ? 1 : 0},
            {"DEFAULT_MONEY", v.starting_cash},
            {"DEFAULT_HOODS", v.starting_hoods},
            {"DEFAULT_TERRITORY", v.starting_blocks},
            {"DEFAULT_GAMETYPE", v.type},
            {"DEFAULT_SGTERRITORY", v.target_blocks},
            {"DEFAULT_SGWEALTH", static_cast<int>(v.target_assets)},
            {"DEFAULT_SGPOWER", v.target_weeks}};
}

// One starting city on every PC. All that a single-player start takes from the settings, the
// menu or the PC comes from the setup, and the settings are read again once this returns.
bool Session::start_match(const mp::MatchSetup& m, int local_seat, std::string& error, const mp::CityCopy* copy) {
    const std::uint8_t mask = m.human_mask();
    if (!m.rules.valid() || m.seats.size() != mp::kMaxSeats || local_seat < 0 ||
        local_seat >= static_cast<int>(mp::kMaxSeats) || !(mask & (1u << local_seat))) {
        error = "The host sent settings this game cannot use.";
        return false;
    }
    mp::MatchRules r = m.rules;
    CustomGamePtr custom;
    if (r.custom()) {
        std::optional<core::CustomGame> game = r.custom_game();
        if (!game) {
            error = "The host sent settings this game cannot use.";
            return false;
        }
        core::CustomRules& s = game->rules;
        // Gangs are by place: a person in the third place needs a third gang.
        const int places = std::bit_width(static_cast<unsigned>(mask));
        if (r.new_city() && s.get(core::Rule::Gangs) < places) s.set(core::Rule::Gangs, places);
        // The settings stand for the lobby's own choices.
        r.economy = 1;
        r.ai = core::rivals_attitude(s, !r.new_city());
        r.money = s.get(core::Rule::Money);
        r.hoods = s.get(core::Rule::Hoods);
        r.businesses = s.get(core::Rule::Businesses);
        r.gametype = 0;
        r.fix_original_bugs = s.get(core::Rule::FixOriginalBugs) == 1;
        if (game->changed()) custom = std::make_shared<const core::CustomGame>(std::move(*game));
    }
    own_rules_ = {{"SP_FIX_ORIGINAL_BUGS", r.fix_original_bugs}, {"HOST_GERMAN", r.host_german},
                    {"MAP_W", r.map_w}, {"MAP_H", r.map_h}, {"DEFAULT_MONEY", r.money},
                    {"DEFAULT_HOODS", r.hoods}, {"DEFAULT_TERRITORY", r.businesses},
                    {"DEFAULT_GAMETYPE", r.gametype}, {"DEFAULT_SGTERRITORY", r.sg_territory},
                    {"DEFAULT_SGWEALTH", r.sg_wealth}, {"DEFAULT_SGPOWER", r.sg_power}};
    const auto keep_ids = start_ids_;
    for (std::size_t g = 0; g < start_ids_.size(); ++g) {
        const mp::Identity& who = m.seats[g].who;
        start_ids_[g] = {};
        if (!m.seats[g].human) continue;
        start_ids_[g].first = who.first;
        start_ids_[g].nick = who.nick;
        start_ids_[g].last = who.last;
        start_ids_[g].female = who.female;
        start_ids_[g].ethnic = who.ethnic;
        start_ids_[g].face = who.face;
    }
    const bool gen = r.new_city();
    const mp::Identity& one = m.seats[0].who;
    world_.set_career_stamp(0);
    player_gangs_ = mask;
    world_.set_custom_players(mask);
    const StartResult res = start_pick(r.city, r.economy, r.ai,
                                       m.seats[0].human ? leader_initial_name(one.first, one.last)
                                                        : std::string{},
                                       custom);
    bool ok = res.started;
    if (!ok) error = "This city could not be opened: " + (r.city_name.empty() ? r.city : r.city_name);
    if (ok && !world_.set_human_gangs(mask)) {
        error = "This city has no gang for one of the players.";
        ok = false;
    }
    if (ok) {
        // A new city names only its first gang from the menu; a scenario has already named all four.
        if (gen)
            for (std::size_t g = 1; g < start_ids_.size(); ++g) {
                const auto& id = start_ids_[g];
                world_.apply_start_identity(g, id.first, id.nick, id.last, id.female, id.ethnic, id.face);
            }
        for (std::size_t g = 0; g < m.seats.size(); ++g)
            if (m.seats[g].human) world_.set_human_gang_colour(m.seats[g].colour, static_cast<int>(g));
        world_.set_local_gang(local_seat);
        world_.set_career_stamp(m.career_stamp);
        world_.set_planning_enabled(true);
        world_.scheduler().set_paused(false);
        world_.enter_planning();
    }
    if (ok && copy) ok = put_copy(*copy, mask, local_seat, error);
    start_ids_ = keep_ids;
    own_rules_.clear();
    player_gangs_ = 1;
    world_.set_custom_players(0);
    return ok;
}

// The match's own city stands; the copy goes over it by the way every saved game is loaded. What the
// file leaves out (the clock, and the app's switches) comes from the checkpoint.
bool Session::put_copy(const mp::CityCopy& copy, std::uint8_t mask, int local_seat, std::string& error) {
    namespace fs = std::filesystem;
    error = "The host's city could not be opened.";
    std::error_code ec;
    fs::path file = fs::temp_directory_path(ec);
    if (ec) return false;
    file /= "opengangsters-" + std::to_string(std::random_device{}()) + ".gocsave";
    core::SaveView camera;
    const bool ok = copy.at.scene == scene_name && mp::write_file(file, copy.bytes) &&
                    reload_from_save(util::path_text(file), camera);
    fs::remove(file, ec);
    if (!ok || (world_.planning() != copy.at.planning)) {
        std::printf("[mp] the copied city did not open: scene '%s' here '%s', loaded %d, planning %d (host %d)\n",
                    copy.at.scene.c_str(), scene_name.c_str(), ok ? 1 : 0, world_.planning() ? 1 : 0, copy.at.planning ? 1 : 0);
        return false;
    }
    // The seats as they were: a gang that is out keeps its player, so the mask is the match's.
    for (int g = 0; g < static_cast<int>(mp::kMaxSeats); ++g)
        if (world_.human_gang(g) != (((mask >> g) & 1) != 0)) {
            std::printf("[mp] the copied city has other players (gang %d)\n", g);
            return false;
        }
    world_.set_local_gang(local_seat);
    world_.set_planning_enabled(true);
    world_.scheduler().set_speed_level(copy.at.speed);
    world_.scheduler().set_paused(copy.at.paused);
    error.clear();
    return true;
}

Session::StartResult Session::start_pick(const std::string& pick,
                                         int economy, int opponents,
                                         const std::string& menu_leader, CustomGamePtr custom, bool again) {
    if (again) {
        const core::VictoryInfo now = world_.victory();
        const int rivals = world_.opponents_ai();
        own_rules_ = played_rules();
        const auto& boss = start_ids_[0];   // 0x65D200: the loaded command's, after a load
        StartResult res = start_pick(pick, now.economy_strength, rivals,
                                     boss.last.empty() ? menu_leader : leader_initial_name(boss.first, boss.last),
                                     std::move(custom));
        own_rules_.clear();
        return res;
    }
    StartResult res;
    res.restart_pick = pick;
    std::string leader = menu_leader;   // the gang goes by it
    // A leader of the original's own comes with his name and face, in the place of the menu's.
    if (custom && custom->leader != 0)
        if (const auto who = character(assets_, custom->leader, true)) {
            start_ids_[0] = {who->name.first, who->name.nick, who->name.last, who->person.gender == 2,
                             who->person.ethnic, who->person.face_bits};
            leader = leader_initial_name(who->name.first, who->name.last);
        }
    if (pick.rfind("new:", 0) == 0) {
        // Menu mode 2: generate a fresh random city. Seed from the
        // pick's own suffix ("new:12345" — the restart wrapper
        // replays the SAME city like retail's 0x7045F0 re-run), else
        // --seed, else the wall clock (the original has no
        // user-visible map seed either).
        std::uint32_t seed = 0;
        if (pick.size() > 4)
            seed = static_cast<std::uint32_t>(
                std::strtoul(pick.c_str() + 4, nullptr, 10));
        if (!seed) seed = cfg_.new_game_seed;
        if (!seed)
            seed = static_cast<std::uint32_t>(
                std::chrono::steady_clock::now()
                    .time_since_epoch()
                    .count() &
                0x7FFFFFFF);
        res.started = generate_scene(seed, economy, opponents, leader, nullptr, std::move(custom));
        if (!res.started) res.data_fail_file = data_fail_file_;
        res.restart_pick = "new:" + std::to_string(seed);   // replay
    } else if (pick.rfind("gocsave:", 0) == 0) {
        // R9: menu-load a native GOCS save (quicksave / weekly
        // autosave / vault slot): Session::start_save.
        const std::string file = "saves/" + pick.substr(8);
        res = start_save(file, economy, opponents, leader);
        if (!res.started) {
            res.restart_pick = pick;
            std::printf("[menu] LOAD FAILED <- %s%s%s\n", file.c_str(),
                        res.load_fail_detail.empty() ? "" : " | ",
                        res.load_fail_detail.c_str());
        }
    } else {
        // ALWAYS reload from disk. The old `pick ==
        // scene_name` shortcut reused the live world when the
        // picked scenario was already loaded, so "New Game"
        // resumed the previous session (old week/cash/
        // casualties) instead of starting fresh.
        const bool is_tutorial = pick.rfind("tutorial:", 0) == 0;
        const bool is_save = pick.rfind("save:", 0) == 0;
        res.started = load_scene(pick, nullptr, std::move(custom));
        res.scenario_start = res.started;
        if (!res.started && !mod_problem_.empty()) res.data_fail_file = data_fail_file_;
        if (res.started) {
            // / (0x72BA90 case 4 / 6, case 3 for a retail save). The menu's
            // identity[0] is applied right after a scenario load (L163 / L169); a tutorial
            // master-loads (identity[0..3] := the commands'), restores identity[0] (L176),
            // applies (L177) and sets city+0x2EC2 (L178); a retail save import applies
            // nothing (case 3) but leaves identity[] = the commands'.
            if (is_tutorial || is_save) {
                const auto keep0 = start_ids_[0];
                capture_start_ids();
                if (is_tutorial) start_ids_[0] = keep0;
            }
            if (!is_save) apply_start_ids();
            if (is_tutorial) world_.set_tutorial(true);
        }
        // A scenario start's knobs, settled here with every other pick's.
        // The economy is the file's own section-1 byte, never the menu's (0x450F80
        // / 0x657D90 @0x658071). DEFAULT_OPPONENTS reaches no scenario,
        // a retail scenario reads the opponents byte 0 whatever the menu's Normal says.
        if (res.started) {
            // A custom game's economy is a share of the map's own; its opponents are the map's
            // until the player picks others.
            const core::CustomGame* own = world_.custom_game();
            const int share = own ? own->rules.get(core::Rule::Economy) : 100;
            cmd_.set_economy_strength({scene_economy_pct(world_) * share / 100});
            cmd_.set_opponents_ai({own ? core::rivals_attitude(own->rules, true) : 0});
        }
    }
    return res;
}

// The GOCS file load every topology shares (the menu's "gocsave:" pick and
// the cold Continue). The header names the scene; rebuild it (regenerate
// for "New City #<seed>"), then apply the snapshot.
Session::StartResult Session::start_save(const std::string& file, int economy,
                                         int opponents,
                                         const std::string& leader) {
    StartResult res;
    std::string sscene;
    std::uint32_t sweek = 0;
    std::uint32_t sgw = 0, sgh = 0;
    if (!core::peek_save_state(file, &sscene, &sweek, &sgw, &sgh)) return res;
    // Every gate that needs no world runs BEFORE the scene is
    // rebuilt (magic, version, the v14 body checksum), as reload_from_save's
    // do. The rebuild came first: a file the loader was always going to
    // refuse cost the player the session behind the menu.
    if (!core::verify_save_state(file)) return res;
    // v24: the file's generation identity beats the session's
    // settings-derived name/context. F4 (v62): and its knobs beat
    // the menu's.
    core::SaveGenIdentity gi;
    core::peek_generation_identity(file, &gi);
    const std::uint32_t builds0 = world_builds_;
    const bool generated = sscene.rfind("New City #", 0) == 0;
    bool scene_ok = false;
    bool loaded;
    if (generated) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        scene_ok = seed != 0 &&
                   generate_scene(seed, economy, opponents, leader, &gi);
        loaded = scene_ok && core::load_world_state(world_, sscene, file, &res.gsv);
    } else {
        loaded = load_scenario_layout(world_, gi, scene_ok, [&] {
            scene_ok = load_scene(sscene, &gi);
            return scene_ok && core::load_world_state(world_, sscene, file, &res.gsv);
        });
    }
    // Merge 36: as reload_from_save, a sub-v80 stamp on a v80-roster body retries the v80
    // generator once (a restamped file; a real pre-v80 file loads on the first pass).
    if (!loaded && scene_ok && generated && core::regen_pre_v93(gi)) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        core::SaveGenIdentity gi80 = gi;
        gi80.version = core::current_save_version();   // G2B: the current generator
        scene_ok = generate_scene(seed, economy, opponents, leader, &gi80);
        loaded = scene_ok && core::load_world_state(world_, sscene, file, &res.gsv);
    }
    if (loaded) {
        core::rebuild_territory_planes(*world_.grid(), human_gang_idx(world_));
        capture_start_ids();   // 0x657D90 after any master load
        res.started = true;
        res.gsv_loaded = true;
        // "play again" from a loaded session restarts the
        // UNDERLYING city fresh (retail restarts the level, never the
        // snapshot).
        res.restart_pick = generated ? "new:" + sscene.substr(10) : sscene;
        // The session's two knobs. A v62 snapshot carries the
        // save's own and the loader has applied them (they go through the
        // command surface as they stand); an older file has none and takes
        // the menu's current ones, as every load did. Before v62 every load
        // took the menu's: a scenario session (opponents AI 0) came back at
        // the menu's level, and so did a game saved under other settings.
        const bool own = gi.has_session;
        // A pre-v62 scenario file takes the scene's own section-1 byte; only a
        // generated city falls back to the menu (the regeneration input).
        cmd_.set_economy_strength(
            {own ? world_.economy_strength()
                 : generated ? ui::kEconomyPct[std::clamp(economy, 0, 2)]
                             : scene_economy_pct(world_)});
        cmd_.set_opponents_ai({own ? world_.opponents_ai() : opponents});
        return res;
    }
    // Refused after the rebuild. The world is a fresh scene (or
    // half of one) and the session that was live is gone; the caller is
    // told, so nothing offers to continue it.
    res.rebuilt = world_builds_ != builds0;
    if ((generated || !data_fail_file_.empty()) && !scene_ok)
        res.data_fail_file = data_fail_file_;   // (a missing sim table too)
    else if (!scene_ok && sscene.rfind("save:", 0) == 0)
        res.data_fail_file = "Saved Games\\" + sscene.substr(5, sscene.rfind('#') - 5);   // B135
    if (scene_ok && world_.grid() && sgw != 0 &&
        (sgw != world_.grid()->width() || sgh != world_.grid()->height())) {
        // F2 (formalized deviation of record): retail
        // citygen is FIXED 40x32 (city[178]/[179],
        // the retail New Game has no map-size input), so the
        // rebuilt scene can never match a save written under
        // the QA-only --map-w/--map-h override. Refuse loudly
        // instead of the bare LOAD FAILED.
        res.load_fail_detail =
            "SAVE IS A " + std::to_string(sgw) + "x" + std::to_string(sgh) +
            " CITY - THIS SESSION " + "GENERATES " +
            std::to_string(world_.grid()->width()) + "x" +
            std::to_string(world_.grid()->height()) +
            " (RELAUNCH WITH --map-w/--map-h TO LOAD)";
    }
    return res;
}

bool Session::load_snapshot(const std::string& scene, const std::string& path,
                            core::SaveView* sv) {
    const bool ok = core::load_world_state(world_, scene, path, sv);
    if (ok) core::rebuild_territory_planes(*world_.grid(), human_gang_idx(world_));
    return ok;
}

}  // namespace goc::game
