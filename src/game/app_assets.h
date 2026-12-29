// The app's scene-independent asset set — every art bank,
// font, data table and UI sound app.cpp's run() used to load inline in its
// prologue, owned by ONE object. Loaded once at boot from the install
// (read-only VFS); nothing here depends on the loaded scene. Absent optional
// files leave their member empty (each consumer has a documented fallback);
// only the core art set (game.pal + locations.tyl/.dat) is fatal.
//
// The per-bank spec anchors live at the load sites (app_assets.cpp).
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/heads/heads.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/sound_dat.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/fire/appearance_gen.h"
#include "core/move/movement.h"
#include "core/rules/characters.h"
#include "data/names/names_dat.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/unused_tables.h"
#include "data/xtx/vehicle_script.h"
#include "data/xtx/xtx_tables.h"
#include "game/spr_font.h"
#include "platform/audio/audio.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game {

// (step 4): 0x5C2780 (from 0x72BA90 @0x72BE1D-@0x72BE33, arg
// `dword_902860 == 7`, kept at map+0x24E5) picks the people bank by the host language and the
// GlobalMemoryStatus dwTotalPhys >= 0x1800000 (24 MiB) test: German PeopleSprites2.dat
// (0x7A4B68, @0x5C2835) / PeopleSprites4.dat (0x7A4B38, @0x5C27C8, < 24 MiB); otherwise
// PeopleSprites.dat (0x7A4BC8, @0x5C2916) / PeopleSprites3.dat (0x7A4B98, @0x5C28A9, < 24 MiB).
struct PeopleBankFile {
    std::uint32_t addr = 0;   // the name string's address (the registry key)
    const char* name = "";
};
inline PeopleBankFile people_bank_file(bool german, bool ram_24mib) {
    if (german)
        return ram_24mib ? PeopleBankFile{0x7A4B68, "graphics\\PeopleSprites2.dat"}
                         : PeopleBankFile{0x7A4B38, "graphics\\PeopleSprites4.dat"};
    return ram_24mib ? PeopleBankFile{0x7A4BC8, "graphics\\PeopleSprites.dat"}
                     : PeopleBankFile{0x7A4B98, "graphics\\PeopleSprites3.dat"};
}

// A people file and what the simulation reads of it: the frames and strides of every movement.
struct PeopleFile {
    assets::PeopleBank bank;
    core::AnimBankShape shapes;
};
core::AnimBankShape shapes_of(const assets::PeopleBank& bank);
std::optional<PeopleFile> load_people(const platform::Vfs& vfs, const PeopleBankFile& file, const assets::Palette& pal);

struct AppAssets {
    // The host language flag (retail dword_902860 == 7, read by the app layer
    // before load(); false in every test and tool). The RAM test always passes on a host the
    // recode runs on, so the >= 24 MiB arm is taken.
    bool host_german = false;
    PeopleBankFile people_file = people_bank_file(false, true);
    // ---- the world view's art (fatal set first) ----------------------------
    std::optional<assets::Palette> pal;              // Graphics/game.pal
    std::optional<assets::TileBank> tiles;           // locations.tyl
    std::optional<assets::LocationsDat> templates;   // locations.dat
    // The exact registry of the same file (0x727660's content object at
    // city+0x7B8), injected into the World by Session::inject_tables.
    std::optional<core::AppearanceRegistry> appearance_registry;
    std::optional<assets::FurnitureBank> furniture;
    std::optional<assets::PeopleBank> people;
    std::optional<assets::SpriteBank> shadow;   // shadow.spr
    std::optional<assets::DamageBank> damage;

    // ---- data tables the World is injected with ----------------------------
    std::optional<data::HitDamageTables> combat;
    std::optional<data::CrimeTable> crime_table;
    std::optional<data::VehicleScriptTable> vehicle_scripts;   // Graphics\VehicleScript.vs (0x6A5150)
    std::optional<data::GameConstants> game_constants;
    std::optional<data::IntTable> suspicion_table;   // Business Suspicion
    std::optional<data::CartTable> cart_table;
    std::optional<data::CharGenTable> chargen_table;
    std::optional<data::HoodsTable> hoods_table;
    // What the original's files have and its game leaves out, for New Custom Game's Easter Eggs.
    data::UnusedTables unused;
    std::vector<core::HistoricalPerson> historical;   // the eleven of DefaultHST
    std::optional<data::NamesDat> names_dat;
    std::optional<data::ActionsTable> actions;
    std::optional<data::EconomicsTable> econ;        // Economics.xtx
    std::optional<data::IllegalEconomicsTable> illegal_econ;   // Illegal Economics.xtx (grammar)
    core::AnimBankShape anim_shapes;                 // from the people bank

    // ---- fonts + help text --------------------------------------------------
    // ui_font = TextFont.spr with the Interface\800 Font.spr hi-res twin;
    // menu_font = the 800 Font.spr (letterform-repaired); tip_font =
    // TooltipFont.spr; sp_* = the newspaper's three SP fonts.
    std::optional<SprFont> ui_font, menu_font, tip_font;
    std::optional<SprFont> sp_headline, sp_title, sp_leader;
    std::vector<std::string> tooltips;      // Help\Tooltips.{idx,dat}
    std::vector<std::string> help_topics;   // Help\Help.{idx,dat}
    // Data\LastWeekReport's 13 boss-report lines (0x437A50 ->
    // the event log +0x3F4), the 0x439B30 report-page templates.
    std::vector<std::string> last_week_report;

