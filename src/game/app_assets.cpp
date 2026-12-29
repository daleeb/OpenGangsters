// The scene-independent asset loads, moved verbatim out
// of app.cpp's run() prologue. The comments below are the load sites' own
// (spec anchors per bank); see app_assets.h for the member map.
#include "game/app_assets.h"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "assets/tooltips_dat.h"
#include "data/xtx/data_file.h"
#include "data/xtx/token_file.h"
#include "game/hof.h"
#include "platform/vfs/vfs.h"
#include "present/views/gang_art.h"
#include "present/views/poi_icons.h"

namespace goc::game {

namespace {
// One table's text through 0x701470's rule (data::read_data_file),
// with retail's own requested name ("Data\\CART.txt" ...): a plain modded .txt
// wins, the shipped .xtx (decoded) is the fallback. A miss says which names
// were tried and why on stderr (and so in log.txt).
// `addr` is the retail literal's address; its spelling persists (the
// 0x701470 rewrite of the caller's buffer, kept for the whole process).
std::optional<std::string> table_text(const platform::Vfs& vfs, std::uint32_t addr,
                                      const char* retail_name) {
    data::RetailName& name = data::retail_name(addr, retail_name);
    data::DataFile f = data::read_data_file(vfs.root(), name);
    if (!f.ok()) {
        std::fprintf(stderr, "[app] %s\n", f.why().c_str());
        return std::nullopt;
    }
    return std::move(f.text);
}

// A binary file opened through 0x403067 (never decoded; a miss re-spells
// the name "...txt" and reads that plain). The bytes are the raw file.
std::optional<std::vector<std::uint8_t>> binary_bytes(const platform::Vfs& vfs,
                                                      std::uint32_t addr,
                                                      const char* retail_name) {
    data::RetailName& name = data::retail_name(addr, retail_name);
    const data::DataFile f = data::read_data_bytes(vfs.root(), name);
    if (!f.ok()) {
        std::fprintf(stderr, "[app] %s\n", f.why().c_str());
        return std::nullopt;
    }
    return std::vector<std::uint8_t>(f.text.begin(), f.text.end());
}

void print_errors(const data::DataLoadError& err) {
    for (const std::string& d : err.details) std::fprintf(stderr, "[app] %s\n", d.c_str());
}
}  // namespace

core::AnimBankShape shapes_of(const assets::PeopleBank& bank) {
    core::AnimBankShape out(bank.anim_count());
    for (std::size_t a = 0; a < bank.anim_count(); ++a) {
        const assets::PeopleAnim& anim = bank.anim(a);
        out[a].resize(anim.size());
        for (std::size_t f = 0; f < anim.size(); ++f) {
            out[a][f].n_frames = static_cast<std::uint8_t>(anim[f].frames.size());
            out[a][f].strides.assign(anim[f].rates.begin(), anim[f].rates.end());
        }
    }
    return out;
}

std::optional<PeopleFile> load_people(const platform::Vfs& vfs, const PeopleBankFile& file, const assets::Palette& pal) {
    const auto b = binary_bytes(vfs, file.addr, file.name);
    auto bank = b ? assets::PeopleBank::parse(*b, pal) : std::nullopt;
    if (!bank) return std::nullopt;
    core::AnimBankShape shapes = shapes_of(*bank);
    return PeopleFile{std::move(*bank), std::move(shapes)};
}

bool AppAssets::load(const platform::Vfs& vfs) {
    // The sprite / palette / tile / locations banks open through 0x403067
    // under retail's own spellings (0x62CB30 @0x62CB55, 0x5C1E80 -> 0x728080,
    // 0x727660 L112), so a missing file falls back to "...txt" read plain.
    const auto palBytes = binary_bytes(vfs, 0x7B3C64, "graphics\\game.pal");
    const auto tylBytes =
        binary_bytes(vfs, 0x7A48C4, "graphics\\Map Graphics\\locations.tyl");
    const auto datBytes =
        binary_bytes(vfs, 0x7BFF94, "graphics\\Map Graphics\\locations.dat");
    if (!palBytes || !tylBytes || !datBytes) {
        std::fprintf(stderr, "[app] missing art\n");
        return false;
    }
    pal = assets::Palette::parse_jasc(*palBytes);
    tiles = pal ? std::optional<assets::TileBank>(assets::TileBank::decode_locations(*tylBytes, *pal))
                : std::nullopt;
    templates = assets::LocationsDat::parse(*datBytes);
    // The exact registry (0x727660's leading bank, rec20 / rec24, LUTs) from
    // the same bytes; the game runs on it, not on the grid-derived stand-in.
    appearance_registry = core::AppearanceRegistry::parse_locations(*datBytes);
    if (!tiles || !templates || !appearance_registry) {
        std::fprintf(stderr, "[app] art decode failed\n");
        return false;
    }

    // Street furniture (optional; trees/lamps/hydrants over the ground pass).
    if (auto b = binary_bytes(vfs, 0x7A4AF4, "graphics\\VehicleAndStreetFurnitureSprites.dat"))
        furniture = assets::FurnitureBank::parse(*b, *pal);
    if (!furniture)
        std::fprintf(stderr, "[app] furniture bank missing/unparsed - props skipped\n");

    // Person sprites (optional; police/civilians as paper-doll sprites).
    // 0x5C2780's pick (PeopleSprites2.dat on a German host).
    people_file = people_bank_file(host_german, true);
    if (auto b = binary_bytes(vfs, people_file.addr, people_file.name))
        people = assets::PeopleBank::parse(*b, *pal);
    if (!people)
        std::fprintf(stderr, "[app] people bank missing/unparsed - marker fallback\n");

    // The person shadow blob (shadow.spr), opened through the 0x701470 fallback.
    // 6id.spr is not loaded (retail only checksums it, 0x5946E0).
    if (auto b = binary_bytes(vfs, 0x7BFBA8, "graphics\\shadow.spr"))
        shadow = assets::SpriteBank::decode(*b, *pal);

    // Fire/damage decal bank: burning cells draw the Damage.dat
    // flame/scorch overlay once the view is wired in rebuild_view.
    if (auto b = binary_bytes(vfs, 0x7BFFB8, "graphics\\Damage.dat"))
        damage = assets::DamageBank::parse(*b, *pal);
    if (!damage)
        std::fprintf(stderr,
                     "[app] Damage.dat missing/unparsed - fire decals off\n");

    // Combat tables (Hit/Damage) for the kill executors + the Crime table
    // for the justice pipeline + the Constants service (population targets,
    // election gates/costs, bribe quotes — loader 0x72AED0's 138 globals).
    if (auto dPath = vfs.resolve("Data")) {
        data::DataLoadError err;
        combat = data::HitDamageTables::load_from_dir(*dPath, &err);
        crime_table = data::CrimeTable::load_from_dir(*dPath, &err);
        game_constants = data::GameConstants::load_from_dir(*dPath, &err);
        print_errors(err);
    }
    // The vehicle mover's scripts (0x6A5150 reads Graphics\VehicleScript.vs at start).
    vehicle_scripts = data::VehicleScriptTable::load(vfs.root());
    if (!vehicle_scripts)
        std::fprintf(stderr, "[app] VehicleScript.vs missing - car scripts end at once\n");
    if (game_constants)
        std::printf("[app] Constants.txt: %zu values\n", game_constants->size());
    else
        std::fprintf(stderr, "[app] Constants.txt missing - stock values\n");
    // LastWeekReport.txt, 13 lines (0x437A50 reads 13 tokens
    // with 0x406483 and strdups them into +0x3F4..; city setup 0x654C50,
    // "Data\\LastWeekReport.txt" @0x654DD1).
    if (auto dec = table_text(vfs, 0x7B9D78, "Data\\LastWeekReport.txt")) {
        // 0x437A50: 13 string tokens (0x701B70: whitespace and '#' comments
        // between tokens, a TAB / CR / LF ends one, spaces kept); a failed read stores "".
        data::TokenFile tf(*dec);
        for (int k = 0; k < 13; ++k) {
            std::string tok;
            (void)tf.read_string(tok);
            last_week_report.push_back(std::move(tok));
        }
    }
    // Business Suspicion.txt: 150 legal kinds x 15 illegal types cover matrix
    // (city ctor load @0x651936) — premises suspicion = cover x crime weight.
    if (auto dec = table_text(vfs, 0x7B9CBC, "Data\\Business Suspicion.txt"))
        suspicion_table = data::IntTable::parse(*dec, 15);
    if (suspicion_table)
        std::printf("[app] Business Suspicion: %zux%zu\n",
                    suspicion_table->rows(), suspicion_table->cols());
    else
        std::fprintf(stderr,
                     "[app] Business Suspicion.txt missing - x4 default\n");
    // generation/combat tables (§9): Cart.xtx melee
    // reactions (loader 0x464A80), Character Generation.xtx archetype
    // rolls (0x4F27D0), Hoods.xtx predefined named hoods (0x650EE0).
    // Retail's names, 0x654C50 @0x654F54 "Data\\CART.txt", 0x650EE0
    // @0x652AAB "data\\Character Generation.txt" / @0x652A0E "data\\Hoods.txt".
    if (auto t = table_text(vfs, 0x7B9D90, "Data\\CART.txt")) cart_table = data::CartTable::parse(*t);
    if (auto t = table_text(vfs, 0x7B9D58, "data\\Character Generation.txt"))
        chargen_table = data::CharGenTable::parse(*t);
    if (auto t = table_text(vfs, 0x7B9D48, "data\\Hoods.txt")) hoods_table = data::HoodsTable::parse(*t);
    if (cart_table && chargen_table && hoods_table)
        std::printf("[app] gen tables: Cart %zu types, CharGen %zu "
                    "archetypes (w=%d), Hoods %zu\n",
                    cart_table->size(), chargen_table->size(),
                    chargen_table->total_weight(), hoods_table->size());
    else
        std::fprintf(stderr,
                     "[app] Cart/CharGen/Hoods.xtx missing - generation "
                     "fallbacks active\n");
    // Names.dat pools (loader 0x58DB50; the one Huffman+RLE Data file):
    // civilian owner names for the ownership display.
    if (auto b = binary_bytes(vfs, 0x79D8F0, "Data\\Names\\Names.dat"))
        names_dat = data::NamesDat::from_file_bytes(*b);
    if (names_dat)
        std::printf("[app] Names.dat: %zu groups, %zu nicknames\n",
                    names_dat->groups().size(), names_dat->nicknames().size());
    else
        std::fprintf(stderr, "[app] Names.dat missing - fallback name pool\n");
    // The original's game never opens the first two, and the third only for its Hall of Fame. A missing
    // one leaves its Easter Egg out.
    const auto old_text = [&vfs](const char* name) { return data::read_data_file(vfs.root(), name).text; };
    unused.team_names = data::parse_team_names(old_text("Data\\Names\\Team Names.txt"));
    unused.failed_orders = data::parse_failed_orders(old_text("Data\\OrderFailed.txt"));
    if (const auto rows = hof_defaults_from_hst(old_text("Data\\DefaultHST.txt")))
        for (const HofRecord& r : *rows)
            historical.push_back({r.first, r.nick, r.last, (r.gender & 1) != 0, r.ethnic, r.face_bits & 0x7FFFu});

    // Actions.xtx: (animSet, action) -> animId remap driving the movement layer.
    // 0x650EE0 @0x65261D hands 0x48A6B0 "graphics\\actions.txt".
    if (auto t = table_text(vfs, 0x7B9D30, "graphics\\actions.txt"); t && !t->empty())
        actions = data::ActionsTable::parse(*t);
    if (!actions)
        std::fprintf(stderr, "[app] Actions.xtx missing - anim transitions default\n");

    // Original UI art: TextFont.spr is the default
    // panel/HUD text bank (byte-identical to Interface\640\Font.spr); the
    // LARGER Interface\800\Font.spr is the same face redrawn for 800/1024 —
    // installed as ui_font's hi-res twin so fractional page scales >~1.15x
    // render from the big master instead of upscaling 9px glyphs (the
    // "blocky menu text" report). TooltipFont.spr (13px LH) loads for the
    // small-overlay contexts the original used it in.
    if (auto p = vfs.resolve("Graphics/TextFont.spr")) {
        if (auto b = assets::SpriteBank::load(*p, *pal))
            ui_font = SprFont::from_bank(std::move(*b));
    }
    if (auto p = vfs.resolve("Graphics/Interface/800/Font.spr")) {
        if (auto b = assets::SpriteBank::load(*p, *pal))
            menu_font = SprFont::from_bank(std::move(*b));
    }
    // R12: the 800 set's degenerate 'V'/'v' letterforms (parallel stems,
    // 2-row taper) misread as 'U'/'u' anywhere off 1:1 — repair the banner
    // font here; the twin copy below is repaired inside set_hires_twin.
    if (menu_font) menu_font->apply_letterform_repairs();
    if (ui_font && menu_font) {
        // The twin is a COPY into ui_font (menu_font keeps serving the
        // outcome banner at integer scales).
        if (auto p = vfs.resolve("Graphics/Interface/800/Font.spr")) {
            if (auto b = assets::SpriteBank::load(*p, *pal))
                if (auto tw = SprFont::from_bank(std::move(*b)))
                    ui_font->set_hires_twin(std::move(*tw));
        }
    }
    if (auto p = vfs.resolve("Graphics/TooltipFont.spr")) {
        if (auto b = assets::SpriteBank::load(*p, *pal))
            tip_font = SprFont::from_bank(std::move(*b));
    }
    // Help\Tooltips.{idx,dat} hover captions (3). Index format
    // (verified against the shipped asset): u16 count, u32 0x0000CDCD pad,
    // then count x {u16 offset, u16 length} into the packed .dat blob.
    // Consumers: the building-panel strip + triplet (reconciled to
    // the authored per-action rows — see draw_biz_tooltip) and the
    // verb-picker caption runs. Parse lives in assets/tooltips_dat (sweep:
    // bounded like the sibling loaders); a corrupt table refuses
    // and the fallback literals in the verb tables carry the captions.
    if (auto ip = vfs.resolve("Help/Tooltips.idx")) {
        if (auto dp = vfs.resolve("Help/Tooltips.dat")) {
            if (auto t = assets::load_tooltips(*ip, *dp))
                tooltips = std::move(*t);
        }
    }
    if (!tooltips.empty())
        std::printf("[app] Tooltips.dat: %zu captions\n", tooltips.size());
    // Help\Help.{idx,dat} — the HELP topic pages (0x589EA0/0x589F90;
    // '~' -> newline applied at load). Reader surface: --dump-help N prints
    // a topic (QA/tooling); the retail help WINDOW chrome (0x7368C0/
    // 0x738F00) stays a register-B surface.
    if (auto ip = vfs.resolve("Help/Help.idx")) {
        if (auto dp = vfs.resolve("Help/Help.dat")) {
            if (auto t = assets::load_help(*ip, *dp))
                help_topics = std::move(*t);
        }
    }
    if (!help_topics.empty())
        std::printf("[app] Help.dat: %zu topics\n", help_topics.size());
    if (auto p = vfs.resolve("Graphics/Menu/Main Menu.bmp"))
        menu_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Scenarios.bmp"))
        page_scen_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Load Game.bmp"))
        page_load_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Hall Of Fame1.bmp"))
        page_hof_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Hall Of Fame2.bmp"))
        page_hof2_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/New Game Menu.bmp"))
        page_new_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Change Details.bmp"))
        page_details_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Game Options.bmp"))
        page_options_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Short Game.bmp"))
        page_short_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/Advanced Options.bmp"))
        page_adv_bmp = assets::load_bmp8(*p);
    if (auto p = vfs.resolve("Graphics/Menu/multiplayer.bmp"))
        page_mp_bmp = assets::load_bmp8(*p);
    // Tutorials page 11 backdrop (builder 0x639D00).
    if (auto p = vfs.resolve("Graphics/Menu/Tutorial.bmp"))
        page_tut_bmp = assets::load_bmp8(*p);
    if (menu_bmp) {
        // All 13 page BMPs ship near-identical ramps; the Main Menu palette
        // decodes the shared button faces.
        const assets::Palette mpal = assets::Palette::from_entries(menu_bmp->palette);
        if (auto p = vfs.resolve("Graphics/Menu/Menu Buttons.spr"))
            menu_buttons = assets::SpriteBank::load(*p, mpal);
        if (auto p = vfs.resolve("Graphics/Menu/Flags.spr"))
            menu_flags = assets::SpriteBank::load(*p, mpal);
    }
    if (!ui_font)
        std::fprintf(stderr, "[app] TextFont.spr missing - pixel font fallback\n");

    // Sprites.spr: window chrome + the in-game cursor set (§2.2/§5.2 — arrow
    // fr 8, pocket-watch busy fr 25-36).
    if (auto p = vfs.resolve("Graphics/Sprites.spr"))
        ui_chrome = assets::SpriteBank::load(*p, *pal);

    // Portrait catalog (Heads.dat + Faces\*.spr).
    // The front end's Menu\Faces are drawn on the page BMP's colour table, all 13
    // pages' the same one (0x6352F0, 0x646AB0); the game's Interface\* on game.pal.
    {
        assets::Palette hp = *pal;
        if (page_details_bmp || menu_bmp) {
            const auto& src = page_details_bmp ? *page_details_bmp : *menu_bmp;
            hp = assets::Palette::from_entries(src.palette);
        }
        auto hd = vfs.resolve("Graphics/Menu/Heads.dat");
        auto fd = vfs.resolve("Graphics/Menu/Faces");
        // Fallback dir: head 60's lucky.spr ships only under Interface\640.
        auto fb = vfs.resolve("Graphics/Interface/640/Faces");
        if (hd && fd)
            heads_cat = assets::HeadsCatalog::load(
                *hd, *fd, hp, *pal,
                fb ? *fb : std::filesystem::path());
        // The book's portraits on the 800 rung compose from the 800 art
        // at its own 80-px cell (Interface\800\Faces; 72x74 vs 56x59 frames),
        // not the 640-size Menu faces blown up 1.25x.
        auto hd8 = vfs.resolve("Graphics/Interface/800/Heads.dat");
        auto fd8 = vfs.resolve("Graphics/Interface/800/Faces");
        if (hd8 && fd8)
            heads_cat_hi = assets::HeadsCatalog::load(
                *hd8, *fd8, *pal, *pal, std::filesystem::path());
        // The 640 rung's book art, Interface\640\Heads.dat + Faces on game.pal
        // (as the 800 twin above), not the front end's Menu faces.
        auto hd6 = vfs.resolve("Graphics/Interface/640/Heads.dat");
        if (hd6 && fb)
            heads_cat_640 = assets::HeadsCatalog::load(
                *hd6, *fb, *pal, *pal, std::filesystem::path());
        // 0x5FDF90 loads the twin manager
        // dword_7AFA04 from "%sHatless Heads.dat" under the same rung prefix
        // (this+4588 = Graphics\Interface\<640|800>\) and cell (64 / 80);
        // the paper's photo style 0x53F4E0 -> 0x53E090 runs on it alone. Same
        // on-disk layout as Heads.dat (only
        // the assemblies differ, the hat slot dropped). Each rides its rung
        // twin's Faces dirs and palettes; absent, the paper falls back to
        // the Heads.dat catalog.
        auto hl = vfs.resolve("Graphics/Interface/640/Hatless Heads.dat");
        if (hl && fd)
            hatless_cat = assets::HeadsCatalog::load(
                *hl, *fd, hp, *pal,
                fb ? *fb : std::filesystem::path());
        auto hl8 = vfs.resolve("Graphics/Interface/800/Hatless Heads.dat");
        if (hl8 && fd8)
            hatless_cat_hi = assets::HeadsCatalog::load(
                *hl8, *fd8, *pal, *pal, std::filesystem::path());
        if (heads_cat)
            std::printf("[app] Heads.dat: %zu heads, %zu categories\n",
                        heads_cat->heads().size(), heads_cat->categories().size());
        else
            std::fprintf(stderr, "[app] Heads.dat missing/unparsed - no portraits\n");
    }

    // Clock window banks (CLOCK.spr 50 fr +
    // ClockButtons.spr 10 fr, decoded against game.pal).
    if (auto p = vfs.resolve("Graphics/CLOCK.spr"))
        clock_bank = assets::SpriteBank::load(*p, *pal);
    if (auto p = vfs.resolve("Graphics/ClockButtons.spr"))
        clock_btns = assets::SpriteBank::load(*p, *pal);

    // T17 medium-map POI banks (art half): Dots.spr
    // faction rings for the book map's unit layer, Headquarters.spr HQ/POI
    // icons for the book map + the ≤0.5-zoom overview band (the world
    // minimap that also drew them went), and
    // MEDMAP_VEHICLES.spr (the spec's part c, adjudicated implementable —
    // the two retail mobile passes agree on the full frame table) for the
    // overview band's vehicle blips. Frame semantics in
    // present/views/poi_icons.h (probe: Dots 23 fr, Headquarters 39 fr,
    // MEDMAP_VEHICLES 120 fr).
    if (auto p = vfs.resolve("Graphics/Buttons.spr"))   // (0x4A5630)
        msgbox_buttons = assets::SpriteBank::load(*p, *pal);
    if (auto p = vfs.resolve("Graphics/Arrows.spr"))   // (0x6FE510)
        arrows_bank = assets::SpriteBank::load(*p, *pal);
    if (auto p = vfs.resolve("Graphics/Dots.spr"))
        dots_bank = assets::SpriteBank::load(*p, *pal);
    if (auto p = vfs.resolve("Graphics/Headquarters.spr"))
        hq_bank = assets::SpriteBank::load(*p, *pal);
    // The pictures of a custom game's fifth to eighth gang (poi_icons.h numbers them).
    if (dots_bank && dots_bank->size() == present::poi::kDotsFrames) present::add_gang_frames(*dots_bank, {0});
    if (hq_bank && hq_bank->size() == present::poi::kHqFrames) present::add_gang_frames(*hq_bank, {9, 13, 34, 17});
    if (auto p = vfs.resolve("Graphics/MEDMAP_VEHICLES.spr"))
        medmap_bank = assets::SpriteBank::load(*p, *pal);
    // The Rooftop view's tile banks: mediumroofs.tyl
    // = 89 pairs x (A, B) 20x20, no header (map[500]/[501]); medborders.tyl
    // = a 4-byte count (13) + 13 x 20x20 (map+0x784, fr 0-7 read).
    if (auto b = binary_bytes(vfs, 0x7BFFCC, "graphics\\Map Graphics\\mediumroofs.tyl"))
        roof_tiles = assets::TileBank::decode_fixed(*b, 20, 20, *pal);
    if (auto raw = vfs.read("Graphics/Map Graphics/medborders.tyl"))
        if (raw->size() > 4) {
            raw->erase(raw->begin(), raw->begin() + 4);
            med_borders = assets::TileBank::decode_fixed(*raw, 20, 20, *pal);
        }
    // 102: the City Plan's banks: maptiles.tyl /
    // EcoOverlay.tyl = 80 x 32x32, no header (EcoOverlay read from offset 0,
    // @005C24FB; its all-zero pages 71-79 are the null pages the draw
    // skips); lowborders.tyl = a 4-byte count (8) + 8 x 32x32 (map+0x764).
    if (auto p = vfs.resolve("Graphics/Map Graphics/maptiles.tyl"))
        plan_tiles = assets::TileBank::load_fixed(*p, 32, 32, *pal);
    if (auto p = vfs.resolve("Graphics/Map Graphics/EcoOverlay.tyl"))
        eco_tiles = assets::TileBank::load_fixed(*p, 32, 32, *pal);
    if (auto raw = vfs.read("Graphics/Map Graphics/lowborders.tyl"))
        if (raw->size() > 4) {
            raw->erase(raw->begin(), raw->begin() + 4);
            low_borders = assets::TileBank::decode_fixed(*raw, 32, 32, *pal);
        }
    if (!dots_bank || !hq_bank)
        std::fprintf(stderr,
                     "[app] Dots.spr/Headquarters.spr missing - book-map "
                     "POI art falls back to flat dots\n");

    // Business popup furniture (BuildingWindow.spr: 26x25 buttons, photo
    // placeholder fr 9, stars fr 10/11).
    if (auto p = vfs.resolve("Graphics/BuildingWindow.spr"))
        bizwin_bank = assets::SpriteBank::load(*p, *pal);
    // WindowIcons.spr: the icon-strip art. The
    // business popup uses strip style 7 = fr 6 (four 24px action slots) +
    // fr 8 filler tile + per-slot overlays fr 64-67 (latched) / 68-71
    // (disabled plates).
    if (auto p = vfs.resolve("Graphics/WindowIcons.spr"))
        winicons_bank = assets::SpriteBank::load(*p, *pal);
    // Its filter buttons for a custom game's fifth to eighth gang (poi_icons.h, gang_filter).
    if (winicons_bank && winicons_bank->size() == present::poi::kWindowIcons && (*winicons_bank)[81].w >= 240) {
        // The strip has the gangs' circles in one row: cut the red and the blue one out as pictures of their own.
        const auto cut = [&](int x) {
            const assets::Sprite& strip = (*winicons_bank)[81];
            assets::Sprite s;
            s.w = 24;
            s.h = strip.h;
            for (int y = 0; y < s.h; ++y)
                for (int i = 0; i < s.w; ++i)
                    s.pixels.push_back(strip.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(strip.w) + static_cast<std::size_t>(x + i)]);
            return s;
        };
        const assets::Sprite red = cut(96), blue = cut(144);
        for (int row = kGangs; row < kMaxGangs; ++row) {
            assets::Sprite s = red;
            s.pixels = present::in_gang_colour(red.pixels, blue.pixels, row);
            winicons_bank->append(std::move(s));
        }
        present::add_gang_frames(*winicons_bank, {82});   // the crossed-out ones
    }
    // 106: Graphics\TagButtons.spr (0x68DD00, string @007BAB64).
    if (auto p = vfs.resolve("Graphics/TagButtons.spr"))
        tag_buttons = assets::SpriteBank::load(*p, *pal);
    // The message reader's button bar (factory
    // case 21 layout 0x69AB90 loads Graphics\MessageButtons.spr: fr0 eye +
    // bin plate, fr1 nav plate, fr2-7 pressed, fr8-13 disabled).
    if (auto p = vfs.resolve("Graphics/MessageButtons.spr"))
        msg_buttons = assets::SpriteBank::load(*p, *pal);

