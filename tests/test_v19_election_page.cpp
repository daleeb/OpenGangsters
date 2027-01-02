// Player report on 1.8: "Election campaign screen doesn't show". The lawyer's fourth report (tab 722, 0x6C91A0) lit its
// tab and drew nothing; now it shows who stands for mayor and the share of the city each of them has, on both pages.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/election.h"
#include "core/sim/news_digest.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "game/playing_tables.h"
#include "game/ui/book/court_page.h"
#include "game/ui/book/election_report.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/newspaper.h"
#include "game/ui/page_space.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"
#include "rev3_rig.h"
#include "test_framework.h"
#include "util/png.h"

namespace {

using goc::core::EntityKind;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using rev3::BookRig;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;

constexpr const char* kSkip = "  (no install - skip)";
constexpr int kSizes[3][2] = {{640, 480}, {800, 600}, {1600, 1200}};

bool give_lawyer(BookRig& r) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h && all[i].raw_tag == 29) {
            r.ent(i).raw_tag = 27;
            gangs[static_cast<std::size_t>(h)].attorney_index1 = static_cast<std::uint32_t>(i) + 1;
            return true;
        }
    return false;
}

// Where the pictures of the pages go, when somebody wants to look at them.
std::string picture_folder() {
#ifdef _WIN32
    char buf[512]{};
    std::size_t n = 0;
    return getenv_s(&n, buf, sizeof(buf), "GOC_V19_PICTURES") == 0 && n != 0 ? buf : "";
#else
    const char* dir = std::getenv("GOC_V19_PICTURES");
    return dir ? dir : "";
#endif
}

// A lawyer, a race in its first week, the gangs `stand` in it, the lawyer's page open beside the map.
bool race(BookRig& r, const std::vector<int>& stand) {
    if (!r.load() || !give_lawyer(r)) return false;
    r.world.debug_election_begin_race();
    for (const int g : stand)
        if (!goc::core::election::add_participant(r.world.politics(), g)) return false;
    (void)r.world.election_poll();
    r.st.left_mode = BookLeft::Gang;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map, true);
    return true;
}

// The book on a screen of one size, drawn and pressed as the player does it.
struct Desk {
    BookRig& r;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    Desk(BookRig& rig, int w, int h) : r(rig) {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), goc::assets::Rgba{1, 2, 3, 255});
    }
    template <typename Page>
    bool press(const Page& page, int id) {
        ui::WidgetList wl;
        page.layout(ui::page_space(fb.w, fb.h), wl);
        const ui::Widget* w = rev3::find_widget(wl, id);
        if (!w || !w->live) return false;
        goc::game::FrameContext fc{fb, cam, 1, sel};   // the whole click chain, as for the player's own click
        return r.screen->click(fc, static_cast<float>(w->rect.x + w->rect.w / 2),
                               static_cast<float>(w->rect.y + w->rect.h / 2));
    }
    const std::vector<goc::assets::Rgba>& draw() {
        goc::game::FrameContext fc{fb, cam, 1, sel};
        r.st.map_dirty = true;
        r.screen->draw(fc);
        r.screen->draw(fc);
        return fb.px;
    }
    void picture(const char* name) {
        const std::string dir = picture_folder();
        if (dir.empty()) return;
        draw();
        std::vector<std::uint8_t> rgba;
        for (const auto& p : fb.px) rgba.insert(rgba.end(), {p.r, p.g, p.b, std::uint8_t{255}});
        const auto file = std::filesystem::path(dir) / (std::string(name) + "_" + std::to_string(fb.w) + ".png");
        EXPECT(goc::util::write_png_rgba(file.string(), fb.w, fb.h, rgba));
    }
};

bool same(const goc::assets::Rgba& a, const goc::assets::Rgba& b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

// How much of a box differs between two pictures, percent.
int changed(const std::vector<goc::assets::Rgba>& a, const std::vector<goc::assets::Rgba>& b, int width, int x, int y,
            int w, int h) {
    int n = 0;
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i) {
            const auto k = static_cast<std::size_t>(j) * static_cast<std::size_t>(width) + static_cast<std::size_t>(i);
            n += !same(a[k], b[k]);
        }
    return 100 * n / (w * h);
}

}  // namespace

