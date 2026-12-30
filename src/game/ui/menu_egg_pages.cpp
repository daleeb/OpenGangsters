// The tab Easter Eggs of New Custom Game. Not in the original; its pages are drawn on the original's own
// paper (the notebook leaf and the clipped photograph of the gang book), with the original's portraits and fonts.
// What there is to find, and when it is found, is in game/easter_eggs.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/app_assets.h"
#include "game/easter_eggs.h"
#include "game/settings.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/hud_style.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/tip_surface.h"
#include "platform/sdl/sdl_platform.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;

namespace {

constexpr int kPageY = 46, kPageW = 92, kPageStep = 94;            // the five pages' buttons
constexpr int kLeftX = 158, kLeftW = 160, kTitleY = 73, kTilesY = 90;
constexpr std::array<int, 3> kRecruits{1, 3, 5};
constexpr std::array<int, 3> kRequired{1, 5, 15};
constexpr int kUseY = 348, kCountY = 373;
constexpr int kPaperX = 338, kPaperY = 71, kPaperW = 275, kPaperH = 314;
constexpr int kPhotoX = kPaperX + 28, kPhotoY = kPaperY + 12;      // the frame; the picture is 3, 3 inside
constexpr int kTextX = kPaperX + 28, kTextW = kPaperW - 44;
constexpr Rgba kInk{46, 38, 30, 255}, kPale{116, 102, 84, 255}, kRed{150, 32, 24, 255}, kLeaf{214, 206, 184, 255};
constexpr int kLine = 13;

constexpr std::array<const char*, 5> kPageNames{"Leaders", "Historical", "Hoods", "Old Files", "Secrets"};
constexpr std::array<const char*, 5> kPageTitles{"Secret Gang Leaders", "Historical Gang Leaders", "Legendary Hoods",
                                                 "Forgotten Features", "Secrets & Cheats"};
constexpr std::array<Secret, 4> kLeaders{Secret::Lucky, Secret::Diamonds, Secret::Joker, Secret::Bones};
constexpr std::array<const char*, 10> kSkills{   // the order of Hoods.xtx
    "Organisation", "Business", "Firearms", "Fists", "Knives", "Arson", "Explosives", "Intimidation", "Driving", "Stealth"};

struct TileGrid {
    int n, columns, side, step_x, step_y;
};
constexpr TileGrid kLeaderTiles{4, 2, 64, 82, 88}, kHistoryTiles{11, 3, 48, 56, 60}, kHoodTiles{40, 5, 30, 32, 31};

// Somebody nobody has met: a man in a hat against the light. He is drawn here, and he is the same for all.
const assets::Sprite& shadow_picture() {
    static const assets::Sprite shadow = [] {
        assets::Sprite s;
        s.w = s.h = 64;
        const auto in_oval = [](int x, int y, int cx, int cy, int rx, int ry) {
            const int dx = (x - cx) * ry, dy = (y - cy) * rx;
            return dx * dx + dy * dy <= rx * rx * ry * ry;
        };
        for (int y = 0; y < s.h; ++y)
            for (int x = 0; x < s.w; ++x) {
                const bool crown = y >= 7 && y <= 20 && in_oval(x, y, 32, 18, 12, 13);
                const bool man = crown || in_oval(x, y, 32, 21, 20, 3) || in_oval(x, y, 32, 28, 10, 13) ||
                                 (y > 36 && y < 48 && x > 26 && x < 38) || in_oval(x, y, 32, 67, 30, 23);
                const int light = std::max(0, 96 - ((x - 32) * (x - 32) + (y - 26) * (y - 26)) / 16);
                const auto c = static_cast<std::uint8_t>(man ? 6 : 34 + light);
                s.pixels.push_back({c, c, static_cast<std::uint8_t>(man ? 8 : c + 4), 255});
            }
        return s;
    }();
    return shadow;
}

}  // namespace

core::CharacterId MenuScreen::egg_character(int tile) const {
    switch (egg_page_) {
        case EggPage::Leaders: return secret_leader(kLeaders[static_cast<std::size_t>(tile) % kLeaders.size()]);
        case EggPage::Historical: return static_cast<core::CharacterId>(core::kFirstHistorical + tile);
        case EggPage::Hoods: return core::template_id(static_cast<std::size_t>(tile));
        default: return 0;
    }
}