    // Management clipboard piece banks (640 set,
    // decoded against game.pal — the in-game display palette).
    auto load_ibank = [&](const char* name) -> std::optional<assets::SpriteBank> {
        if (auto p = vfs.resolve(std::string("Graphics/Interface/640/") + name))
            return assets::SpriteBank::load(*p, *pal);
        return std::nullopt;
    };
    // The 800 art set — the presentation ladder's hi rung ([MSS]
    // §1.1/§1.4: retail >= 800x600 loads Interface\800; 1024 adds the
    // desk surround). Same record/frame model; the few re-authored frame
    // indices (badge fr66->67 etc.) are handled at their draw sites.
    auto load_ibank8 = [&](const char* name) -> std::optional<assets::SpriteBank> {
        if (auto p = vfs.resolve(std::string("Graphics/Interface/800/") + name))
            return assets::SpriteBank::load(*p, *pal);
        return std::nullopt;
    };
    mg_ll = load_ibank("LieutenantsLeftScreen.spr");
    mg_ll1 = load_ibank("LieutenantsLeftScreen1.spr");
    mg_lr = load_ibank("LieutenantsRightScreen.spr");
    mg_lr1 = load_ibank("LieutenantsRightScreen1.spr");
    mg_lwr1 = load_ibank("LawyerRightScreen1.spr");
    // ClipboardScreen1.spr — the ledger page-marker art (fr 6/7,
    // the 5.34 17-px row markers at (276,290+17i)).
    mg_cb1 = load_ibank("ClipboardScreen1.spr");
    mg_lwl = load_ibank("LawyerLeftScreen.spr");
    mg_lwl1 = load_ibank("LawyerLeftScreen1.spr");
    mg_lwr = load_ibank("LawyerRightScreen.spr");
    mg_map = load_ibank("MapScreen.spr");
    mg_spres = load_ibank("sp_resources.spr");
    // SP_RESOURCES1 = the Resources plates + count digits (SP_Res1).
    mg_spres1 = load_ibank("SP_RESOURCES1.spr");
    // The job card's two plates.
    mg_os = load_ibank("OrderScreen.spr");   // The job card furniture
    mg_os1 = load_ibank("OrderScreen1.spr");
    // Orders-block strips: ClipboardB carries the
    // category tray (fr0 base + fr1..8 active tabs) and the 17 per-category
    // item runs; ClipboardC one 6-item run. Icon->kind assignment stays
    // provisional pending the live hover pass (§9 Q2).
    mg_cb = load_ibank("ClipboardB.spr");
    mg_cc = load_ibank("ClipboardC.spr");
    // Graphs-page banks: GraphScreen carries the 11 authored 32x32
    // button triples {normal, lit red-ring, cover} of the retail control
    // row (0x7A9DA8); GraphScreen1 fr0 is the 555x422 full-spread plate
    // (framed parchment canvas + scroll header + the four gang legend
    // plaques) — the row-3 "never loaded" fix.
    mg_gs = load_ibank("GraphScreen.spr");
    mg_gs1 = load_ibank("GraphScreen1.spr");
    mg_al = load_ibank("AccountantLeftScreen.spr");
    mg_ar = load_ibank("AccountantRightScreen.spr");
    mg_dp = load_ibank("DiplomacyScreen.spr");
    mg_dp1 = load_ibank("DiplomacyScreen1.spr");
    mg_al1 = load_ibank("AccountantLeftScreen1.spr");
    mgmt_ok = mg_ll && mg_ll1 && mg_lr && mg_lr1 && mg_lwr1;
    if (!mgmt_ok)
        std::fprintf(stderr, "[app] Interface/640 banks missing - clipboard off\n");
    // The hi-rung twins (mh_*). Absent files leave nullopt — the twin
    // resolver falls back to the 640 bank (never a hole).
    mh_ll = load_ibank8("LieutenantsLeftScreen.spr");
    mh_ll1 = load_ibank8("LieutenantsLeftScreen1.spr");
    mh_lr = load_ibank8("LieutenantsRightScreen.spr");
    mh_lr1 = load_ibank8("LieutenantsRightScreen1.spr");
    mh_lwr1 = load_ibank8("LawyerRightScreen1.spr");
    mh_cb1 = load_ibank8("ClipboardScreen1.spr");
    mh_lwl = load_ibank8("LawyerLeftScreen.spr");
    mh_lwl1 = load_ibank8("LawyerLeftScreen1.spr");
    mh_lwr = load_ibank8("LawyerRightScreen.spr");
    mh_map = load_ibank8("MapScreen.spr");
    mh_spres = load_ibank8("sp_resources.spr");
    mh_spres1 = load_ibank8("SP_RESOURCES1.spr");
    mh_cb = load_ibank8("ClipboardB.spr");
    mh_os = load_ibank8("OrderScreen.spr");
    mh_os1 = load_ibank8("OrderScreen1.spr");
    mh_cc = load_ibank8("ClipboardC.spr");
    mh_gs = load_ibank8("GraphScreen.spr");
    mh_gs1 = load_ibank8("GraphScreen1.spr");
    mh_al = load_ibank8("AccountantLeftScreen.spr");
    mh_ar = load_ibank8("AccountantRightScreen.spr");
    mh_dp = load_ibank8("DiplomacyScreen.spr");
    mh_dp1 = load_ibank8("DiplomacyScreen1.spr");
    mh_al1 = load_ibank8("AccountantLeftScreen1.spr");
    // The 1024 desk surround (newspaper1024.bmp: the authored desk with
    // the red book cover — [MSS] §1.1's 1024 composition; PAGEBOTTOM.spr
    // fr0 = the strip that patches the book's bottom edge with the
    // watch/strap band).
    if (auto p = vfs.resolve("Graphics/Interface/800/newspaper1024.bmp"))
        desk1024_bmp = assets::load_bmp8(*p);
    mh_pagebottom = load_ibank8("PAGEBOTTOM.spr");
    // The Loading / Prison backdrops (0x62F890). A missing file leaves
    // the slot empty: black (0x62C960 fills with no surface).
    {
        static const char* const kBackdrop[6] = {
            "Graphics/Loading640.bmp", "Graphics/Loading800.bmp",
            "Graphics/Loading1024.bmp", "Graphics/Prison640.bmp",
            "Graphics/Prison800.bmp", "Graphics/Prison1024.bmp"};
        for (std::size_t i = 0; i < 6; ++i)
            if (auto p = vfs.resolve(kBackdrop[i]))
                backdrop_bmp[i] = assets::load_bmp8(*p);
    }
    hi_ok = mh_ll && mh_ll1 && mh_lr && mh_lr1 && mh_lwr1;
    if (!hi_ok)
        std::fprintf(stderr,
                     "[app] Interface/800 banks missing - 640 art at every "
                     "size\n");