// 0x5E8D70 -> 0x6C91A0 -> setMode(0, 8); the tab again, or the page's corner (145), closes it: 0x6C7A90 case 3,
// setMode(0, 2). Two officials on the left page, the gangs on the right.
GOC_TEST(v19_election_the_campaign_report_fills_both_pages) {
    for (const auto& [w, h] : kSizes) {
        BookRig r("v19_election");
        if (!race(r, {2, 0, 3, 1})) { std::puts(kSkip); return; }
        Desk d(r, w, h);
        const ui::PageSpace ps = ui::page_space(w, h);
        // What the two pages are without the report: the lawyer's page, and right page 8 with nothing on it.
        r.st.right_mode = BookRight::Court;
        const auto bare = d.draw();
        r.st.right_mode = BookRight::Map;

        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
        EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepElection));
        EXPECT(r.st.left_mode == BookLeft::Lawyer);
        EXPECT(r.st.right_mode == BookRight::Court);
        EXPECT_EQ(book::election_rows(r.bx()).size(), 6u);
        const auto full = d.draw();
        d.picture("election");
        for (int i = 0; i < book::kElectionPlaces; ++i) {
            const book::ElectionPlace& at = book::kElectionPlace[i];
            const int face = changed(bare, full, w, ps.BX(at.portrait), ps.BY(at.portrait), ps.W(64), ps.W(64));
            const int share = changed(bare, full, w, ps.BX(at.share), ps.BY(at.share), ps.W(64), ps.W(11));
            const int name = changed(bare, full, w, ps.BX(at.name), ps.BY(at.name), ps.W(120), ps.W(11));
            std::printf("  %dx%d place %d: face %d %%, share %d %%, name %d %%\n", w, h, i + 1, face, share, name);
            EXPECT(face > 50);
            EXPECT(share > 5);
            EXPECT(name > 5);
        }
        // A place nobody has stays empty.
        r.world.politics().race_extras[3] = -1;
        const auto five = d.draw();
        const ui::B& sixth = book::kElectionPlace[5].portrait;
        EXPECT_EQ(changed(bare, five, w, ps.BX(sixth), ps.BY(sixth), ps.W(64), ps.W(64)), 0);

        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
        EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
        EXPECT(r.st.right_mode == BookRight::Map);

        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
        EXPECT(r.st.right_mode == BookRight::Court);
        EXPECT(d.press(r.screen->court, book::kMwCornerId));
        EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
        EXPECT(r.st.right_mode == BookRight::Map);
    }
}

