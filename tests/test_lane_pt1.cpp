// pins: the first OpenGangsters playtest's book fixes
// (PT1).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book_layout.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/drag_payload.h"
#include "game/ui/newspaper.h"
#include "present/views/iso_view.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
using goc::game::ui::PageSpace;
using goc::game::ui::UiCue;
using goc::game::ui::WidgetList;

namespace {

struct PtCueLog final : goc::game::ui::UiCues {
    std::vector<UiCue> rows;
    void play(UiCue c) override { rows.push_back(c); }
};

// One book over a world (the test_book_pages rig's shape).
struct PtRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    PtCueLog cues;
    book::BookState st;
    book::BookConfirm confirm;
    std::optional<goc::data::ScenarioManifest> manifest;
    std::string scene_name = "Scene1";
    std::unique_ptr<goc::game::Session> session;
    bool help_mode = false;
    std::string help_popup;
    goc::game::ui::BizHover spine_hover;
    goc::game::ui::DragPayload drag;
    std::unique_ptr<book::BookScreen> screen;

    PtRig() {
        assets_ok = assets.load(vfs);
        if (auto mp = vfs.resolve("Data/Scenario.xtx"))
            manifest = goc::data::ScenarioManifest::load(mp->string());
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_lane_pt1_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        session = std::make_unique<goc::game::Session>(*ctx);
        if (assets_ok)
            screen = std::make_unique<book::BookScreen>(
                book::BookContext{*ctx, *wq, cues, st, confirm,
                                  book::book_inks(assets), [](int) {}},
                book::BookShell{manifest, scene_name, *session},
                book::ChromeShell{help_mode, help_popup, spine_hover, drag},
                book::GangShell{drag});
    }
};

bool pt_load_scene1(goc::core::World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

const goc::game::ui::Widget* pt_find(const WidgetList& wl, int id) {
    for (const auto& w : wl.widgets())
        if (w.id == id) return &w;
    return nullptr;
}

bool overlaps(const goc::game::ui::WidgetRect& a,
              const goc::game::ui::WidgetRect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h &&
           b.y < a.y + a.h;
}

}  // namespace