    // Newspaper page assets: full-page BMP +
    // NewsScreen piece banks + the three SP fonts (50/40/29 px).
    if (auto p = vfs.resolve("Graphics/Interface/640/NEWSPAPER.bmp"))
        news_bmp = assets::load_bmp8(*p);
    news_bank = load_ibank("NewsScreen.spr");
    news1_bank = load_ibank("NewsScreen1.spr");
    sav_bank = load_ibank("SaveAndLoad.spr");
    sav1_bank = load_ibank("SaveAndLoad1.spr");
    // Hi twins for the news/save spreads (the 800 newspaper.bmp is
    // the same layout re-authored at 800x600).
    if (auto p = vfs.resolve("Graphics/Interface/800/newspaper.bmp"))
        news8_bmp = assets::load_bmp8(*p);
    mh_news = load_ibank8("NewsScreen.spr");
    mh_news1 = load_ibank8("NewsScreen1.spr");
    mh_sav = load_ibank8("SaveAndLoad.spr");
    mh_sav1 = load_ibank8("SaveAndLoad1.spr");
    if (auto b = load_ibank("SP_HEADLINE_FONT.spr"))
        sp_headline = SprFont::from_bank(std::move(*b));
    if (auto b = load_ibank("SP_TITLE_FONT.spr"))
        sp_title = SprFont::from_bank(std::move(*b));
    if (auto b = load_ibank("SP_LEADER_FONT.spr"))
        sp_leader = SprFont::from_bank(std::move(*b));
    // (1): mgmt_load_newspaper_fonts 0x5FEDF0 zeroes each SP font's
    // inter-glyph spacing (sub_40297D(0) after every load) — the newsprint
    // glyphs set solid. Measured on the retail paper (sweep7_week1_paper_
    // front.png): the 31-char headline inks 531 px, the 1-px default
    // spacing measured it 564 and wrapped "TOWN!" off its 534-px block.
    for (auto* f : {&sp_headline, &sp_title, &sp_leader})
        if (*f) (*f)->set_spacing(0);