    // ---- front-end menu pages ----------------------------------------------
    std::optional<assets::Bmp8> menu_bmp, page_scen_bmp, page_load_bmp,
        page_hof_bmp, page_hof2_bmp, page_new_bmp, page_details_bmp,
        page_options_bmp, page_short_bmp, page_adv_bmp, page_tut_bmp, page_mp_bmp;
    std::optional<assets::SpriteBank> menu_buttons;
    std::optional<assets::SpriteBank> menu_flags;   // the gang-flag pairs

    // ---- window chrome, portraits, floating windows ------------------------
    std::optional<assets::SpriteBank> ui_chrome;     // Sprites.spr (+cursors)
    std::optional<assets::HeadsCatalog> heads_cat;
    std::optional<assets::HeadsCatalog> heads_cat_hi;   // Interface\800
    // dword_7AFA00 at 640 (0x5FDF90: "%sHeads.dat" under Interface\640\, 64 px)
    // and dword_7C0018, the app-init manager 0x72BA90 (@0x72BC0F-@0x72BC2B) the street business
    // popup's plate always reads. Menu\Faces (heads_cat) is the front end's alone.
    std::optional<assets::HeadsCatalog> heads_cat_640;
    // The rung's Hatless Heads.dat (0x5FDF90 dword_7AFA04),
    // the newspaper photo catalog (0x53F4E0 -> 0x53E090).
    std::optional<assets::HeadsCatalog> hatless_cat;      // Interface\640
    std::optional<assets::HeadsCatalog> hatless_cat_hi;   // Interface\800
    std::optional<assets::SpriteBank> clock_bank, clock_btns;
    std::optional<assets::SpriteBank> dots_bank, hq_bank, medmap_bank;
    // Graphics\Arrows.spr, the list boxes' scroll arrows (0x6FE510).
    std::optional<assets::SpriteBank> arrows_bank;
    std::optional<assets::TileBank> roof_tiles, med_borders;   // Rooftop
    // 102: the City Plan's banks (map+0x52C / +0x648 / +0x764).
    std::optional<assets::TileBank> plan_tiles, eco_tiles, low_borders;
    // The factory message box's button art (MsgBoxWindow_LoadButtonsSpr
    // 0x4A5630 loads Graphics\\Buttons.spr; the button-set codes of
    // MsgBoxWindow_Build 0x4A5830 index it: 6/8 thumbs up/down = the YES/NO
    // pair, 10 thumbs up = OK, 4 thumbs down; +1 = the red-ringed face).
    std::optional<assets::SpriteBank> msgbox_buttons;
    std::optional<assets::SpriteBank> bizwin_bank, winicons_bank;
    // 106: the type-8 tagged list's two tabs (0x68DD00).
    std::optional<assets::SpriteBank> tag_buttons;
    // Graphics\MessageButtons.spr (the reader bar, 0x69AB90).
    std::optional<assets::SpriteBank> msg_buttons;

    // ---- the management book: the 640 set (mg_*) and its 800 twins (mh_*) --
    std::optional<assets::SpriteBank> mg_ll, mg_ll1, mg_lr, mg_lr1, mg_lwr1,
        mg_cb1, mg_lwl, mg_lwl1, mg_lwr, mg_map, mg_spres, mg_cb, mg_cc, mg_os, mg_os1, mg_ar, mg_dp, mg_dp1,
        mg_gs, mg_gs1, mg_spres1;
    // The accountant LEFT page banks (AccountantLeftScreen /
    // AccountantLeftScreen1 — the 0x4747C0 AcctLeft / AcctLeft1 records).
    std::optional<assets::SpriteBank> mg_al, mg_al1, mh_al, mh_al1;
    std::optional<assets::SpriteBank> mh_ll, mh_ll1, mh_lr, mh_lr1, mh_lwr1,
        mh_cb1, mh_lwl, mh_lwl1, mh_lwr, mh_map, mh_spres, mh_cb, mh_cc, mh_os, mh_os1, mh_ar, mh_dp, mh_dp1,
        mh_gs, mh_gs1, mh_spres1;
    std::optional<assets::Bmp8> desk1024_bmp;        // the 1024 desk surround
    // Graphics\Loading / Prison 640 / 800 / 1024 (0x62F890): slots
    // 0-2 Loading, 3-5 Prison (game/ui/backdrop.h backdrop_slot).
    std::array<std::optional<assets::Bmp8>, 6> backdrop_bmp;
    std::optional<assets::SpriteBank> mh_pagebottom;   // the paper's 1024 cap
    // The book is drawable at all (the 640 core banks loaded) / the 800 rung
    // has its core twins.
    bool mgmt_ok = false;
    bool hi_ok = false;

    // ---- newspaper + save vault --------------------------------------------
    std::optional<assets::Bmp8> news_bmp, news8_bmp;
    std::optional<assets::SpriteBank> news_bank, news1_bank, sav_bank,
        sav1_bank;
    std::optional<assets::SpriteBank> mh_news, mh_news1, mh_sav, mh_sav1;

    // ---- sounds --------------------------------------------------------------
    platform::SoundBuffer snd_click, snd_invalid, snd_message;   // UI .raw
    std::optional<assets::SoundDat> sound_dat;   // the event clip archive

    // Load everything from the install (stdout/stderr report each bank like
    // the inline loads did). false = the fatal art set is missing or
    // undecodable — the app exits 1.
    bool load(const platform::Vfs& vfs);

    // The sim-table set the engine requires, in retail's load order
    // (0x650EE0 then 0x654C50, then the binaries the sim reads). Retail's city
    // constructor reads each raw, with no table-absent arm: one code path, always
    // fed by the real tables. Returns the first one that is not loaded, by retail's
    // name, or "" when all are present (the twin .txt / .xtx file of each counts).
    std::string first_missing_sim_table() const;
};

}  // namespace goc::game
