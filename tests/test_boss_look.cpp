// / ("Fix original bugs"): the boss a player makes looks in the game as he does on the menu page.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "assets/heads/heads.h"
#include "core/rules/characters.h"
#include "custom_rig.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/newspaper.h"
#include "game/world_queries.h"
#include "menu_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using goc::assets::Appearance;
using goc::assets::HeadsCatalog;
using goc::assets::Sprite;
using goc::core::CustomGame;
using goc::core::Entity;
using goc::core::Rule;
using goc::game::MenuPage;
using goctest::CustomRig;
using namespace goc::game::ui::menu_id;

namespace {

constexpr const char* kSkip = "  (skipped: no install)";
constexpr std::uint32_t kOtherHair[] = {19, 31, 49, 58};

bool same(const Sprite& a, const Sprite& b) {
    if (a.w != b.w || a.h != b.h || a.pixels.size() != b.pixels.size() || a.w == 0) return false;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        const auto &p = a.pixels[i], &q = b.pixels[i];
        if (p.r != q.r || p.g != q.g || p.b != q.b || p.a != q.a) return false;
    }
    return true;
}

// 0x63A550: the front end's person, a boss without an id.
Appearance menu_look(std::uint32_t face) {
    Appearance a;
    a.head = face & 0x3F;
    a.hair = (face >> 6) & 3;
    a.eyes = (face >> 8) & 7;
    a.nose = (face >> 11) & 1;
    a.mouth = (face >> 12) & 7;
    a.outfit_class = 3;
    a.seed = 0;
    return a;
}

constexpr std::uint32_t kFace = 40u | 0x8000u;

goc::core::CityGenParams::LeaderIdentity tom() {
    goc::core::CityGenParams::LeaderIdentity id;
    id.first = "Tom";
    id.nick = "The Lamp";
    id.last = "Bell";
    id.ethnic = 1;
    id.face = kFace;
    return id;
}

const Entity* boss_of(const goc::core::World& w, std::size_t g) {
    const std::uint32_t b = w.designated_boss_index1(g);
    return b != 0 && b <= w.entities().all().size() ? &w.entities().all()[b - 1] : nullptr;
}

Appearance game_look(const CustomRig& r, const Entity& e) {
    return book::person_appearance(*r.assets.heads_cat_640, e, book::face_seed_bias(r.world), &r.world);
}

// The player's boss in the menu's suit or, with the switch off, in that of 0x53D690's number; the others in the latter.
void expect_look(const CustomRig& r, bool fixed) {
    const std::uint32_t bias = book::face_seed_bias(r.world);
    const HeadsCatalog& cat = *r.assets.heads_cat_640;
    const Entity* me = boss_of(r.world, 0);
    EXPECT(me != nullptr);
    if (!me) return;
    EXPECT(r.world.fix_original_bugs() == fixed);
    EXPECT_EQ(me->face_bits & 0x7FFFu, kFace & 0x7FFFu);
    const Appearance a = game_look(r, *me);
    EXPECT_EQ(a.outfit_class, 3);
    EXPECT_EQ(a.seed, fixed ? book::kMenuSuit : me->id + bias);
    EXPECT_EQ(book::menu_suit_seed(r.assets, r.world, *me), fixed ? book::kMenuSuit : 0u);   // for his record too
    const Sprite menu = cat.compose(menu_look(kFace), 64);
    EXPECT(same(cat.compose(a, 64), menu) == fixed);
    // What the book draws is the same.
    book::BookState st;
    const Sprite* drawn = book::person_portrait(st, r.assets, *me, bias, &r.world);
    EXPECT(drawn && same(*drawn, menu) == fixed);
    int others = 0, twins = 0;
    for (const Entity& e : r.world.entities().all()) {
        if (e.kind != goc::core::EntityKind::Person || &e == me) continue;
        ++others;
        twins += e.id == me->id ? 1 : 0;
        EXPECT_EQ(game_look(r, e).seed, e.id + bias);
    }
    std::printf("    %d other people, %d with his id\n", others, twins);
    EXPECT(others > 100);
}

}  // namespace