bool MenuScreen::egg_known(core::CharacterId who) const {
    return egg_page_ == EggPage::Hoods ? eggs_.met(who - 1u) : eggs_.may_lead(who);
}

// The portrait the game itself makes of him: of a hood in his work clothes, of a leader in a suit.
const assets::Sprite& MenuScreen::character_picture(core::CharacterId who, bool leads) {
    const AppAssets& as = app_.assets;
    const bool fixed = leads && !core::is_historical(who) && as.heads_cat_640 && fixes_on();
    assets::Sprite& s = character_pictures_[who + (leads ? 256 : 0) + (fixed ? 512 : 0)];
    // Menu\Faces holds the bosses' clothes in the pages' colours, no work clothes (B144).
    const auto& cat = leads || core::is_historical(who) || !as.heads_cat_640 ? as.heads_cat : as.heads_cat_640;
    if (s.w == 0 && cat)
        if (const auto c = character(as, who, leads)) {
            assets::Appearance a = book::person_appearance(*cat, c->person, 0, nullptr);
            a.seed = 1 + a.head;
            if (leads) {   // leader_portrait's: a boss, id 0
                a.outfit_class = 3;
                a.seed = 0;
            }
            if (core::is_historical(who)) {   // the very picture of the Hall of Fame: its suit, its seed
                a.outfit_class = 3;
                a.seed = book::hall_of_fame_seed(static_cast<std::size_t>(who - core::kFirstHistorical));
            }
            const bool game_hair = fixed && book::other_hair_in_menu(a.head);   // As leader_portrait
            const auto& portrait = game_hair ? as.heads_cat_640 : cat;
            if (portrait && a.head < portrait->heads().size()) s = portrait->compose(a, 64);
        }
    return s.w > 0 ? s : shadow_picture();
}

std::string MenuScreen::character_name(core::CharacterId who) const {
    const auto c = character(app_.assets, who, true);
    return c ? c->name.full() : "???";
}

void MenuScreen::read_eggs() {
    eggs_ = Discoveries::read(app_.settings);
    setup_.elite_limit = 0;
    for (std::size_t i = 0; i < kRecruits.size(); ++i)
        if (eggs_.hoods_met() >= kRequired[i]) setup_.elite_limit = kRecruits[i];
    if (setup_.match || setup_.rules.elite_hoods > setup_.elite_limit) setup_.rules.elite_hoods = 0;
    setup_.names_file = std::ranges::any_of(app_.assets.unused.team_names, [](const std::string& s) { return !s.empty(); });
    setup_.excuses_file = !app_.assets.unused.failed_orders.empty();
    setup_.keep_found([this](core::CharacterId who) { return eggs_.may_lead(who) && character(app_.assets, who, true); },
                      [this](core::CharacterId who) { return eggs_.may_join(who) && character(app_.assets, who, false); },
                      eggs_.has(Secret::Historical) && !app_.assets.historical.empty());
}

