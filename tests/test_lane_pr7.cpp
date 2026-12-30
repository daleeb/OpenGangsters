// (player report 7, OpenGangsters 1.2): the planning book at weeks 3-5.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "game/frame_context.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace bk = goc::game::ui::book;

namespace {

bool pr7_env(const char* name) {
#if defined(_MSC_VER)
    char buf[16];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len > 1;
#else
    return std::getenv(name) != nullptr;
#endif
}

// An active player's planning screen, as deep49's play books it: the pool hoods go to
// the lieutenants (week 0), then every hood on a team extorts the next free shop.
int pr7_plan(goc::core::World& w, int g, int& refused, int& first_rc) {
    if (w.week() == 0) {
        const std::vector<std::size_t> lts = goc::game::gang_roster(w);
        const std::vector<std::size_t> pool = bk::pool_hoods(w);
        for (std::size_t k = 0; k < pool.size() && !lts.empty(); ++k)
            (void)w.assign_to_team(pool[k], lts[k % lts.size()]);
    }
    const auto& all = w.entities().all();
    std::vector<const goc::core::Cell*> free_shops;
    for (const auto& c : w.grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.racket_gang < 0 && c.runner_gang < 0 && !c.premises)
            free_shops.push_back(&c);
    const int hq_c = w.gangs()[static_cast<std::size_t>(g)].hq_col;
    const int hq_r = w.gangs()[static_cast<std::size_t>(g)].hq_row;
    std::sort(free_shops.begin(), free_shops.end(), [&](const auto* a, const auto* b) {
        return std::abs(a->fine_col - hq_c) + std::abs(a->fine_row - hq_r) <
               std::abs(b->fine_col - hq_c) + std::abs(b->fine_row - hq_r);
    });
    std::size_t next = 0;
    int booked = 0;
    refused = 0;
    first_rc = 0;
    const auto fw = static_cast<std::uint16_t>(w.grid()->fine_width());
    const auto fh = static_cast<std::uint16_t>(w.grid()->fine_height());
    for (std::size_t i = 0; i < all.size() && next < free_shops.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang != g || !e.on_map() ||
            e.raw_tag != 29 || e.source_section == 15 || e.crew_leader_index1 == 0)
            continue;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::ExtortBusiness;
        o.dest_col = free_shops[next]->fine_col;
        o.dest_row = free_shops[next]->fine_row;
        o.area.resize(fw, fh);
        o.area.set(o.dest_col, o.dest_row);
        ++next;
        const int rc = w.plan_assign(static_cast<std::size_t>(g), i, o);
        if (rc == goc::core::kRefusalNone) {
            ++booked;
        } else {
            ++refused;
            if (first_rc == 0) first_rc = rc;
        }
    }
    return booked;
}

}  // namespace