// (tester: "you can't buy a car, the Yes clicks the red car
// behind"): 0x591B10 tests the Vehicle Purchase clip (Accept 422, Reject 436,
// the dead plate 346) before the picks 640 / 654 / 668, so a press at
// Accept's centre buys at every rung, a press at Reject's clears the quote,
// and the purchase pick under the clip neither takes the press nor arms a
// drag there.
GOC_TEST(lane_pt1_car_buy_accept_wins_over_purchase_pick) {
    PtRig r;
    if (!r.assets_ok || !pt_load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    book::rebuild_roster(r.st, r.world);
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const int sizes[3][2] = {{640, 480}, {800, 600}, {1024, 768}};
    for (const auto& sz : sizes) {
        const PageSpace ps = goc::game::ui::page_space(sz[0], sz[1]);
        book::ResourcesPage::enter_vehicles(r.st, r.confirm, 0);
        r.st.res_view = book::kResVehiclePurchase;
        const std::uint32_t t1 = r.screen->resources.target_index1();
        EXPECT(t1 != 0);
        r.world.debug_set_gang_cash(hg, 1000000);
        // The sedan pick (257) quotes the price; the clip is up.
        {
            WidgetList wl;
            r.screen->resources.layout(ps, wl);
            const auto* pk = pt_find(wl, book::kResPickId0);
            EXPECT(pk != nullptr);
            if (pk == nullptr) return;
            EXPECT(book::BookScreen::page_click(
                r.screen->resources, ps,
                static_cast<float>(pk->rect.x + pk->rect.w / 2),
                static_cast<float>(pk->rect.y + pk->rect.h / 2)));
        }
        EXPECT_EQ(r.st.res_kind, 0);
        EXPECT(r.st.res_price > 0);
        WidgetList wl;
        r.screen->resources.layout(ps, wl);
        const auto* acc = pt_find(wl, book::kResAcceptId);
        const auto* rej = pt_find(wl, book::kResRejectId);
        const auto* pick2 = pt_find(wl, book::kResPickId0 + 2);
        EXPECT(acc != nullptr && rej != nullptr && pick2 != nullptr);
        if (acc == nullptr || rej == nullptr || pick2 == nullptr) return;
        std::printf("  [%dx%d] accept (%d,%d %dx%d) reject (%d,%d %dx%d) "
                    "pick2 (%d,%d %dx%d) overlap acc %d rej %d\n",
                    sz[0], sz[1], acc->rect.x, acc->rect.y, acc->rect.w,
                    acc->rect.h, rej->rect.x, rej->rect.y, rej->rect.w,
                    rej->rect.h, pick2->rect.x, pick2->rect.y, pick2->rect.w,
                    pick2->rect.h, overlaps(acc->rect, pick2->rect) ? 1 : 0,
                    overlaps(rej->rect, pick2->rect) ? 1 : 0);
        const float ax = static_cast<float>(acc->rect.x + acc->rect.w / 2);
        const float ay = static_cast<float>(acc->rect.y + acc->rect.h / 2);
        // The front widget at Accept's centre is Accept, and no drag arms.
        const auto* front = wl.at(ax, ay);
        EXPECT(front != nullptr && front->id == book::kResAcceptId);
        EXPECT_EQ(r.screen->resources.drag_source(ps, ax, ay), 0);
        const int v0 = r.world.res_person_vehicles(t1, 0);
        const std::int64_t cash0 = r.world.gangs()[hg].cash;
        EXPECT(book::BookScreen::page_click(r.screen->resources, ps, ax, ay));
        EXPECT_EQ(r.world.res_person_vehicles(t1, 0), v0 + 1);
        EXPECT(r.world.gangs()[hg].cash < cash0);
        EXPECT_EQ(r.st.res_kind, 0);   // the press did not re-pick
        // Reject's centre clears the quote (not pick 2's re-quote).
        WidgetList wl2;
        r.screen->resources.layout(ps, wl2);
        const auto* rej2 = pt_find(wl2, book::kResRejectId);
        EXPECT(rej2 != nullptr);
        if (rej2 == nullptr) return;
        EXPECT(book::BookScreen::page_click(
            r.screen->resources, ps,
            static_cast<float>(rej2->rect.x + rej2->rect.w / 2),
            static_cast<float>(rej2->rect.y + rej2->rect.h / 2)));
        EXPECT_EQ(r.st.res_price, 0);
        EXPECT_EQ(r.st.res_kind, -1);
        // The Black Market's picks never reach under its clip at any rung
        // (retail tests them first there, 0x591B10).
        r.st.res_view = book::kResBlackMarket;
        r.st.res_kind = 0;
        r.st.res_price = goc::core::World::res_weapon_price(0);
        r.st.res_buy = true;
        WidgetList wb;
        r.screen->resources.layout(ps, wb);
        const auto* bacc = pt_find(wb, book::kResAcceptId);
        const auto* brej = pt_find(wb, book::kResRejectId);
        const auto* bplate = pt_find(wb, book::kResClipPlateId);
        EXPECT(bacc != nullptr && brej != nullptr && bplate != nullptr);
        if (bacc == nullptr || brej == nullptr || bplate == nullptr) return;
        for (int id = book::kResPickId0; id < book::kResPickId0 + 6; ++id) {
            const auto* p = pt_find(wb, id);
            EXPECT(p != nullptr);
            if (p == nullptr) continue;
            EXPECT(!overlaps(p->rect, bacc->rect));
            EXPECT(!overlaps(p->rect, brej->rect));
            EXPECT(!overlaps(p->rect, bplate->rect));
        }
        r.st.res_view = book::kResVehiclePurchase;
        r.st.res_price = 0;
        r.st.res_kind = -1;
        r.st.res_buy = false;
    }
}

namespace {
// The 640 rung's weapons digit box on the gang card (kBCardDigit[1]).
std::vector<goc::assets::Rgba> card_digits(PtRig& r, int box) {
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                 goc::assets::Rgba{1, 2, 3, 255});
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.screen->gang.draw(paint, -1.0f, -1.0f);
    const goc::game::ui::B& b = goc::game::ui::kBCardDigit[box];
    std::vector<goc::assets::Rgba> out;
    for (int y = ps.BY(b); y < ps.BY(b) + 13; ++y)
        for (int x = ps.BX(b); x < ps.BX(b) + 40; ++x)
            out.push_back(fb.px[static_cast<std::size_t>(y) * fb.w + x]);
    return out;
}
bool same_px(const std::vector<goc::assets::Rgba>& a,
             const std::vector<goc::assets::Rgba>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b)
            return false;
    return true;
}
}  // namespace

