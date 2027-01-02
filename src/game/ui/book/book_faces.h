// The book's composed-portrait cache — the faces the gang page, the
// hire / personnel rows, the drag ghost and the business popup's occupier
// plate share. Moved out of app.cpp's run() lambdas; the cache
// rides the book state (BookState::faces).
//
// Retail has no separate "128x96 body
// card" - every person face is the Heads.dat PORTRAIT bank dword_7AFA00
// (the book init 0x5FDF90: 64x64 at 640x480, else 80x80) composed
// by 0x53D690: srand(person id + map+0x16E0), the outfit class from the
// kind byte +0x0A (person_outfit_class below), the head row / feature
// variants from the person's packed appearance +0x24 (bits 0-5 head, 6-7
// hair, 8-10 eyes, 11 nose, 12-14 mouth = Entity::face_bits).
// map+0x16E0 is the section-2 header word +20 (CityGrid::appearance_seed;
// the 0x450F80 load @0x4514E8), passed in as `seed_bias`.
// (the arms 0x53D690 takes): the outfit class comes from the person's class byte
// (core::person_class: 30 the command, 31 a 0x284 lieutenant), the kind-0x0F class from the
// Clothes byte of a type-3 home (EconRecord::clothes), 0x1C / 0x1D from +0x84 bit 22
// (Entity::hoods_txt -> 3) else the id parity (odd -> 2, even -> 1, @0x53D7B5-@0x53D7BD); the
// head / hair / eyes / nose / mouth are +0x24 whatever it holds (a zero word is head 0 with
// every variant 0): no synthetic face. Residue: class 0x17 / an unknown class reads the compose
// object's heap address as the class in retail (undefined); the recode keeps 6.
// (the bank per rung): 640 -> Interface\640\Heads.dat + Faces at 64 px
// (AppAssets::heads_cat_640), 800 / 1024 -> Interface\800\ at 80 px; the front end's Menu art
// is not the book's. The business popup's plate is always the 640 bank (dword_7C0018,
// popup_portrait).
#pragma once

#include <cstdint>
#include <string>

#include "assets/heads/heads.h"
#include "assets/spr/spr.h"
#include "core/entity/entity.h"
#include "core/entity/person_class.h"
#include "core/map/city_grid.h"
#include "data/scenario/econ_state.h"
#include "game/app_assets.h"
#include "game/ui/book/book_state.h"

namespace goc::core { class World; }

namespace goc::game::ui::book {

// Cached composed portrait for a stable seed (entities: id+1; a loaded news
// lead's subject_name: name_seed of the name). nullptr without the heads
// catalog or for an empty composition; the cache keeps the 24 most recent.
const assets::Sprite* cached_portrait(BookState& st, const AppAssets& a,
                                      std::uint32_t seed);
// The 0x53D690 outfit class of a person kind (+0x0A) — the
// table; `id` feeds the 0x1C/0x1D parity arm (odd -> 2, even -> 1).
// Context-free form: no home cell (0x0F -> 6), no bit-22 arm.
int person_outfit_class(std::uint8_t kind, std::uint32_t id);
// The full 0x53D690 switch: `cls` = the class byte (core::person_class), the home
// cell's Clothes byte through `grid` / `econ`, +0x84 bit 22 from `e.hoods_txt`.
int person_outfit_class(const core::Entity& e, int cls, const core::CityGrid* grid,
                        const data::EconState* econ);
// The 0x53D690 appearance of a person (see the file notes).
// `world` supplies the class context (command, home cell); without it the raw tag stands in.
assets::Appearance person_appearance(const assets::HeadsCatalog& cat,
                                     const core::Entity& e,
                                     std::uint32_t seed_bias = 0,
                                     const core::World* world = nullptr);
// The cached portrait of a person (cache key id+1, the drag ghost / popup
// seed convention).
const assets::Sprite* person_portrait(BookState& st, const AppAssets& a,
                                      const core::Entity& e,
                                      std::uint32_t seed_bias = 0,
                                      const core::World* world = nullptr);
// The city's first mayor (the person inside the City Hall record, game+0x2A4 + 0x48, class 32) for a name or a
// portrait: the only mayor without an entity. His names stand in City Hall's record until another man has the office.
core::Entity first_mayor_person(const core::World& w);

// The street business popup's occupier plate (0x6B4BC0: dword_7C0018, the
// Interface\640 bank at 64 px whatever the screen size); its own cache key space.
const assets::Sprite* popup_portrait(BookState& st, const AppAssets& a, const core::Entity& e,
                                     std::uint32_t seed_bias = 0,
                                     const core::World* world = nullptr);
// CHOICE: one of the eleven of DefaultHST.xtx who leads a gang wears in the book what he wears in the
// Hall of Fame (his place there is the seed). By the original's rule for a boss, a number of the city's, Capone would
// be without his hat in every second city. 0: anybody else.
constexpr std::uint32_t hall_of_fame_seed(std::size_t place) {
    return place == 0 ? 1u : static_cast<std::uint32_t>(place);
}
std::uint32_t hall_of_fame_seed(const AppAssets& a, const core::Entity& e);
// ("Fix original bugs"): the front end dresses the boss you make off srand(0) (0x63A550 makes a person without
// an id), the game off srand(+0x40 + city+0x16E0), so he comes into the game in other clothes. This number rolls what
// 0 rolls (the rolls never see its one bit) and is not taken for "none" in a Hall of Fame record.
constexpr std::uint32_t kMenuSuit = 0x80000000u;
// With the switch on: the boss of a gang that a player leads, under the name and face from the menu.
bool wears_menu_suit(const core::World& w, const core::Entity& e);
// The number of the suit he keeps then: kMenuSuit, or his own of the Hall of Fame for one of the eleven. Else 0.
std::uint32_t menu_suit_seed(const AppAssets& a, const core::World& w, const core::Entity& e);
// These four have another hair colour in Menu\Faces, the front end's art, than in Interface\*\Faces.
constexpr bool other_hair_in_menu(std::uint32_t head) {
    return head == 19 || head == 31 || head == 49 || head == 58;
}
// The portrait seed bias of the world as it is NOW (the section-2
// header word +20, city+0x16E0; 0 without a grid). Read at use: the shell
// used to capture it once from the boot scene, so every later session's
// faces were seeded with the first scene's word.
std::uint32_t face_seed_bias(const core::World& w);

// The portrait seed of a name with no entity: FNV-1a over the name, low bit
// set. Its one caller is the newspaper's lead photo for an earlier save's
// subject_name (the rolled pool's candidate; the sim no longer writes it).
std::uint32_t name_seed(const std::string& n);

}  // namespace goc::game::ui::book
