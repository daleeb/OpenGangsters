#include "game/ui/book/book_faces.h"

#include "core/sim/world.h"

namespace goc::game::ui::book {

const assets::Sprite* cached_portrait(BookState& st, const AppAssets& a,
                                      std::uint32_t seed) {
    const bool hi = st.face_hi && a.heads_cat_hi;   // The rung's art
    const auto& heads_cat = hi ? a.heads_cat_hi : a.heads_cat_640;
    if (!heads_cat || heads_cat->heads().empty()) return nullptr;
    const std::uint64_t key =   // bit 32: the seed space (book_state.h)
        (1ull << 32) | (seed ^ (hi ? 0x80000000u : 0u));
    for (auto& [k, s] : st.faces)
        if (k == key) return s.w > 0 ? &s : nullptr;
    const auto& cats = heads_cat->categories();
    assets::Appearance ap;
    const std::uint32_t eth =
        cats.empty() ? 0 : seed % static_cast<std::uint32_t>(cats.size());
    if (!cats.empty() && !cats[eth].male_heads.empty())
        ap.head = cats[eth].male_heads[seed % cats[eth].male_heads.size()];
    else
        ap.head = seed % static_cast<std::uint32_t>(heads_cat->heads().size());
    ap.hair = seed / 7 % heads_cat->feat(ap.head, 4);
    ap.eyes = seed / 3 % heads_cat->feat(ap.head, 3);
    ap.mouth = seed / 5 % heads_cat->feat(ap.head, 5);
    ap.outfit_class = 6;
    ap.seed = seed;
    st.faces.emplace_back(key, heads_cat->compose(ap, hi ? 80 : 64));
    if (st.faces.size() > 24) st.faces.erase(st.faces.begin());
    const assets::Sprite& s = st.faces.back().second;
    return s.w > 0 ? &s : nullptr;
}

namespace {

// 0x53D690 f.83-136 (@0x53D70A-@0x53D7C9): the class byte -> the wardrobe class. `home_clothes`
// is the Clothes byte of a type-3 home (-1: no such home -> 6); `hoods` is +0x84 bit 22.
int outfit_switch(int cls, std::uint32_t id, bool hoods, int home_clothes) {
    switch (cls) {
        case 0x0F: return home_clothes >= 0 ? home_clothes : 6;   // @0x53D720-@0x53D775
        case 0x10: case 0x24: return 6;
        case 0x11: case 0x12: case 0x21: return 4;
        case 0x13: case 0x14: case 0x22: return 9;
        case 0x15: case 0x16: case 0x1A: case 0x1B: case 0x1E: case 0x20:
            return 3;
        case 0x18: return 8;
        case 0x19: case 0x23: return 10;
        // @0x53D7A1-@0x53D7C0: bit 22 -> 3, else `and edi,1; cmp edi,1; sbb edx,edx; add edx,2`
        // = id odd -> 2, id even -> 1.
        case 0x1C: case 0x1D: return hoods ? 3 : ((id & 1u) ? 2 : 1);
        case 0x1F: return 0;
        default: return 6;   // 0x17 / unknown: retail uses the compose object's address (undefined)
    }
}

}  // namespace

int person_outfit_class(std::uint8_t kind, std::uint32_t id) {
    return outfit_switch(kind, id, false, -1);
}

int person_outfit_class(const core::Entity& e, int cls, const core::CityGrid* grid,
                        const data::EconState* econ) {
    int clothes = -1;
    if (cls == 0x0F && grid && econ) {
        // 0x664D50(city, +0x3E, +0x3F): every cell of a building answers with its one object;
        // a type-3 business only (vt+0x20 == 3), its kind's Clothes byte (+0x41).
        const core::Cell* c = grid->at(e.home_col, e.home_row);
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
            if (const core::Cell* m = grid->at(c->master_col, c->master_row)) c = m;
        if (c && c->type == 3 && c->biz_kind < econ->records.size())
            clothes = econ->records[c->biz_kind].clothes;
    }
    return outfit_switch(cls, e.id, e.hoods_txt, clothes);
}

assets::Appearance person_appearance(const assets::HeadsCatalog& cat,
                                     const core::Entity& e,
                                     std::uint32_t seed_bias,
                                     const core::World* world) {
    (void)cat;
    assets::Appearance ap;
    // 0x53D690 f.137-144 (@0x53D7C9-@0x53D800): the parts are +0x24's, unconditionally - a zero
    // word is head 0 with every variant 0 (no id-derived synthetic head).
    ap.head = e.face_bits & 0x3Fu;
    ap.hair = (e.face_bits >> 6) & 3u;
    ap.eyes = (e.face_bits >> 8) & 7u;
    ap.nose = (e.face_bits >> 11) & 1u;
    ap.mouth = (e.face_bits >> 12) & 7u;
    int cls = e.raw_tag;
    const core::CityGrid* grid = nullptr;
    const data::EconState* econ = nullptr;
    if (world) {
        core::GangCommands cmds{};
        for (std::size_t g = 0; g < cmds.size(); ++g) cmds[g] = world->designated_boss_index1(g);
        cls = core::person_class(e, core::index1_in(e, world->entities().all()), &cmds);
        grid = world->grid();
        econ = world->econ_state();
    }
    ap.outfit_class = person_outfit_class(e, cls, grid, econ);
    ap.seed = e.id + seed_bias;   // srand(+0x40 + map+0x16E0)
    if (world && wears_menu_suit(*world, e)) ap.seed = kMenuSuit;
    return ap;
}

namespace {

// One portrait of `e` from `heads_cat` at `cell`, cached under `key_hi` (the space bits).
const assets::Sprite* compose_person(BookState& st, const AppAssets& a, const assets::HeadsCatalog& cat, int cell,
                                     std::uint64_t space, const core::Entity& e,
                                     std::uint32_t seed_bias, const core::World* world) {
    if (cat.heads().empty()) return nullptr;
    assets::Appearance ap = person_appearance(cat, e, seed_bias, world);
    if (const std::uint32_t known = hall_of_fame_seed(a, e)) ap.seed = known;
    // Retail would index past the HEAD array; the stock banks hold every `& 0x3F` pick.
    if (ap.head >= cat.heads().size()) return nullptr;
    // Key = id + 1 | the space bits (the pinned convention). A class change mid-session (a
    // promotion) shows after the 24-entry cache turns over, as the raw-tag class always did.
    const std::uint64_t key = (e.id + 1) | space;
    for (auto& [k, s] : st.faces)
        if (k == key) return s.w > 0 ? &s : nullptr;
    st.faces.emplace_back(key, cat.compose(ap, cell));
    if (st.faces.size() > 24) st.faces.erase(st.faces.begin());
    const assets::Sprite& s = st.faces.back().second;
    return s.w > 0 ? &s : nullptr;
}

}  // namespace

const assets::Sprite* person_portrait(BookState& st, const AppAssets& a,
                                      const core::Entity& e,
                                      std::uint32_t seed_bias,
                                      const core::World* world) {
    // The active rung's art at its own cell (0x5FDF90: Interface\640 at 64,
    // Interface\800 at 80).
    const bool hi = st.face_hi && a.heads_cat_hi;
    const auto& cat = hi ? a.heads_cat_hi : a.heads_cat_640;
    if (!cat) return nullptr;
    return compose_person(st, a, *cat, hi ? 80 : 64, hi ? 0x80000000u : 0u, e, seed_bias, world);
}

core::Entity first_mayor_person(const core::World& w) {
    core::Entity mayor;
    mayor.kind = core::EntityKind::Person;
    mayor.raw_tag = 32;
    const core::World::OfficialPerson who = w.politics().mayor_person_index1 == 0
                                                ? w.official_person(core::World::kOfficialMayor)
                                                : w.first_mayor();
    mayor.ethnic = static_cast<decltype(mayor.ethnic)>(who.ethnic);
    mayor.first_name = static_cast<decltype(mayor.first_name)>(who.first);
    mayor.second_name = static_cast<decltype(mayor.second_name)>(who.second);
    mayor.gender = static_cast<std::uint8_t>(who.female ? 2 : 1);
    if (const auto& saved = w.scenario_extras().mayor_person) {
        mayor.id = saved->id;
        mayor.face_bits = saved->face_bits;
        mayor.sprite_row = saved->sprite_row;
    } else {
        mayor.face_bits = w.first_mayor().face_bits;
        mayor.sprite_row = w.first_mayor().sprite_row;
    }
    return mayor;
}

const assets::Sprite* popup_portrait(BookState& st, const AppAssets& a, const core::Entity& e,
                                     std::uint32_t seed_bias, const core::World* world) {
    // 0x6B4BC0 f.32-39: `ecx = dword_7C0018`, the Interface\640 bank at 64 px on every rung.
    if (!a.heads_cat_640) return nullptr;
    return compose_person(st, a, *a.heads_cat_640, 64, std::uint64_t{1} << 33, e, seed_bias, world);
}

std::uint32_t hall_of_fame_seed(const AppAssets& a, const core::Entity& e) {
    if (e.name_last.empty()) return 0;
    for (std::size_t i = 0; i < a.historical.size(); ++i) {
        const core::HistoricalPerson& h = a.historical[i];
        if (h.face == (e.face_bits & 0x7FFFu) && h.last == e.name_last && h.first == e.name_first)
            return hall_of_fame_seed(i);
    }
    return 0;
}

bool wears_menu_suit(const core::World& w, const core::Entity& e) {
    if (!w.fix_original_bugs() || e.name_first.empty()) return false;   // 0x669210: no forename, no face from the menu
    const auto& all = w.entities().all();
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        const std::uint32_t boss = w.human_gang(static_cast<int>(g)) ? w.designated_boss_index1(g) : 0;
        if (boss == 0 || boss > all.size()) continue;
        const core::Entity& b = all[boss - 1];   // the id alone is not enough: people of sections 5 and 15 share some
        if (b.id == e.id && b.gang == e.gang && b.raw_tag == e.raw_tag && b.face_bits == e.face_bits) return true;
    }
    return false;
}

std::uint32_t menu_suit_seed(const AppAssets& a, const core::World& w, const core::Entity& e) {
    if (!wears_menu_suit(w, e)) return 0;
    const std::uint32_t known = hall_of_fame_seed(a, e);
    return known ? known : kMenuSuit;
}

std::uint32_t face_seed_bias(const core::World& w) {
    return w.grid() ? w.grid()->appearance_seed() : 0u;
}

std::uint32_t name_seed(const std::string& n) {
    std::uint32_t h = 2166136261u;
    for (char c : n) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    return h | 1u;
}

}  // namespace goc::game::ui::book