// The probe (GOC_PR7_PROBE=1): stock scenarios and generated cities through week 6 with an
// active human gang; one line per planning screen.
GOC_TEST(pr7_probe_planning_book_weeks_3_to_6) {
    if (!pr7_env("GOC_PR7_PROBE")) {
        goctest::skip("  (skipped: set GOC_PR7_PROBE=1)");
        return;
    }
    std::vector<std::string> picks;
    {
        // GOC_PR7_PICKS: a comma list of picks (SceneN / new:SEED); default Scene1.
        char buf[512] = {};
        std::size_t len = 0;
#if defined(_MSC_VER)
        if (getenv_s(&len, buf, sizeof(buf), "GOC_PR7_PICKS") != 0) len = 0;
#else
        if (const char* v = std::getenv("GOC_PR7_PICKS")) {
            std::snprintf(buf, sizeof(buf), "%s", v);
            len = 1;
        }
#endif
        std::string all = len > 0 ? std::string(buf) : std::string("Scene1");
        std::size_t at = 0;
        while (at <= all.size()) {
            const std::size_t c = all.find(',', at);
            const std::string one = all.substr(at, c == std::string::npos ? std::string::npos : c - at);
            if (!one.empty()) picks.push_back(one);
            if (c == std::string::npos) break;
            at = c + 1;
        }
    }
    for (const std::string& pick : picks) {
        std::string tag = "pr7_probe_" + pick;
        std::replace(tag.begin(), tag.end(), ':', '_');
        rev3::BookRig r(tag.c_str());
        if (!r.assets_ok) return;
        bool ok = false;
        if (pick.rfind("new:", 0) == 0)
            ok = r.session->start_pick(pick, 1, 1, "L. T").started;
        else
            ok = r.session->load_scene(pick);
        if (!ok || !r.world.grid()) {
            std::printf("  %s: no start\n", pick.c_str());
            continue;
        }
        goc::core::World& w = r.world;
        w.set_planning_enabled(true);
        w.enter_planning();
        const int g = r.human();
        int guard = 0;
        while (w.outcome() == goc::core::Outcome::None && w.week() < 7 && ++guard < 400000) {
            if (!w.planning()) {
                w.advance(0.25);
                continue;
            }
            r.st.open = true;
            bk::rebuild_roster(r.st, w);
            int lts = 0, lts_alive = 0, lts_custody = 0, hoods = 0, hoods_on_team = 0;
            const auto& all = w.entities().all();
            for (const goc::core::Entity& e : all) {
                if (e.kind != goc::core::EntityKind::Person || e.gang != g) continue;
                if (e.raw_tag == 28) {
                    ++lts;
                    lts_alive += e.alive;
                    lts_custody += e.custody;
                }
                if (e.raw_tag == 29 && e.alive) {
                    ++hoods;
                    hoods_on_team += e.crew_leader_index1 != 0;
                }
            }
            int refused = 0, first_rc = 0;
            const int booked = pr7_plan(w, g, refused, first_rc);
            std::printf("  %-8s wk %u: tabs %zu | lt %d alive %d custody %d | hoods %d team %d "
                        "pool %zu | booked %d refused %d (rc %d) | active %d\n",
                        pick.c_str(), w.week(), r.st.roster.size(), lts, lts_alive, lts_custody,
                        hoods, hoods_on_team, bk::pool_hoods(w).size(), booked, refused, first_rc,
                        static_cast<int>(w.gangs()[static_cast<std::size_t>(g)].active));
            w.begin_working_week();
            w.scheduler().set_speed_level(4);
        }
        std::printf("  %-8s end wk %u outcome %d\n", pick.c_str(), w.week(),
                    static_cast<int>(w.outcome()));
    }
}

// ---- a lieutenant's man's sheet shows his skills ----------------------

namespace {

struct Pr7Book {
    rev3::BookRig r{"pr7_book"};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    bool ok = false;
    Pr7Book(int w, int h) {
        ok = r.load() && r.assets.pal && !r.st.roster.empty();
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    }
    void draw(std::uint32_t now) {
        r.st.clock_ms = now;
        r.screen->set_pointer(5.0f, static_cast<float>(fb.h - 10));
        r.screen->draw(fc);
    }
};

void pr7_set_skills(goc::core::Entity& e, std::uint8_t v) {
    e.intelligence = v;
    e.organisation = v;
    e.business = v;
    e.firearms = v;
    e.intimidation = v;
    e.stealth = v;
    for (auto& s : e.skills_aux) s = v;
}

std::size_t pr7_diff(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g || a.px[i].b != b.px[i].b) ++n;
    return n;
}

}  // namespace