    // UI sounds (Sound.dat loader preloads Click/NotValid/
    // IncommingMessage as static .raw buffers).
    if (auto p = vfs.resolve("Sound/Click.raw"))
        snd_click = platform::load_raw_sound(*p);
    if (auto p = vfs.resolve("Sound/NotValid.raw"))
        snd_invalid = platform::load_raw_sound(*p);
    if (auto p = vfs.resolve("Sound/IncommingMessage.raw"))
        snd_message = platform::load_raw_sound(*p);

    // ---- authentic sound events ----
    // The packed Sound.dat archive (played by def INDEX through the authentic
    // event->clip tables in game/sound_events) + the Log.dat pan curve.
    if (auto p = vfs.resolve("Sound/Sound.dat"))
        sound_dat = assets::SoundDat::load(*p);
    if (sound_dat)
        std::printf("[app] Sound.dat: %zu clips @ %d Hz\n", sound_dat->size(),
                    sound_dat->sample_rate());

    // Anim shapes for the movement core (frame counts + stride bytes per facing).
    if (people) anim_shapes = shapes_of(*people);

    // Business names for the info panel (the weekly economy itself runs on the
    // scenario's own section-1 state inside the World).
    // "Data\\economics.txt" through 0x701470's rule (0x450F80 @0x45105F).
    if (auto t = table_text(vfs, 0x7BE1DC, "Data\\economics.txt")) econ = data::EconomicsTable::parse(*t);
    // The type-2 cell's grammar columns (0x526A40; 0x5331D9 names).
    if (auto t = table_text(vfs, 0x79D15C, "Data\\illegal economics.txt")) illegal_econ = data::IllegalEconomicsTable::parse(*t);
    return true;
}