// The number the game dresses him by rolls what the menu's 0 rolls, for every face and class of clothes.
GOC_TEST(ob69_the_menus_number_and_its_twin_roll_the_same_clothes) {
    goc::core::Msvc1998Rng zero(0), twin(book::kMenuSuit);
    for (int i = 0; i < 4096; ++i) EXPECT_EQ(zero.next_u32(), twin.next_u32());
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.heads_cat_640) { std::puts(kSkip); return; }
    for (std::uint32_t head = 0; head < a.heads_cat_640->heads().size(); ++head) {
        Appearance p = menu_look(head), q = p;
        q.seed = book::kMenuSuit;
        EXPECT(same(a.heads_cat_640->compose(p, 64), a.heads_cat_640->compose(q, 64)));
    }
}

GOC_TEST(ob69_the_boss_keeps_the_suit_from_the_menu) {
    CustomRig r("boss_look");
    if (!r.ok || !r.assets.heads_cat_640) { std::puts(kSkip); return; }
    const std::string file = goctest::temp_fixture("boss_look");
    for (const char* pick : {"new:11", "new:12", "Scene1", "Scene2", "Scene3"})
        for (const bool fixed : {false, true}) {
            std::printf("  %s, %s\n", pick, fixed ? "on" : "off");
            r.settings->set_int("SP_FIX_ORIGINAL_BUGS", fixed ? 1 : 0);
            r.session->set_leader_blob(tom());
            EXPECT(r.session->start_pick(pick, 1, 1, "T. Bell").started);
            expect_look(r, fixed);
            if (std::string(pick) != "new:11") continue;
            // A saved game keeps what it was started with, whatever the menu says now.
            EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, file));
            r.settings->set_int("SP_FIX_ORIGINAL_BUGS", fixed ? 0 : 1);
            EXPECT(r.session->start_pick("new:12", 1, 1, "T. Bell").started);
            EXPECT(r.session->start_save(file, 1, 1, "T. Bell").started);
            expect_look(r, fixed);
        }
}

// Several people at one city: each of their bosses, and still no computer gang's.
GOC_TEST(ob69_every_players_boss_keeps_his_suit) {
    CustomRig r("boss_look_mp");
    if (!r.ok || !r.assets.heads_cat_640) { std::puts(kSkip); return; }
    r.settings->set_int("SP_FIX_ORIGINAL_BUGS", 1);
    EXPECT(r.session->start_pick("Scene1", 1, 1, "T. Bell").started);
    EXPECT(r.world.set_human_gangs(0b0101));
    for (std::size_t g = 0; g < 4; ++g)
        if (g != 1) EXPECT(r.world.apply_start_identity(g, "Ann", "", "Reed", true, 2, 0x8001));
    for (std::size_t g = 0; g < 4; ++g)
        if (const Entity* e = boss_of(r.world, g)) EXPECT_EQ(book::wears_menu_suit(r.world, *e), g == 0 || g == 2);
}

// One of the eleven who leads the player's gang: the Hall of Fame's suit, as his picture in the menu, also in the paper.
GOC_TEST(ob69_a_famous_leader_keeps_his_own_suit) {
    CustomRig r("boss_look_known");
    if (!r.ok || !r.assets.heads_cat_640 || r.assets.historical.size() < 2) { std::puts(kSkip); return; }
    for (const goc::core::HistoricalPerson& h : r.assets.historical)
        EXPECT(!book::other_hair_in_menu(h.face & 0x3F));   // so has nothing to do for them
    CustomGame g;
    g.rules.set(Rule::FixOriginalBugs, 1);
    g.leader = goc::core::kFirstHistorical + 1;
    r.session->set_leader_blob(tom());
    EXPECT(r.session->start_pick("new:11", 1, 1, "T. Bell", std::make_shared<const CustomGame>(g)).started);
    const Entity* me = boss_of(r.world, 0);
    EXPECT(me && r.world.fix_original_bugs());
    if (!me) return;
    const std::uint32_t known = book::hall_of_fame_seed(r.assets, *me);
    EXPECT_EQ(known, 1u);
    EXPECT_EQ(book::menu_suit_seed(r.assets, r.world, *me), known);
    Appearance want = game_look(r, *me);
    want.seed = known;
    book::BookState st;
    const Sprite* drawn = book::person_portrait(st, r.assets, *me, book::face_seed_bias(r.world), &r.world);
    EXPECT(drawn && same(*drawn, r.assets.heads_cat_640->compose(want, 64)));
    const goc::game::WorldQueries wq(r.world, r.assets.names_dat ? &*r.assets.names_dat : nullptr,
                                     r.assets.econ ? &*r.assets.econ : nullptr);
    goc::game::ui::Newspaper paper(*r.ctx, wq);
    const auto& photos = r.assets.hatless_cat ? r.assets.hatless_cat : r.assets.heads_cat;
    const Sprite* photo = paper.photo_index1(r.world.designated_boss_index1(0));
    EXPECT(photo && same(*photo, photos->compose(want, 64, true)));
}