// 0x46FD00 (the row's sheet flag +32): the hood sheet of a lieutenant's man draws the
// 11 skill labels (records +304 + 24i via 0x407EB9) and his half-star rows (the row's bytes
// +37..+47, 0x5FF5E0) - the same rows as the lieutenant's own skill sheet. OpenGangsters 1.2
// drew the sheet without them (fixed in 1.3 by f8156ea6, GH#1); this pins it on both rungs.
GOC_TEST(pr7_lieutenants_man_sheet_shows_his_skills) {
    for (const int w : {640, 1024}) {
        Pr7Book t(w, w == 640 ? 480 : 768);
        if (!t.ok) {
            std::puts("  SKIP: no assets / scene");
            return;
        }
        const std::size_t lead = t.r.st.roster[0];
        const std::vector<std::size_t> pool = bk::pool_hoods(t.r.world);
        if (pool.empty()) {
            std::puts("  SKIP: no pool hood");
            return;
        }
        const std::size_t man = pool[0];
        t.r.ent(man).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
        t.r.ent(man).head_index1 = 0;
        t.r.st.roster_sel = 0;
        t.r.st.left_mode = goc::game::ui::BookLeft::Gang;
        t.r.st.right_mode = goc::game::ui::BookRight::Map;
        t.r.st.book_open = false;
        t.r.st.show_skills = false;
        t.r.st.report_tab = -1;
        t.r.st.team_sel = man;
        pr7_set_skills(t.r.ent(man), 0);
        t.draw(60000);
        t.draw(60100);
        const goc::present::Framebuffer lo = t.fb;
        pr7_set_skills(t.r.ent(man), 255);
        t.draw(60200);
        const goc::present::Framebuffer hi = t.fb;
        // Every row moves from one half star to ten: well over a few pixels.
        const std::size_t nd = pr7_diff(lo, hi);
        std::printf("    rung %d: %zu px move with the man's skills\n", w, nd);
        EXPECT(nd > 200);
        // Control: with no man picked the list shows and his skills draw nowhere.
        t.r.st.team_sel = SIZE_MAX;
        pr7_set_skills(t.r.ent(man), 0);
        t.draw(60300);
        const goc::present::Framebuffer c0 = t.fb;
        pr7_set_skills(t.r.ent(man), 255);
        t.draw(60400);
        EXPECT_EQ(pr7_diff(c0, t.fb), static_cast<std::size_t>(0));
    }
}

// ---- the lone lieutenant's conviction ------------------------------

namespace {

// Stages a court case against entity `lt` (gang g) that the next weekly justice pass decides
// guilty: held in custody, a crime in court with a full jury, a hostile bench and D.A.
// (0x484670 sums the jurors' and the D.A.'s +0x18 hostility). False = no court staff.
bool pr7_stage_conviction(goc::core::World& w, std::size_t lt, int g) {
    auto& all = w.entities_mutable().all_mutable();
    std::size_t judge = SIZE_MAX, da = SIZE_MAX;
    std::vector<std::uint32_t> jurors;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang >= 0) continue;
        if (e.raw_tag == 21 && judge == SIZE_MAX) judge = i;
        else if (e.raw_tag == 22 && da == SIZE_MAX) da = i;
    }
    // The jury is 12 keepers' cells (0x723FC0 case 4's pool city+0x27C).
    w.justice().set_grid(w.grid());
    for (const std::uint32_t ref : w.justice().juror_pool())
        if (jurors.size() < 12) jurors.push_back(ref);
    if (judge == SIZE_MAX || da == SIZE_MAX || jurors.size() < 12) return false;
    const auto gi = static_cast<std::size_t>(g);
    for (const std::uint32_t j1 : jurors)
        const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()[j1 - 1].occ_hostility[gi] = 255;
    all[da].attitude_hostility[gi] = 255;
    all[da].stealth = 255;
    goc::core::Entity& l = all[lt];
    l.custody = true;
    l.arrested = true;
    l.wanted = true;
    l.loyalty = 250;   // he does not talk
    goc::core::CrimeEvent c;
    c.serial = 90001;
    c.order_type = 0x1A;
    c.owner = 0;
    c.state = goc::core::CrimeState::InCourt;
    c.gang = g;
    c.suspicion = 0;
    c.grace = 5;
    c.suspects = {static_cast<std::uint32_t>(lt) + 1};
    c.judge_index1 = static_cast<std::uint32_t>(judge) + 1;
    c.attorney_index1 = static_cast<std::uint32_t>(da) + 1;
    c.jurors = jurors;
    w.justice().crimes_mutable().push_back(c);
    goc::core::CourtCase cc;
    cc.state = 1;
    cc.timer = 1;
    cc.crime_serial = 90001;
    w.justice().court_cases_mutable().push_back(cc);
    return true;
}

}  // namespace