std::string AppAssets::first_missing_sim_table() const {
    // Retail order: 0x650EE0 @0x651936 Business Suspicion, @0x6523AC crime,
    // @0x65261D actions, @0x65285F Hit / Damage (0x5A8200), @0x652A0E Hoods,
    // @0x652AAB Character Generation; 0x654C50 @0x654F54 CART; 0x72AEF3 Constants.
    if (!suspicion_table) return "Data\\Business Suspicion.txt";
    if (!crime_table) return "Data\\crime.txt";
    if (!actions) return "graphics\\actions.txt";
    if (!combat) return "Data\\Hit Table.txt";
    if (!hoods_table) return "data\\Hoods.txt";
    if (!chargen_table) return "data\\Character Generation.txt";
    if (!cart_table) return "Data\\CART.txt";
    if (!game_constants) return "Data\\Constants.txt";
    // The binaries the sim reads: the name pools, the portrait catalog, the
    // PeopleSprites pools + anim shapes, the vehicle aux part table.
    if (!names_dat) return "Data\\Names\\Names.dat";
    // And its Faces folder. A damaged file can read as a list without a single face.
    if (!heads_cat || heads_cat->heads().empty()) return "Graphics\\Menu\\Heads.dat";
    if (!people) return people_file.name;
    if (!furniture) return "graphics\\VehicleAndStreetFurnitureSprites.dat";
    return {};
}

}  // namespace goc::game