// 0x6C9560: "Mayor %s" / "Judge %s" with the surname in ink 101, a boss "'%s' %s" in his gang's ink. The shares are the
// ones the race record holds (0x4BC1C0): looking at the report counts nothing.
GOC_TEST(v19_election_the_candidates_have_their_names_inks_and_shares) {
    BookRig r("v19_election_names");
    if (!race(r, {2, 0})) { std::puts(kSkip); return; }
    auto& pol = r.world.politics();
    const auto& all = r.world.entities().all();
    EXPECT(pol.principal_a_is_mayor);
    EXPECT_EQ(pol.principal_a_index1, 0u);   // the city's first mayor has no entity
    std::int32_t sum = 0;
    for (const auto t : pol.tallies) sum += t;
    EXPECT_EQ(sum, 100);
    const std::int32_t stored[4] = {41, 7, 33, 19};
    for (std::size_t i = 0; i < 4; ++i) pol.tallies[i] = stored[i];

    Desk d(r, 800, 600);
    EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
    (void)d.draw();
    const auto rows = book::election_rows(r.bx());
    EXPECT_EQ(rows.size(), 4u);
    if (rows.size() != 4) return;
    for (std::size_t i = 0; i < 4; ++i) {
        std::printf("  %d: %s, %d %%\n", rows[i].place, rows[i].name.c_str(), rows[i].share);
        EXPECT_EQ(rows[i].place, static_cast<int>(i) + 1);
        EXPECT_EQ(rows[i].share, stored[i]);
        EXPECT_EQ(pol.tallies[i], stored[i]);
    }
    const goc::assets::Rgba ink101 = (*r.assets.pal)[101];
    std::string first, sur;
    EXPECT(r.world.official_name(goc::core::World::kOfficialMayor, first, sur));
    EXPECT(!sur.empty());
    EXPECT(rows[0].name == "Mayor " + sur);
    EXPECT(same(rows[0].ink, ink101));
    goc::core::PersonName judge;
    EXPECT(goc::core::person_name_parts(goc::game::playing_names(r.world, r.assets), all[pol.principal_b_index1 - 1],
                                        judge));
    EXPECT(rows[1].name == "Judge " + judge.sur);
    EXPECT(same(rows[1].ink, ink101));
    for (const auto& [row, g] : {std::pair{2, 2}, {3, 0}}) {
        std::string fore, nick, last;
        EXPECT(r.world.command_name_triple(static_cast<std::size_t>(g), r.world.designated_boss_index1(static_cast<std::size_t>(g)),
                                           fore, nick, last));
        const auto& e = rows[static_cast<std::size_t>(row)];
        EXPECT(e.name == "'" + nick + "' " + last);
        EXPECT(same(e.ink, goc::present::gang_text_colour_row(goc::game::gang_colour_row(r.world, g))));
        EXPECT_EQ(e.ent + 1, static_cast<std::size_t>(r.world.designated_boss_index1(static_cast<std::size_t>(g))));
    }
}

// In the week after election day the record still holds the two who stood (0x4BD310 empties it a week later): the
// beaten mayor under his own name, not under the winner's, who sits in City Hall already.
GOC_TEST(v19_election_the_week_of_the_result_shows_the_beaten_mayor) {
    BookRig r("v19_election_result");
    if (!race(r, {})) { std::puts(kSkip); return; }
    auto& pol = r.world.politics();
    const auto before = book::election_rows(r.bx());
    EXPECT_EQ(before.size(), 2u);
    pol.tallies.fill(0);
    pol.tallies[0] = 10;
    pol.tallies[1] = 90;
    pol.race_phase = 6;
    r.world.debug_election_resolve();
    EXPECT_EQ(pol.mayor_person_index1, pol.principal_b_index1);
    const auto after = book::election_rows(r.bx());
    EXPECT_EQ(after.size(), 2u);
    if (before.size() != 2 || after.size() != 2) return;
    std::printf("  %s %d %%, %s %d %%\n", after[0].name.c_str(), after[0].share, after[1].name.c_str(), after[1].share);
    EXPECT(after[0].name == before[0].name);
    EXPECT(after[1].name == before[1].name);
    EXPECT(after[0].name.substr(6) != after[1].name.substr(6));
    EXPECT_EQ(after[1].share, 90);
}