void MenuScreen::layout_eggs() {
    for (int i = 0; i < static_cast<int>(kPageNames.size()); ++i)
        mp_add(kIdEggPage0 + i, kLeftX - 4 + kPageStep * i, kPageY, kPageW, 20, kPageNames[static_cast<std::size_t>(i)], true)
            .selected = i == static_cast<int>(egg_page_);
    const TileGrid* grid = egg_page_ == EggPage::Leaders      ? &kLeaderTiles
                           : egg_page_ == EggPage::Historical ? &kHistoryTiles
                           : egg_page_ == EggPage::Hoods      ? &kHoodTiles
                                                              : nullptr;
    if (grid) {
        egg_picked_ = std::clamp(egg_picked_, 0, grid->n - 1);
        for (int i = 0; i < grid->n; ++i) {
            const core::CharacterId who = egg_character(i);
            MenuWidget& wd = mp_add(kIdEggTile0 + i, kLeftX + grid->step_x * (i % grid->columns),
                                    kTilesY + grid->step_y * (i / grid->columns), grid->side, grid->side, {}, true);
            wd.picture = egg_known(who) ? &character_picture(who, egg_page_ != EggPage::Hoods) : &shadow_picture();
            wd.selected = i == egg_picked_;
        }
        const core::CharacterId who = egg_character(egg_picked_);
        if (egg_page_ != EggPage::Hoods) {
            mp_add(kIdEggUse, kLeftX, kUseY, kLeftW, 22, setup_.leader == who ? "Use My Own Leader" : "Lead My Gang",
                   eggs_.may_lead(who) && character(app_.assets, who, true));
        } else if (eggs_.has(Secret::Crew)) {
            const bool in = setup_.in_crew(who);
            mp_add(kIdEggUse, kLeftX, kUseY, kLeftW, 22, in ? "Leave Out" : "Start in My Gang",
                   in || (who != setup_.leader && setup_.crew.back() == 0));
        }
    }
    if (egg_page_ == EggPage::Secrets) {
        egg_picked_ = std::clamp(egg_picked_, 0, static_cast<int>(kSecrets) - 1);
        for (int i = 0; i < static_cast<int>(kSecrets); ++i) {
            const auto s = static_cast<Secret>(i);
            MenuWidget& wd = mp_add(kIdEggTile0 + i, kLeftX - 4, kTilesY + 22 * i, kLeftW + 8, 20, {}, true);
            wd.text_row = true;
            wd.cells = {{kLeftX, secret_text(s).title}, {kLeftX + 122, eggs_.has(s) ? "Found" : "???"}};
            wd.selected = i == egg_picked_;
        }
        for (std::size_t i = 0; i < kRecruits.size(); ++i) {
            const bool open = !setup_.match && kRecruits[i] <= setup_.elite_limit;
            const int n = open ? kRecruits[i] : kRequired[i];
            const std::string label = (open ? "+" : "Meet ") + std::to_string(n) + (n == 1 ? " hood" : " hoods");
            mp_add(kIdEliteHoods + static_cast<int>(i), kLeftX, 264 + 27 * static_cast<int>(i), kLeftW, 22,
                   label, open).selected = open && setup_.rules.elite_hoods == n;
        }
        mp_add(kIdEggReset, kLeftX, kUseY, kLeftW, 22, egg_reset_asked_ ? "Sure?" : "Forget Everything", eggs_.all() != 0);
    }
}