// (tester: "buy 3 guns, team overview still shows 0"): the gang
// card's weapons / vehicles digits read the TAB person's own stock (0x46FD00
// the five held-gun dwords +0x184..+0x194, the car list count
// +0x22C), the same reads as the Resources card 0x4766B0 a buy
// for him moves them, the gang's unassigned armoury does not.
GOC_TEST(lane_pt1_gang_card_counts_read_the_tab_person) {
    PtRig r;
    if (!r.assets_ok || !pt_load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    r.st.open = true;
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    book::rebuild_roster(r.st, r.world);
    if (r.st.roster.empty()) return;
    r.st.roster_sel = 0;
    const std::uint32_t t1 = static_cast<std::uint32_t>(r.st.roster[0]) + 1;
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    auto& lt = r.world.entities_mutable().all_mutable()[t1 - 1];
    lt.lt_armory = {};
    lt.lt_vehicles = {};
    r.world.debug_set_gang_cash(hg, 1000000);
    const auto w0 = card_digits(r, 1);
    const auto v0 = card_digits(r, 2);
    // The gang's unassigned armoury moves neither digit.
    r.world.debug_set_armory(hg, 7, 9);
    r.world.debug_set_armory(hg, goc::core::World::kArmorySedan, 4);
    EXPECT(same_px(card_digits(r, 1), w0));
    EXPECT(same_px(card_digits(r, 2), v0));
    // Three Black Market guns (cmd 29) bought for him: the weapons digit
    // reads them; a car (cmd 33) moves the vehicles digit.
    for (int i = 0; i < 3; ++i)
        EXPECT(r.world.res_apply(29, t1, 0, 3000));
    EXPECT_EQ(r.world.res_person_weapons(t1, 0), 3);
    EXPECT(!same_px(card_digits(r, 1), w0));
    EXPECT(same_px(card_digits(r, 2), v0));
    EXPECT(r.world.res_apply(33, t1, 1, 3000));
    EXPECT(!same_px(card_digits(r, 2), v0));
    // The non-gun kind 5 (+0x198) is not in the weapons sum.
    const auto w3 = card_digits(r, 1);
    EXPECT(r.world.res_apply(29, t1, 5, 500));
    EXPECT(same_px(card_digits(r, 1), w3));
}

// (tester: "hired gangsters change face when put in teams, back
// when on file"): retail has one composer (0x53D690), so the Hoods /
// Personnel rows draw the person's own portrait (person_portrait: his +0x24
// parts and kind outfit) - the gang page's face - and a seed-only face (the
// name-hash path) never shares a cache slot with a person's.
GOC_TEST(lane_pt1_row_portrait_is_the_person_face) {
    PtRig r;
    if (!r.assets_ok || !r.assets.heads_cat || !pt_load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    r.st.open = true;
    r.st.right_mode = goc::game::ui::BookRight::Hoods;
    const std::vector<std::size_t> rows = book::hire_page_rows(r.st, r.world);
    if (rows.empty()) return;
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                 goc::assets::Rgba{1, 2, 3, 255});
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.st.faces.clear();
    r.screen->hire.draw(paint);
    const auto& all = r.world.entities().all();
    const goc::core::Entity& e0 = all[rows[0]];
    bool person_slot = false, seed_slot = false;
    for (const auto& [k, s] : r.st.faces) {
        if (k == static_cast<std::uint64_t>(e0.id) + 1) person_slot = true;
        if ((k >> 32) != 0) seed_slot = true;
    }
    EXPECT(person_slot);
    EXPECT(!seed_slot);
    // The row's face is the gang page's (one composition, one slot).
    const std::size_t n = r.st.faces.size();
    const auto* pf = book::person_portrait(r.st, r.assets, e0,
                                           book::face_seed_bias(r.world));
    EXPECT_EQ(r.st.faces.size(), n);
    // A seed equal to his id + 1 composes its own face in its own slot and
    // leaves his alone.
    EXPECT(pf != nullptr);
    if (pf == nullptr) return;
    const std::vector<goc::assets::Rgba> before = pf->pixels;
    (void)book::cached_portrait(r.st, r.assets, e0.id + 1);
    EXPECT_EQ(r.st.faces.size(), n + 1);
    const auto* pf2 = book::person_portrait(r.st, r.assets, e0,
                                            book::face_seed_bias(r.world));
    EXPECT(pf2 != nullptr);
    if (pf2 == nullptr) return;
    EXPECT_EQ(r.st.faces.size(), n + 1);
    EXPECT(pf2->pixels.size() == before.size());
    bool same = pf2->pixels.size() == before.size();
    for (std::size_t i = 0; same && i < before.size(); ++i)
        same = before[i].r == pf2->pixels[i].r && before[i].g == pf2->pixels[i].g &&
               before[i].b == pf2->pixels[i].b && before[i].a == pf2->pixels[i].a;
    EXPECT(same);
}

// (tester: "newspaper doesn't show the images of the gangsters
// killed, looked buggy"): a photo of a person is HIS face in the photo style
// (0x53F4E0 -> 0x53E090: his +0x24 parts, kind outfit, srand(id +
// city+0x16E0)) on the rung's catalog at its own cell (0x5FDF90: 64 / 80),
// and the +0x3C14 grid is VICTIMS OF HATE!'s alone (0x59D310) - the week's
// casualties no longer fill it behind another lead (0x477910 draws the
// divider rule there).
GOC_TEST(lane_pt1_news_photos_are_the_persons_faces) {
    PtRig r;
    if (!r.assets_ok || !r.assets.heads_cat || !pt_load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
    const auto& all = r.world.entities().all();
    const goc::core::Entity* who = nullptr;
    for (const auto& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 0 &&
            e.raw_tag >= 26 && e.face_bits != 0) {
            who = &e;
            break;
        }
    EXPECT(who != nullptr);
    if (who == nullptr) return;
    const std::uint32_t bias = book::face_seed_bias(r.world);
    // The photo catalog is Hatless Heads.dat
    // (0x5FDF90 dword_7AFA04; every 0x53F4E0 caller loads it).
    const goc::assets::HeadsCatalog& cat =
        r.assets.hatless_cat ? *r.assets.hatless_cat : *r.assets.heads_cat;
    const goc::assets::Sprite want =
        cat.compose(book::person_appearance(cat, *who, bias), 64, true);
    const goc::assets::Sprite* got = paper.photo(who->id + 1);
    EXPECT(got != nullptr);
    if (got == nullptr) return;
    EXPECT_EQ(got->w, 64);
    EXPECT(got->pixels.size() == want.pixels.size());
    bool same = got->pixels.size() == want.pixels.size();
    for (std::size_t i = 0; same && i < want.pixels.size(); ++i)
        same = got->pixels[i].r == want.pixels[i].r &&
               got->pixels[i].g == want.pixels[i].g &&
               got->pixels[i].b == want.pixels[i].b;
    EXPECT(same);
    if (r.assets.heads_cat_hi) {
        const goc::assets::Sprite* hi = paper.photo(who->id + 1, true);
        EXPECT(hi != nullptr && hi->w == 80 && hi->h == 80);
    }
    // No grid behind a lead that does not own one: the casualties staged on
    // the digest leave the front page's pixels as they were.
    goc::core::NewsDigest d;
    const auto lead = paper.front_page_lead(d);
    EXPECT(lead.grid_seeds.empty());
    goc::present::Framebuffer a, b;
    a.w = b.w = 640;
    a.h = b.h = 480;
    a.px.assign(640u * 480u, goc::assets::Rgba{1, 2, 3, 255});
    b.px = a.px;
    paper.draw(a, 0, d);
    for (const auto& e : all) {
        if (d.dead_faces.size() >= 8) break;
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 0)
            d.dead_faces.push_back(e.id);
    }
    paper.draw(b, 0, d);
    bool equal = true;
    for (std::size_t i = 0; equal && i < a.px.size(); ++i)
        equal = a.px[i].r == b.px[i].r && a.px[i].g == b.px[i].g &&
                a.px[i].b == b.px[i].b;
    EXPECT(equal);
}