namespace {

// The lone lieutenant of a generated city (0x6CC190: the boss, one 0x284 on +0xFC, his
// hoods) with every pool hood on his team, then `stage` (custody / a court case) and one
// working week to the next planning screen; the book's state there and its way back.
void pr7_lone_lieutenant_lost(const char* tag, bool convict) {
    rev3::BookRig r(tag);
    if (!r.assets_ok || !r.session->start_pick("new:4401", 1, 1, "L. T").started ||
        !r.world.grid()) {
        std::puts("  SKIP: no assets / city");
        return;
    }
    goc::core::World& w = r.world;
    w.set_planning_enabled(true);
    w.enter_planning();
    const int g = r.human();
    bk::rebuild_roster(r.st, w);
    EXPECT_EQ(r.st.roster.size(), static_cast<std::size_t>(1));   // 0x6CC190: one lieutenant
    if (r.st.roster.size() != 1) return;
    const std::size_t lt = r.st.roster[0];
    const std::vector<std::size_t> pool0 = bk::pool_hoods(w);
    for (const std::size_t h : pool0) (void)w.assign_to_team(h, lt);
    EXPECT(!pool0.empty());
    EXPECT(bk::pool_hoods(w).empty());
    std::vector<std::size_t> team;
    for (std::size_t i = 0; i < w.entities().all().size(); ++i)
        if (w.entities().all()[i].crew_leader_index1 == static_cast<std::uint32_t>(lt) + 1)
            team.push_back(i);
    EXPECT(!team.empty());
    if (convict) {
        if (!pr7_stage_conviction(w, lt, g)) {
            std::puts("  SKIP: no judge / D.A. / jury in the city");
            return;
        }
    } else {
        goc::core::Entity& l = w.entities_mutable().all_mutable()[lt];
        l.custody = true;   // held at the station when the week ends (+0x84 & 0x80)
        l.arrested = true;
    }
    w.begin_working_week();
    int guard = 0;
    while (!w.planning() && ++guard < 400000) w.advance(0.25);
    EXPECT(w.planning());
    EXPECT_EQ(w.week(), 1u);
    const goc::core::Entity& lost = w.entities().all()[lt];
    if (convict) EXPECT(lost.convicted);
    else EXPECT_EQ(static_cast<int>(lost.raw_tag), 29);   // re-made a hood (@0x48F3AA)
    bk::rebuild_roster(r.st, w);
    std::printf("    week %u: tabs %zu, pool %zu, team %zu\n", w.week(), r.st.roster.size(),
                bk::pool_hoods(w).size(), team.size());
    // The planning book has no tab: nothing on the gang page, no orders, no reports
    // (0x46FD00, 0x5E6C20).
    EXPECT(r.st.roster.empty());
    // His men are free hoods of the gang, in the Hoods register.
    const std::vector<std::size_t> pool1 = bk::pool_hoods(w);
    for (const std::size_t m : team) {
        if (!w.entities().all()[m].alive || w.entities().all()[m].custody) continue;
        EXPECT(std::find(pool1.begin(), pool1.end(), m) != pool1.end());
    }
    EXPECT(!pool1.empty());
    if (pool1.empty()) return;
    // The book's way back, as the app wires it: the gang page's Hoods bookmark 739 is live
    // (state 2 only on an empty register, 0x5E6C20) and opens the register (right 5); Promote
    // (157) on a free hood there runs the promote verb (0x5EDA60 -> 0x67DC90, appended to
    // +0xFC @0x67DD7B), and the page has a tab again.
    r.st.open = true;
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.st.right_mode = goc::game::ui::BookRight::Map;
    r.st.book_open = false;
    r.st.report_tab = -1;
    r.screen->hire.set_hooks(bk::HireHooks{
        [&r](std::size_t e) { r.screen->verbs.drag_promote_member(e); }, {}, {}, {}});
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    EXPECT(rev3::press(r.screen->chrome.tail(), ps, bk::kBmPoolId));
    EXPECT(r.st.right_mode == goc::game::ui::BookRight::Hoods);
    r.st.pers_scroll = 0;
    for (int row = 0; row < 8 && r.st.roster.empty(); ++row) {
        r.st.hood_sel = row;   // the first row that promotes (a held man does not)
        if (!rev3::press(r.screen->hire, ps, bk::kHpPromoteId)) continue;
        if (r.confirm.active && r.confirm.on_yes) r.confirm.on_yes();   // the extra-pay dialog
        r.confirm.active = false;
        bk::rebuild_roster(r.st, w);
    }
    EXPECT_EQ(r.st.roster.size(), static_cast<std::size_t>(1));
}

}  // namespace