void MenuScreen::draw_eggs(present::Framebuffer& fb) {
    if (!app_.assets.ui_font) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const auto text = [&](int x, int y, const std::string& t, Rgba c) { font.draw(fb, ps.X(x), ps.Y(y), t, c, ps.s); };
    const auto wrapped = [&](int x, int y, int w, int most, const std::string& t, Rgba c) {   // the line below it
        const auto lines = wrap_static_lines([&](const std::string& l) { return font.text_width(l, ps.s); }, t, ps.W(w));
        for (std::size_t i = 0; i < lines.size() && static_cast<int>(i) < most; ++i, y += kLine) text(x, y, lines[i], c);
        return y;
    };
    if (egg_page_ == EggPage::Files) {
        int y = setup_rows_top() + 26 * static_cast<int>(setup_rows_.size()) + 14;
        text(kLeftX, kTitleY, kPageTitles[3], kGold);
        y = wrapped(kLeftX, y, 440, 5,
                    "Restored from the original's files: the names of teams are in Data\\Names\\Team Names.xtx and the "
                    "excuses in Data\\OrderFailed.xtx. Both came with the game in 1998, and the game never opens them.",
                    kWhite) + 10;
        wrapped(kLeftX, y, 440, 5,
                eggs_.has(Secret::Historical)
                    ? "New in OpenGangsters: the rivals' new names and faces are those of the original's Hall of Fame. "
                      "How they play does not change."
                    : "New in OpenGangsters: the third one is locked until you find the historical gang leaders.",
                kGrey);
        return;
    }
    text(kLeftX, kTitleY, kPageTitles[static_cast<std::size_t>(egg_page_)], kGold);
    if (egg_page_ == EggPage::Secrets) text(kLeftX, 246, "5-star recruits", kGold);
    text(kLeftX, kCountY,
         egg_page_ == EggPage::Hoods
             ? std::to_string(eggs_.hoods_met()) + " of " + std::to_string(core::kTemplates) + " discovered"
             : "Discoveries: " + std::to_string(eggs_.all()) + " of " + std::to_string(kDiscoveries),
         kWhite);
    if (egg_page_ == EggPage::Leaders)
        for (int i = 0; i < kLeaderTiles.n; ++i) {
            const core::CharacterId who = egg_character(i);
            const auto c = egg_known(who) ? character(app_.assets, who, true) : std::nullopt;
            font.draw_centred(fb, ps.X(kLeftX + kLeaderTiles.step_x * (i % 2) + 32),
                              ps.Y(kTilesY + kLeaderTiles.step_y * (i / 2) + 67), c ? c->name.nick : "???",
                              c && setup_.leader == who ? kGold : kWhite, ps.s);
        }

    // The leaf, cut to the panel, and the photograph in its frame.
    const auto& art = app_.assets.mg_lr1;
    if (egg_paper_.w == 0 && art && art->size() > 0 && (*art)[0].w > 0) {
        egg_paper_ = (*art)[0];
        egg_paper_.h = std::min(egg_paper_.h, kPaperH);
        egg_paper_.pixels.resize(static_cast<std::size_t>(egg_paper_.w) * static_cast<std::size_t>(egg_paper_.h));
    }
    if (egg_paper_.w > 0)
        draw_sprite_scaled(fb, egg_paper_, ps.X(kPaperX), ps.Y(kPaperY), ps.W(egg_paper_.w), ps.W(egg_paper_.h));
    else
        fill_rect(fb, ps.X(kPaperX), ps.Y(kPaperY), ps.W(kPaperW), ps.W(kPaperH), kLeaf);

    const bool secrets = egg_page_ == EggPage::Secrets;
    const core::CharacterId who = secrets ? secret_leader(static_cast<Secret>(egg_picked_)) : egg_character(egg_picked_);
    const std::optional<Secret> secret = secrets ? static_cast<Secret>(egg_picked_)
                                         : egg_page_ == EggPage::Hoods ? std::nullopt : secret_of(who);
    const bool known = secrets ? eggs_.has(*secret) : egg_known(who);
    const auto person = known && who != 0 ? character(app_.assets, who, egg_page_ != EggPage::Hoods) : std::nullopt;

    int y = kPaperY + 16;
    if (!secrets) {
        const assets::Sprite& face = person ? character_picture(who, egg_page_ != EggPage::Hoods) : shadow_picture();
        draw_sprite_scaled(fb, face, ps.X(kPhotoX + 3), ps.Y(kPhotoY + 6), ps.W(64), ps.W(64));
        if (art && art->size() > 1) draw_sprite_scaled(fb, (*art)[1], ps.X(kPhotoX), ps.Y(kPhotoY), ps.W((*art)[1].w), ps.W((*art)[1].h));
        const int x = kPhotoX + 88;
        text(x, y, person ? person->name.first : "???", kInk);
        text(x, y + kLine, person ? "\"" + person->name.nick + "\"" : "???", person ? kRed : kInk);
        text(x, y + 2 * kLine, person ? person->name.last : "???", kInk);
        if (egg_page_ == EggPage::Hoods) text(x, y + 4 * kLine, "File no. " + std::to_string(who), kPale);
        else if (setup_.leader == who) text(x, y + 4 * kLine, "Leads your gang", kRed);
        if (egg_page_ == EggPage::Hoods && setup_.in_crew(who)) text(x, y + 5 * kLine, "Starts in your gang", kRed);
        y = kPhotoY + 88;
    }
    if (secret) {
        const SecretText& t = secret_text(*secret);
        if (secrets) {
            text(kTextX, y, t.title, kRed);
            y += kLine + 8;
        }
        if (!known) {
            y = wrapped(kTextX, y, kTextW, 4, std::string("\"") + t.hint + "\"", kInk) + 8;
            y = wrapped(kTextX, y, kTextW, 3, t.how, kInk);
            if (*secret == Secret::Bones)
                y = wrapped(kTextX, y, kTextW, 1, "So far: " + std::to_string(eggs_.fires) + ".", kInk);
        } else if (secrets) {
            y = wrapped(kTextX, y, kTextW, 3, t.how, kPale);
        }
        if (secrets && !known) wrapped(kTextX, y + 8, kTextW, 2, std::string("Unlocks: ") + t.gives + ".", kPale);
    } else if (!known) {
        y = wrapped(kTextX, y, kTextW, 6,
                    "Nothing is known about this one yet. The file opens when he or she joins your gang: look at the hoods "
                    "for hire, in any game but the tutorials.", kInk);
    }
    if (person && person->record && !secrets) {
        const data::HoodRecord& r = *person->record;
        text(kTextX, y, "Intelligence", kPale);
        text(kTextX + 84, y, std::to_string(r.intelligence), kInk);
        y += kLine;
        for (std::size_t i = 0; i < kSkills.size(); ++i) {
            const int x = kTextX + 116 * static_cast<int>(i % 2), row = y + kLine * static_cast<int>(i / 2);
            text(x, row, kSkills[i], kPale);
            text(x + 84, row, std::to_string(r.skills[i]), kInk);
        }
        y += 5 * kLine + 7;
    }
    if (known) {
        const char* story = secrets ? secret_story(*secret) : character_story(who);
        if (story[0] != 0) y = wrapped(kTextX, y + (secrets ? 8 : 0), kTextW, secrets ? 16 : 9, story, kInk);
        if (egg_page_ == EggPage::Historical)
            wrapped(kTextX, y + 8, kTextW, 5,
                    "The original's file gives a name, a face and a place in the Hall of Fame, and no skills. As your "
                    "leader he has the skills your own would have.", kPale);
    }
}