// Every way out of the report: another tab, the Orders column, another page and back, the lawyer's death, the end of
// the race. None of them leaves right page 8 standing without a report on it.
GOC_TEST(v19_election_the_report_closes_cleanly) {
    BookRig r("v19_election_close");
    if (!race(r, {0, 1})) { std::puts(kSkip); return; }
    Desk d(r, 640, 480);
    const auto open = [&] {
        r.st.left_mode = BookLeft::Gang;
        book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map, true);
        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
        EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepElection));
        EXPECT(r.st.right_mode == BookRight::Court);
        (void)d.draw();
    };
    // Most Wanted takes the same page; its cards come, the candidates go.
    open();
    EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepMostWanted));
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepMostWanted));
    EXPECT(r.st.right_mode == BookRight::Court);
    EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepElection));
    EXPECT(r.st.right_mode == BookRight::Court);
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)   // one crime of the player's, or the Crimes tab is grey
        if (all[i].kind == EntityKind::Person && all[i].gang == r.human() && all[i].raw_tag == 29) {
            r.world.orders().log_order_result(i, all[i], goc::core::OrderKind::TorchBusiness, 1, 1,
                                              goc::core::kResultCompleted, {}, 0, nullptr, 0);
            break;
        }
    // A report of the left page alone (0x5E9239 closes the open one first) has the map beside it, from either of them.
    for (const int from : {static_cast<int>(book::kLawRepElection), static_cast<int>(book::kLawRepMostWanted)}) {
        open();
        if (from != book::kLawRepElection) EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + from));
        EXPECT_EQ(r.st.law_report, from);
        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepCrimes));
        EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepCrimes));
        EXPECT(r.st.right_mode == BookRight::Map);
    }
    // The Orders column.
    open();
    EXPECT(d.press(r.screen->lawyer, book::kLawTogOrdersId));
    EXPECT(r.st.law_orders);
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
    EXPECT(r.st.right_mode == BookRight::Map);
    r.st.law_orders = false;
    // To the newspaper and back: the lawyer's page with the map, no report (0x414BA0 @0x4152EE).
    open();
    book::set_pages(r.st, r.confirm, BookLeft::News, BookRight::Blank);
    book::set_pages(r.st, r.confirm, BookLeft::Restore, BookRight::Restore);
    EXPECT(r.st.left_mode == BookLeft::Lawyer);
    EXPECT(r.st.right_mode == BookRight::Map);
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
    // The race is over: nothing to show.
    open();
    r.world.politics().race_phase = 0;
    (void)d.draw();
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
    EXPECT(r.st.right_mode == BookRight::Map);
    r.world.politics().race_phase = 2;
    // No lawyer, no reports but the Most Wanted (0x600940).
    open();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    gangs[static_cast<std::size_t>(r.human())].attorney_index1 = 0;
    (void)d.draw();
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepMostWanted));
    EXPECT(r.st.right_mode == BookRight::Court);
}

// The other thing "the campaign screen" can mean: the Launch campaign card. It opens from the Orders column, its
// Confirm puts the gang into the race, and the report then has the gang in it.
GOC_TEST(v19_election_the_launch_campaign_card_opens_and_enters_the_race) {
    for (const auto& [w, h] : kSizes) {
        BookRig r("v19_election_launch");
        if (!race(r, {})) { std::puts(kSkip); return; }
        const auto human = static_cast<std::size_t>(r.human());
        auto& grid = const_cast<goc::core::CityGrid&>(*r.world.grid());
        int n = 0;
        for (std::uint32_t y = 0; y < grid.height(); ++y)
            for (std::uint32_t x = 0; x < grid.width() && n < 150; ++x, ++n) (*grid.block_claims_mutable(x, y))[human] = 1;
        r.world.debug_set_gang_cash(human, 1000000);
        Desk d(r, w, h);
        EXPECT(d.press(r.screen->lawyer, book::kLawTogOrdersId));
        const auto plain = d.draw();
        EXPECT(d.press(r.screen->lawyer, book::kLawOrderId0 + 3));
        EXPECT_EQ(r.st.law_order, 3);
        const ui::PageSpace ps = ui::page_space(w, h);
        const auto card = d.draw();
        d.picture("launch_campaign");
        EXPECT(changed(plain, card, w, ps.BX(ui::kBJobCard), ps.BY(ui::kBJobCard), ps.W(150), ps.W(100)) > 50);
        EXPECT(d.press(r.screen->lawyer, book::kLawConfirmId));
        EXPECT(r.world.politics().campaigning[human]);
        EXPECT_EQ(goc::core::election::slot_of(r.world.politics(), static_cast<int>(human)), 3);
        EXPECT(d.press(r.screen->lawyer, book::kLawTogReportsId));
        EXPECT(d.press(r.screen->lawyer, book::kLawReportId0 + book::kLawRepElection));
        const auto rows = book::election_rows(r.bx());
        EXPECT_EQ(rows.size(), 3u);
        if (rows.size() == 3)
            EXPECT_EQ(rows[2].ent + 1, static_cast<std::size_t>(r.world.designated_boss_index1(human)));
    }
}