// (player report 7, 1.2: "at the end of week 3 or 4 the planning menu doesn't
// let me do anything; crew doesn't show up, can't select missions, can't see what happened"):
// a generated city's one lieutenant held by the police at the rollover. 0x6CFB30 runs every
// gang's 0x48E140 at the rollover, the human's included; a held class-31 lieutenant
// (+0x84 & 0x80, @0x48F3AA) goes through vt+0x158 = 0x48D8F0 (his men to the pool +0x13C) and
// is re-made a 0xCC hood. The page then has no tab, as in retail; the Hoods
// register and Promote bring one back.
GOC_TEST(pr7_lone_lieutenant_held_at_the_rollover_leaves_an_empty_book_promote_recovers) {
    pr7_lone_lieutenant_lost("pr7_held", false);
}

// The same with the lieutenant convicted at the rollover: the verdict's release 0x6D87A0
// (0x485030 L250 -> vt+0x108 = 0x48D500 -> vt+0x158 = 0x48D8F0) frees his men the same way.
GOC_TEST(pr7_lone_lieutenant_convicted_leaves_his_men_to_the_hoods_pool) {
    pr7_lone_lieutenant_lost("pr7_convict", true);
}

// Diagnostic (GOC_PR7_PROBE=1): why a stock scenario's human shows no tab at week 0.
GOC_TEST(pr7_probe_week0_tabs_by_scenario) {
    if (!pr7_env("GOC_PR7_PROBE")) {
        goctest::skip("  (skipped: set GOC_PR7_PROBE=1)");
        return;
    }
    for (int s = 1; s <= 10; ++s) {
        const std::string pick = "Scene" + std::to_string(s);
        rev3::BookRig r(("pr7_tabs_" + pick).c_str());
        if (!r.assets_ok || !r.session->load_scene(pick)) continue;
        const goc::core::World& w = r.world;
        const int g = r.human();
        const auto& sx = w.scenario_extras().gang_detail;
        std::size_t first = 0, nlt = 0, nown = 0;
        if (sx.ok && g >= 0) {
            const auto& gd = sx.gangs[static_cast<std::size_t>(g)];
            first = gd.lieutenants_first;
            nlt = gd.lieutenants.size();
            nown = gd.owners.size();
        }
        std::printf("  %-7s human g%d: tabs %zu | authored lieutenants %zu (first list %zu) "
                    "owners %zu\n",
                    pick.c_str(), g, goc::game::gang_roster(w).size(), nlt, first, nown);
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const goc::core::Entity& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || e.gang != g || e.raw_tag != 28) continue;
            std::printf("    #%zu id %u sec %u type %u second %d alive %d\n", i, e.id,
                        e.source_section, e.type_index, static_cast<int>(e.second_list),
                        static_cast<int>(e.alive));
        }
    }
}