// The menu page's four, off as Menu\\Faces has them, on as the game draws them; all others as they were.
GOC_TEST(ob70_the_menu_shows_the_hair_of_the_game) {
    goctest::menu::PaintRig r("boss_hair");
    if (!r.ok || !r.assets.heads_cat || !r.assets.heads_cat_640) { std::puts(kSkip); return; }
    const HeadsCatalog &old = *r.assets.heads_cat, &game = *r.assets.heads_cat_640;
    r.menu->state.page = MenuPage::ChangeDetails;
    int changed = 0;
    for (std::uint32_t head = 0; head < 60; ++head) {
        r.menu->state.head_id = head;
        r.menu->state.hair = r.menu->state.eyes = r.menu->state.nose = r.menu->state.mouth = 0;
        const Appearance a = menu_look(head);
        r.menu->state.opt_fix_bugs = false;
        const Sprite* off = r.menu->leader_portrait();
        EXPECT(off && same(*off, old.compose(a, 64)));
        r.menu->state.opt_fix_bugs = true;
        const Sprite* on = r.menu->leader_portrait();
        const bool other = book::other_hair_in_menu(head);
        EXPECT(on && same(*on, (other ? game : old).compose(a, 64)));
        if (other && !same(old.compose(a, 64), game.compose(a, 64))) ++changed;
        r.menu->state.opt_fix_bugs = false;   // and back
        off = r.menu->leader_portrait();
        EXPECT(off && same(*off, old.compose(a, 64)));
    }
    EXPECT_EQ(changed, 4);
}

// New Custom Game has a switch of its own, which counts there and on the page of the leader's details behind it.
GOC_TEST(ob70_a_custom_games_own_switch_counts) {
    goctest::menu::PaintRig r("boss_hair_custom");
    if (!r.ok || !r.assets.heads_cat || !r.assets.heads_cat_640) { std::puts(kSkip); return; }
    const auto press = [&](int id) {
        const auto* w = r.item(id);
        EXPECT(w && w->enabled);
        if (!w) return;
        r.click_win(static_cast<float>(w->rect.x + w->rect.w / 2), static_cast<float>(w->rect.y + w->rect.h / 2));
        r.settle();
    };
    r.step({});
    r.menu->state.opt_fix_bugs = true;   // taken over the first time the page opens
    press(kIdNewCustomGame);
    EXPECT(r.menu->state.page == MenuPage::CustomGame);
    r.menu->state.opt_fix_bugs = false;
    for (const std::uint32_t head : kOtherHair) {
        r.menu->state.head_id = head;
        r.menu->state.hair = r.menu->state.eyes = r.menu->state.nose = r.menu->state.mouth = 0;
        const Sprite* on = r.menu->leader_portrait();
        EXPECT(on && same(*on, r.assets.heads_cat_640->compose(menu_look(head), 64)));
    }
    press(kIdSetupTab0 + static_cast<int>(goc::core::RulePage::You));
    press(kIdChangeDetails);
    EXPECT(r.menu->state.page == MenuPage::ChangeDetails);
    r.menu->state.head_id = kOtherHair[0];
    r.menu->state.hair = r.menu->state.eyes = r.menu->state.nose = r.menu->state.mouth = 0;
    const Sprite* on = r.menu->leader_portrait();
    EXPECT(on && same(*on, r.assets.heads_cat_640->compose(menu_look(kOtherHair[0]), 64)));
}