// The help has two lines at 640x480.
const char* MenuScreen::eggs_help(EggPage page, bool may_lead, bool reset_asked) {
    if (reset_asked)
        return "Forget all discoveries? What your Hall of Fame proves comes back at the end of the next week you play.";
    switch (page) {
        case EggPage::Hoods:
            return "The forty hoods the original's makers wrote by hand. The highest intelligence is 255, the highest "
                   "skill 63.";
        case EggPage::Leaders:
        case EggPage::Historical:
            if (may_lead)
                return "A leader's own skills do next to nothing: he gives the orders and stays at home. None of these "
                       "makes the game easier.";
            [[fallthrough]];
        default:
            return "The goals count in a single-player game with no mod, no money cheat, no starting crew and the "
                   "original's settings.";
    }
}

// The original's own hint, which its front end does not use: the whole name.
void MenuScreen::draw_egg_tip(present::Framebuffer& fb) {
    const AppAssets& as = app_.assets;
    const SprFont* font = as.tip_font ? &*as.tip_font : as.ui_font ? &*as.ui_font : nullptr;
    if (setup_tab_ != CustomSetup::kEggs || !font || !as.pal) return;
    for (const MenuWidget& w : items_)
        if (w.picture && w.id >= kIdEggTile0 && point_in_rect(setup_mouse_x_, setup_mouse_y_, w.rect.x, w.rect.y, w.rect.w, w.rect.h)) {
            const core::CharacterId who = egg_character(w.id - kIdEggTile0);
            const PageSpace ps = canvas_space(fb.w, fb.h);
            draw_tip_surface(fb, *font, *as.pal, static_cast<int>(setup_mouse_x_), static_cast<int>(setup_mouse_y_) + ps.W(20),
                             egg_known(who) ? character_name(who) : "???", ps.s);
            return;
        }
}

bool MenuScreen::activate_eggs(const MenuWidget& w) {
    const bool sure = egg_reset_asked_ && w.id == kIdEggReset;
    egg_reset_asked_ = false;
    if (w.id >= kIdEliteHoods && w.id < kIdEliteHoods + static_cast<int>(kRecruits.size())) {
        const int count = kRecruits[static_cast<std::size_t>(w.id - kIdEliteHoods)];
        if (setup_.match || setup_tab_ != CustomSetup::kEggs || egg_page_ != EggPage::Secrets ||
            count > setup_.elite_limit) return false;
        auto& bonus = setup_.rules.elite_hoods;
        bonus = bonus == count ? 0 : count;
    } else if (w.id >= kIdEggPage0 && w.id < kIdEggPage0 + static_cast<int>(kPageNames.size())) {
        egg_page_ = static_cast<EggPage>(w.id - kIdEggPage0);
        egg_picked_ = 0;
        setup_touched_ = 0;
        state.scroll = 0;
    } else if (w.id >= kIdEggTile0 && w.id < kIdEggTile0 + static_cast<int>(core::kTemplates)) {
        egg_picked_ = w.id - kIdEggTile0;
    } else if (w.id == kIdEggUse) {
        const core::CharacterId who = egg_character(egg_picked_);
        if (egg_page_ == EggPage::Hoods) {
            setup_.turn_crew(who);
        } else {
            setup_.leader = setup_.leader == who ? core::CharacterId{0} : who;
            if (setup_.in_crew(setup_.leader)) setup_.turn_crew(setup_.leader);
        }
    } else if (w.id == kIdEggReset && !sure) {
        egg_reset_asked_ = true;
    } else if (w.id == kIdEggReset) {
        Discoveries{}.write(app_.settings);
        read_eggs();
    } else {
        return false;
    }
    return true;
}

}  // namespace goc::game::ui