// The original has six places and four gangs. With eight of them in the race the two officials keep theirs, the player's
// own gang keeps one, and the three others go to the largest shares, in the order in which they entered.
GOC_TEST(v19_election_eight_gangs_share_the_four_places) {
    BookRig r("v19_election_eight");
    if (!r.assets_ok) { std::puts(kSkip); return; }
    const auto game = std::make_shared<const goc::core::CustomGame>(
        goc::core::CustomGame{goctest::rules_with({{goc::core::Rule::Gangs, 8}}), {}});
    EXPECT(r.session->generate_scene(20261210u, 1, 1, "", nullptr, game));
    auto& w = r.world;
    auto& pol = w.politics();
    w.debug_election_begin_race();
    const int own = r.human();
    std::vector<int> order;
    for (int g = 7; g >= 0; --g) order.push_back(g);
    for (const int g : order) EXPECT(goc::core::election::add_participant(pol, g));
    // Slot 3 is gang 7 and so on; the player's own gang has nothing at all.
    const std::int32_t shares[8] = {5, 21, 3, 17, 2, 19, 11, 1};
    for (std::size_t i = 0; i < 8; ++i)
        pol.tallies[i + 2] = order[i] == own ? 0 : shares[i];
    const auto rows = book::election_rows(r.bx());
    EXPECT_EQ(rows.size(), 6u);
    if (rows.size() != 6) return;
    std::vector<int> shown;
    for (std::size_t i = 2; i < 6; ++i) {
        const int g = w.election_slot_gang(rows[i].slot);
        std::printf("  place %d: slot %d, gang %d, %d %%, %s\n", rows[i].place, rows[i].slot, g, rows[i].share,
                    rows[i].name.c_str());
        EXPECT_EQ(rows[i].place, static_cast<int>(i) + 1);
        EXPECT(rows[i].slot > rows[i - 1].slot);
        shown.push_back(g);
    }
    EXPECT(std::count(shown.begin(), shown.end(), own) == 1);
    for (const int g : order) {
        if (g == own || std::count(shown.begin(), shown.end(), g) != 0) continue;
        for (const int s : shown)
            if (s != own)
                EXPECT(pol.tallies[static_cast<std::size_t>(goc::core::election::slot_of(pol, g) - 1)] <=
                       pol.tallies[static_cast<std::size_t>(goc::core::election::slot_of(pol, s) - 1)]);
    }
}

// The original keeps the shares in the saved game (0x4BBD30 @0x4BBD85). Ours dropped them, so the report would have
// shown nought percent for all after a load. A save without them (1.8 and older) counts them when it is loaded.
GOC_TEST(v19_election_the_shares_are_in_the_saved_game) {
    BookRig r("v19_election_save");
    if (!race(r, {2, 0})) { std::puts(kSkip); return; }
    auto& pol = r.world.politics();
    const auto counted = pol.tallies;
    EXPECT(counted[0] > 0);
    const std::string file = goctest::temp_fixture("goc_v19_election");
    const std::int32_t stored[4] = {41, 7, 33, 19};
    for (std::size_t i = 0; i < 4; ++i) pol.tallies[i] = stored[i];
    EXPECT(goc::core::save_world_state(r.world, "Scene1", file));
    BookRig b("v19_election_save_b");
    EXPECT(b.load());
    EXPECT(goc::core::load_world_state(b.world, "Scene1", file));
    EXPECT(b.world.politics().tallies == pol.tallies);
    EXPECT_EQ(static_cast<int>(b.world.politics().race_phase), static_cast<int>(pol.race_phase));
    pol.tallies.fill(0);   // as 1.8 wrote it
    EXPECT(goc::core::save_world_state(r.world, "Scene1", file));
    EXPECT(goc::core::load_world_state(b.world, "Scene1", file));
    EXPECT(b.world.politics().tallies == counted);
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

// The paper on the race, 0x599780. Place 1 of the record is City Hall's man, and the city's first mayor is one of the
// candidates like any other, though he has no record of his own in our list of people. He was left out: no poll when
// he led or came second, and "NEW MAYOR IN OFFICE!" without a name when he won again.
GOC_TEST(v19_election_the_paper_knows_the_citys_first_mayor) {
    const auto capitals = [](std::string s) {
        for (char& ch : s)
            if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
        return s;
    };
    const auto says = [](const std::vector<std::string>& page, const std::string& line) {
        return std::find(page.begin(), page.end(), line) != page.end();
    };
    BookRig r("v19_election_paper");
    if (!race(r, {2})) { std::puts(kSkip); return; }
    goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
    auto& pol = r.world.politics();
    EXPECT(pol.principal_a_is_mayor && pol.mayor_person_index1 == 0);
    const std::string mayor = r.world.city_hall_name(), judge = r.world.news_person_name(pol.principal_b_index1);
    EXPECT(!mayor.empty() && !judge.empty() && mayor != judge);
    // The same man as on the lawyer's page.
    const auto rows = book::election_rows(r.bx());
    EXPECT(!rows.empty() && mayor.ends_with(" " + rows.front().name.substr(6)));
    const auto poll = [&](int a, int b, const std::string& line) {
        pol.tallies.fill(0);
        pol.tallies[0] = a;
        pol.tallies[1] = b;
        pol.tallies[2] = 100 - a - b;
        const auto page = paper.section_stories(6, goc::core::NewsDigest{});
        EXPECT(says(page, line));
        EXPECT(!page.empty() && page.front() == line);
    };
    poll(57, 35, mayor + " 22 points ahead of " + judge + " in recent poll");
    poll(35, 57, judge + " 22 points ahead of " + mayor + " in recent poll");
    poll(45, 45, mayor + " level with " + judge);

    // Three elections: the first mayor holds, the judge beats him, the judge holds.
    const auto election = [&](int a, int b) {
        if (pol.race_phase != 1) {
            pol.race_phase = 0;
            pol.principal_a_index1 = pol.principal_b_index1 = 0;
            pol.principal_a_is_mayor = false;
            pol.race_extras.fill(-1);
            r.world.debug_election_begin_race();
        }
        goc::core::NewsDigestFeed feed;
        feed.rebase(r.world);
        pol.tallies.fill(0);
        pol.tallies[0] = a;
        pol.tallies[1] = b;
        pol.race_phase = 6;
        r.world.debug_election_resolve();
        pol.race_active = false;
        feed.rollover(r.world);
        return feed.digest();
    };
    auto d = election(90, 10);
    EXPECT_EQ(pol.mayor_person_index1, 0u);
    EXPECT_EQ(d.election_result, 2);
    EXPECT(says(paper.section_stories(6, d), "The mayor " + mayor + " has been re-elected!"));
    auto lead = paper.front_page_lead(d);
    EXPECT(lead.headline == "MAYOR RE-ELECTED!");
    EXPECT(lead.body == capitals(mayor) + " ENTERS OFFICE FOR FURTHER TERM!");
    EXPECT(lead.embedded_mayor);

    d = election(10, 90);
    EXPECT(pol.mayor_person_index1 != 0);
    EXPECT_EQ(d.election_result, 3);
    const std::string next = r.world.news_person_name(pol.mayor_person_index1);
    EXPECT(next != mayor && r.world.city_hall_name() == next);
    EXPECT(says(paper.section_stories(6, d),
                "The new mayor, " + next + ", was sworn in to office this week, in a ceremony held at the City Hall"));
    lead = paper.front_page_lead(d);
    EXPECT(lead.headline == "NEW MAYOR IN OFFICE!");
    EXPECT(lead.body == capitals(next) + " ELECTED IN SENSATIONAL VICTORY!");
    EXPECT_EQ(lead.photo_index1, pol.mayor_person_index1);

    d = election(90, 10);
    EXPECT_EQ(d.election_result, 2);
    EXPECT(says(paper.section_stories(6, d), "The mayor " + next + " has been re-elected!"));
    lead = paper.front_page_lead(d);
    EXPECT(lead.headline == "MAYOR RE-ELECTED!");
    EXPECT(lead.body == capitals(next) + " ENTERS OFFICE FOR FURTHER TERM!");
    EXPECT_EQ(lead.photo_index1, pol.mayor_person_index1);
}
