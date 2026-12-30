// Orders, B26, B27; and the gang that splits.
#include <cstdlib>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "game/sim_commands.h"
#include "core/rules/custom_rules.h"
#include "core/combat/bout.h"
#include "custom_rig.h"
#include "hire_helper.h"
#include "core/sim/team_schedule.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/world_queries.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {
namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
constexpr const char* kSkip = "  (skipped: no install)\n";

std::unique_ptr<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    const goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes d = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(d, secs);
    auto w = std::make_unique<World>();
    return w->load(secs) ? std::move(w) : nullptr;
}

std::size_t team_man(const World& w, int g) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g && all[i].raw_tag == 29 &&
            w.orders().own_team_link(static_cast<std::uint32_t>(i) + 1) != 0)
            return i;
    return SIZE_MAX;
}

const Cell* open_shop(const World& w) {
    for (const Cell& k : w.grid()->cells())
        if (k.type == 3 && k.is_business() && k.runner_gang < 0 && k.racket_gang < 0 && k.master_col == 0xFFFF && k.master_row == 0xFFFF &&
            !k.closed_weeks && !k.works_state && !k.vacant && k.occupied)
            return &k;
    return nullptr;
}

void park(World& w, std::size_t man, const Cell& c) {   // beside the shop
    Entity& e = w.entities_mutable().all_mutable()[man];
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx)
                if (w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    e.fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                    return;
                }
}

struct Waited {
    bool ran = false;
    int stood = 0;          // updates in a row on the hold
    bool went_on = false;   // the job itself began without Continue
    std::size_t results = 0;   // reported while he stood there
    bool released = false, after = false;   // Continue, and then the job
};

Waited wait_order(OrderKind kind, bool scheduled) {
    Waited out;
    const auto w = scene1();
    if (!w) return out;
    const int g = goc::game::human_gang_idx(*w);
    const std::size_t man = team_man(*w, g);
    const Cell* c = open_shop(*w);
    EXPECT(man != SIZE_MAX && c);
    if (man == SIZE_MAX || !c) return out;
    out.ran = true;
    park(*w, man, *c);
    Order o;
    o.kind = kind;
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    o.money = 1000;
    o.serial = 7001;
    o.flags |= goc::core::kOrderReport | goc::core::kOrderNoDistract;
    if (kind == OrderKind::BombBusiness) o.flags |= goc::core::kOrderAreaSmall;
    w->orders().clear(man);
    w->team_schedules_mutable().clear();
    if (scheduled) {
        goc::core::TeamSchedule t;
        t.gang = g;
        t.head1 = w->orders().own_team_link(static_cast<std::uint32_t>(man) + 1);
        t.rows.resize(1);
        t.rows[0].man1 = static_cast<std::uint32_t>(man) + 1;
        t.rows[0].slot[0] = 1;
        t.rows[0].state = goc::core::kRowHanded;
        goc::core::TeamRecord rec;
        rec.c.unit_index1 = static_cast<std::uint32_t>(man) + 1;
        rec.c.order = o;
        rec.c.order.crew = 1;
        rec.handed = true;
        t.recs.push_back(rec);
        w->team_schedules_mutable().push_back(t);
    }
    w->orders().assign(man, o);
    w->orders().clear_result_log();
    const auto own_results = [&] {
        return static_cast<std::size_t>(std::count_if(w->orders().result_log().begin(), w->orders().result_log().end(),
                                                      [&](const auto& r) { return r.reporter_index1 == man + 1; }));
    };
    const auto now = [&] {
        const auto* q = w->orders().queue(man);
        return q && q->has_current() ? q->current() : nullptr;
    };
    for (int t = 0; t < 4000 && now() && out.stood < 1200; ++t) {
        w->debug_run_ticks(1);
        const Order* q = now();
        if (q && q->kind == OrderKind::GuardPosition) ++out.stood;
        else if (out.stood > 0) { out.went_on = true; break; }
    }
    out.results = own_results();
    out.released = w->orders().release_hold(man);
    for (int t = 0; t < 600 && !out.after; ++t) {
        w->debug_run_ticks(1);
        const Order* q = now();
        out.after = (q && q->kind == kind) || own_results() > out.results;
    }
    return out;
}
}  // namespace

// B08, B26: with Wait he stands at the place until Continue is pressed, and nothing is reported before the job's end
// (the hold is pushed on the order as the original's Shoot is; the order itself goes on under it).
GOC_TEST(b08_wait_holds_until_continue) {
    for (const OrderKind kind : {OrderKind::Raid, OrderKind::BombBusiness, OrderKind::DeliverMoney})
        for (const bool scheduled : {false, true}) {
            const Waited r = wait_order(kind, scheduled);
            if (!r.ran) { std::printf(kSkip); return; }
            std::printf("  %s%s: stood %d updates, %zu results before Continue, then went on %d\n", goc::core::order_name(kind),
                        scheduled ? " of the week's plan" : "", r.stood, r.results, r.after);
            EXPECT(r.stood >= 1200 && !r.went_on);
            EXPECT_EQ(r.results, std::size_t{0});
            EXPECT(r.released && r.after);
        }
}

// The Wait button of the working week (0x4DC130 -> 0x4C8A70 -> 0x4C8940): the job in hand goes back on the man's list
// at its start and he takes it up again after Continue, whatever step it was in. A street order is kept as well
// (CHOICE: the original loses it).
GOC_TEST(b08_the_wait_button_keeps_the_job) {
    for (const bool street : {false, true})
        for (const unsigned step : {0u, 5u}) {
            const auto w = scene1();
            if (!w) { std::printf(kSkip); return; }
            const int g = goc::game::human_gang_idx(*w);
            const std::size_t man = team_man(*w, g);
            const Cell* c = open_shop(*w);
            EXPECT(man != SIZE_MAX && c);
            if (man == SIZE_MAX || !c) return;
            park(*w, man, *c);
            Order job;
            job.kind = OrderKind::SmashUpBusiness;
            job.dest_col = c->fine_col;
            job.dest_row = c->fine_row;
            job.serial = 7003;
            job.flags = street ? goc::core::kOrderCopy80 : goc::core::kOrderReport;
            job.set_phase(static_cast<std::uint8_t>(step));
            w->orders().clear(man);
            w->orders().assign(man, job);
            w->orders().clear_result_log();
            const auto* q = w->orders().queue(man);
            EXPECT(w->orders().wait_hold(man));
            EXPECT(q->current() && q->current()->kind == OrderKind::GuardPosition);
            EXPECT(q->pending().size() == 1 && q->pending().front().serial == 7003 && q->pending().front().phase() == 0);
            w->debug_run_ticks(600);
            EXPECT(q->current() && q->current()->kind == OrderKind::GuardPosition);
            EXPECT(w->orders().result_log().empty());
            EXPECT(w->orders().release_hold(man));
            bool again = false;
            int done = 0;
            for (int t = 0; t < 3000 && !done; ++t) {
                w->debug_run_ticks(1);
                again |= q->current() && q->current()->serial == 7003;
                for (const auto& r : w->orders().result_log())
                    if (r.reporter_index1 == man + 1) done = r.code + 1;
            }
            std::printf("  %s order, step %u: taken up again %d, result %d\n", street ? "street" : "booked", step, again, done - 1);
            EXPECT(again);
            EXPECT(street || done > 0);
        }
}

// B27: a purchase settled at the week's end is in Last Week's Orders, whichever way it went.
GOC_TEST(b27_a_purchase_settled_at_the_weeks_end_is_reported) {
    for (const bool broke : {false, true}) {
        const auto w = scene1();
        if (!w) { std::printf(kSkip); return; }
        const int g = goc::game::human_gang_idx(*w);
        const std::size_t man = team_man(*w, g);
        const Cell* c = open_shop(*w);
        EXPECT(man != SIZE_MAX && c);
        if (man == SIZE_MAX || !c) return;
        w->debug_set_gang_cash(static_cast<std::size_t>(g), broke ? 10 : 50000);
        Order buy;
        buy.kind = OrderKind::BuyPremises;
        buy.dest_col = c->fine_col;
        buy.dest_row = c->fine_row;
        buy.money = 500;
        buy.serial = 7002;
        buy.flags = goc::core::kOrderReport | goc::core::kOrderDone;
        buy.set_phase(4);
        w->orders().clear(man);
        w->orders().clear_result_log();
        w->orders().assign(man, buy);
        w->debug_settle_week_buys();
        const auto& log = w->orders().result_log();
        std::printf("  treasury %s: his shop %d, %zu results\n", broke ? "short" : "full", c->runner_entity == man + 1, log.size());
        EXPECT_EQ(c->runner_entity == man + 1, !broke);
        EXPECT(std::any_of(log.begin(), log.end(), [&](const auto& r) { return r.kind == OrderKind::BuyPremises; }));
    }
}

GOC_TEST(parity17_only_explicit_moves_get_week_end_order_pages) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    const auto man = team_man(*w, goc::game::human_gang_idx(*w));
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& os = w->orders();
    const auto pages = [&](std::uint32_t flags, bool held = false) {
        os.clear(man);
        os.clear_result_log();
        Order o;
        o.kind = OrderKind::GoTo;
        o.dest_col = o.dest_row = 40;
        o.serial = 7021;
        o.flags = flags | goc::core::kOrderReport | goc::core::kOrderAggressive;
        os.assign(man, o);
        if (held) os.hold_stop12(man, 1);
        w->debug_file_week_end_results();
        return std::count_if(os.result_log().begin(), os.result_log().end(), [](const auto& r) {
            return r.kind == OrderKind::GoTo && r.serial == 7021;
        });
    };
    EXPECT_EQ(pages(0), 1);
    EXPECT_EQ(pages(goc::core::kOrderCopy80 | goc::core::kOrderMeetWalk), 0);
    EXPECT_EQ(pages(goc::core::kOrderMeetStop), 0);
    EXPECT_EQ(pages(goc::core::kOrderHandedBack | goc::core::kOrderCopy80), 0);
    EXPECT_EQ(pages(0, true), 0);
}

// B27: an order the week cuts off has its page, with "We ran out of time." (0x4C7DE0's 2). B141: a Recruit order that
// ended before is asked at the week's end (0x49B700, case 0xF): 1 when somebody of its class is on the list, else 0.
GOC_TEST(b141_a_recruit_order_that_found_nobody_says_so) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    const int g = goc::game::human_gang_idx(*w);
    const std::size_t man = team_man(*w, g);
    std::size_t hood = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0 && all[i].raw_tag == 29) hood = i;
    EXPECT(man != SIZE_MAX && hood != SIZE_MAX && w->recruit_list(static_cast<std::size_t>(g)).empty());
    if (man == SIZE_MAX || hood == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::Recruit;
    o.flags = goc::core::kOrderReport;
    o.dest_col = o.dest_row = 40;
    o.serial = 7003;
    const auto page = [&](std::uint16_t serial) {
        int code = -1, n = 0;
        for (const auto& r : w->orders().result_log())
            if (r.serial == serial) { code = r.code; ++n; }
        return n == 1 ? code : -10 - n;
    };
    w->orders().clear(man);
    w->orders().clear_result_log();
    for (const std::uint8_t cls : {std::uint8_t{29}, std::uint8_t{26}}) {   // two that ended: a hood, an accountant
        o.recruit_class = cls;
        w->orders().log_order_result(man, all[man], o.kind, o.dest_col, o.dest_row, goc::core::kResultCompleted, {}, 0,
                                     nullptr, o.serial++, true, goc::core::order_terms(o));
    }
    o.recruit_class = 29;   // 7005: still open
    w->orders().assign(man, o);
    w->debug_file_week_end_results();
    EXPECT_EQ(page(7003), 0);
    EXPECT_EQ(page(7004), 0);
    EXPECT_EQ(page(7005), 2);
    w->debug_list_recruit(static_cast<std::size_t>(g), static_cast<std::uint32_t>(hood) + 1);
    w->orders().clear(man);
    w->debug_file_week_end_results();
    EXPECT_EQ(page(7003), 1);   // the hood
    EXPECT_EQ(page(7004), 0);   // no accountant
    EXPECT_EQ(page(7005), 2);
}

// B18: gang 1 splits on its leader's death, and the new gang's place in the list comes after its own. Its members are
// counted when its turn comes, so it is not taken for an empty gang in the pass that made it.
GOC_TEST(b18_a_gang_that_splits_off_lives) {
    const auto w = scene1();
    if (!w || !w->grid()) { std::printf(kSkip); return; }
    w->debug_skip_opening_plan();
    bool given = false;   // a second headquarters for gang 1
    for (Cell& c : const_cast<CityGrid&>(*w->grid()).cells_mutable())
        if (!given && c.premises && c.type == 2 && c.premises->status == 0 && c.premises->owner_gang == 2) {
            c.premises->owner_gang = 1;
            given = true;
        }
    EXPECT(given);
    for (const std::size_t d : {2u, 3u}) w->debug_set_gang_cash(d, -5000);
    w->debug_run_succession();
    EXPECT(!w->gangs()[2].active && !w->gangs()[3].active);
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t boss = w->designated_boss_index1(1);
    EXPECT(boss != 0);
    if (boss == 0) return;
    all[boss - 1].alive = false;
    w->debug_set_gang_cash(1, 100000);
    int left = 6;   // the player's gang is the weaker one
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.alive && e.gang == 0 && e.raw_tag == 29 && --left < 0) e.alive = false;
    std::vector<std::size_t> hoods;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 1 || (e.raw_tag != 29 && e.raw_tag != 28) || e.source_section == 15) continue;
        e.attitude_hostility[1] = e.attitude_fear[1] = 128;
        e.loyalty = 100;
        e.intelligence = e.organisation = 0;
        if (e.raw_tag == 29) hoods.push_back(i);
    }
    EXPECT(hoods.size() >= 5);
    if (hoods.size() < 5) return;
    all[hoods[0]].intelligence = 250;     // the heir
    for (std::size_t k = 1; k <= hoods.size() / 2; ++k) {   // the men who break away
        all[hoods[k]].attitude_hostility[1] = 200;
        all[hoods[k]].attitude_fear[1] = 100;
    }
    all[hoods[1]].organisation = 200;     // and their leader
    for (std::size_t g = 0; g < 4; ++g) w->debug_set_news_latch(g, 0xF);
    w->debug_run_succession();
    const int slot = all[hoods[1]].gang;
    std::printf("  the second heir leads gang %d\n", slot);
    EXPECT(w->gangs()[1].active);
    EXPECT(slot == 3 && w->gangs()[3].active);
    // B17: the headlines that a leader gets once (+0x4EC) are open to both new ones, and to nobody else.
    EXPECT(w->news_latch(1) == 0 && w->news_latch(3) == 0);
    EXPECT_EQ(w->news_latch(0), 0xFu);
}

// B53: a leader and two men on a job. The men are beaten first, he later, one fight after another: with him down the
// whole squad is beaten (0x4E1AC0 counts the men who lost earlier, 0x4E0A60) and goes back to base.
GOC_TEST(b53_a_squad_beaten_one_by_one_goes_home) {
    using namespace goc::core;
    goctest::CustomRig rig("b53");
    if (!rig.ok) { std::printf("  (skipped: no install)\n"); return; }
    const auto rules = goctest::rules_with({{Rule::People, 500}, {Rule::Gangs, 4}});
    EXPECT(rig.city(20260712u, &rules));
    World& w = rig.world;
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    for (int t = 0; t < 40; ++t) w.advance(0.03);
    auto& store = const_cast<EntityStore&>(w.entities());
    auto& all = store.all_mutable();
    std::vector<std::size_t> crew;
    std::size_t foe = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 28 || !w.orders().queue(i)) continue;
        if (e.gang == 1 && w.designated_boss_index1(1) != i + 1 && crew.size() < 3) crew.push_back(i);
        if (e.gang == 2 && w.designated_boss_index1(2) != i + 1 && foe == SIZE_MAX) foe = i;
    }
    EXPECT(crew.size() == 3 && foe != SIZE_MAX);
    if (crew.size() != 3 || foe == SIZE_MAX) return;
    for (std::size_t k = 1; k < 3; ++k) {   // the two are his men
        Entity& e = all[crew[k]];
        e.raw_tag = 29;
        e.type_index = 29;
        e.head_index1 = 0;
        e.team_head_seq = 0;
        e.squad_leader1 = 0;
        e.squad.clear();
    }
    all[crew[0]].squad.clear();
    int sc = -1, sr = -1;
    for (int r = 60; r < 110 && sc < 0; ++r)
        for (int c = 90; c < 150 && sc < 0; ++c) {
            bool open = true;
            for (int k = 0; k < 4 && open; ++k) {
                const Cell* x = w.grid()->at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                open = x && x->type == 0 && w.movement().quad_walkable(c + k, r, 48, 48) && w.movement().quad_walkable(c + k, r, 20, 48);
            }
            if (open) { sc = c; sr = r; }
        }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    const auto put = [&](std::size_t i, int col, int row, int sub_x, bool strong) {
        Entity& e = all[i];
        w.orders().clear(i);
        w.movement().cancel_goto(i);
        e.fine_col = static_cast<std::uint16_t>(col);
        e.fine_row = static_cast<std::uint16_t>(row);
        e.sub_x = static_cast<std::int8_t>(sub_x);
        e.sub_y = 48;
        e.weapon = 0;
        e.aboard = false;
        e.skills_aux[1] = e.skills_aux[4] = strong ? 127 : 1;
        e.intelligence = 40;
    };
    for (std::size_t k = 0; k < 3; ++k) put(crew[k], sc + static_cast<int>(k), sr, 48, false);
    Order job;
    job.kind = OrderKind::GoTo;
    job.dest_col = static_cast<std::uint16_t>(sc > 100 ? sc - 60 : sc + 60);
    job.dest_row = static_cast<std::uint16_t>(sr + 40);
    job.flags |= kOrderReport;
    w.orders().set_order(crew[0], job);
    w.orders().form_squad(crew[0], {static_cast<std::uint32_t>(crew[1]) + 1, static_cast<std::uint32_t>(crew[2]) + 1}, store);
    const auto bout = [&](std::size_t i) -> const BoutRecord* {
        for (const auto& r : w.orders().bouts())
            if (r.self == i) return &r;
        return nullptr;
    };
    const std::size_t order[3] = {crew[1], crew[2], crew[0]};
    bool down[3] = {}, home[3] = {};
    int next = 0, pause = 60, since = -1;
    for (int t = 0; t < 2600 && !(home[0] && home[1] && home[2]); ++t) {
        w.advance(0.03);
        if (w.planning()) w.begin_working_week();
        for (int k = 0; k < 3; ++k) {
            const OrderQueue* q = w.orders().queue(order[k]);
            const BoutRecord* r = bout(order[k]);
            if (r && r->phase == 7 && r->opp1 == 0 && bout_word::stamina(r->word) <= 2 && !down[k]) {
                down[k] = true;
                std::printf("  t%4d %s is beaten\n", t, k < 2 ? "a man" : "the leader");
            }
            if (q && q->has_current() && q->current()->kind == OrderKind::ReturnToBase && !home[k]) {
                home[k] = true;
                std::printf("  t%4d %s goes home\n", t, k < 2 ? "a man" : "the leader");
                EXPECT(down[0] && down[1] && (down[2] || k == 2));   // nobody before all three are beaten
            }
        }
        if (since >= 0) {
            if (++since > 900 || (since > 10 && !bout(foe))) {
                since = -1;
                pause = 60;
                put(foe, w.gangs()[2].hq_col, w.gangs()[2].hq_row, 48, true);
            }
            continue;
        }
        while (next < 3 && (down[next] || home[next])) ++next;
        if (next == 3 || --pause > 0) continue;
        const Entity& v = all[order[next]];
        if (!v.alive || !v.on_map() || v.aboard || bout(order[next])) continue;
        put(foe, v.fine_col, v.fine_row, v.sub_x > 48 ? v.sub_x - 20 : v.sub_x + 20, true);
        all[foe].sub_y = v.sub_y;
        Order o;
        o.kind = OrderKind::GoTo;
        o.dest_col = job.dest_col;
        o.dest_row = job.dest_row;
        w.orders().set_order(foe, o);
        static DefaultRng rng(7);
        w.orders().debug_stage_bout(foe, order[next], 2u << 10, w.movement(), rng);   // he has two points left
        since = 0;
    }
    EXPECT(home[0] && home[1] && home[2]);
}

// B53: whoever sends a leader home (0x4CED60 L58 / L67, 0x4C5810), his men get the walk too and come along.
GOC_TEST(b53_the_men_come_home_with_their_leader) {
    using namespace goc::core;
    goctest::CustomRig rig("b53b");
    if (!rig.ok) { std::printf("  (skipped: no install)\n"); return; }
    const auto rules = goctest::rules_with({{Rule::People, 500}, {Rule::Gangs, 4}});
    EXPECT(rig.city(20260712u, &rules));
    World& w = rig.world;
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    for (int t = 0; t < 40; ++t) w.advance(0.03);
    auto& store = const_cast<EntityStore&>(w.entities());
    auto& all = store.all_mutable();
    std::vector<std::size_t> crew;
    for (std::size_t i = 0; i < all.size() && crew.size() < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 28 && all[i].gang == 1 &&
            w.orders().queue(i) && w.designated_boss_index1(1) != i + 1)
            crew.push_back(i);
    EXPECT_EQ(crew.size(), std::size_t{3});
    if (crew.size() != 3) return;
    const int hc = w.gangs()[1].hq_col, hr = w.gangs()[1].hq_row;
    const auto street = [&](int c, int r) {
        const Cell* x = c >= 0 && r >= 0 ? w.grid()->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r)) : nullptr;
        return x && x->type == 0 && w.movement().quad_walkable(c, r, 48, 48);
    };
    int nc = -1, nr = -1;   // the street by the headquarters
    for (int d = 1; d < 5 && nc < 0; ++d)
        for (int c = hc - d; c <= hc + d && nc < 0; ++c)
            for (int r = hr - d; r <= hr + d && nc < 0; ++r)
                if (street(c, r)) { nc = c; nr = r; }
    EXPECT(nc >= 0);
    int placed = 0;
    for (int c = hc + 12; c < hc + 30 && placed < 3; ++c)   // a street some way off
        for (int r = hr - 8; r < hr + 8 && placed < 3; ++r) {
            if (!street(c, r) || !w.movement().reachable(c, r, nc, nr)) continue;
            Entity& e = all[crew[static_cast<std::size_t>(placed)]];
            w.orders().clear(crew[static_cast<std::size_t>(placed)]);
            w.movement().cancel_goto(crew[static_cast<std::size_t>(placed)]);
            e.fine_col = static_cast<std::uint16_t>(c);
            e.fine_row = static_cast<std::uint16_t>(r);
            e.sub_x = e.sub_y = 48;
            e.squad_leader1 = 0;
            e.squad.clear();
            if (placed++ > 0) {
                e.raw_tag = 29;
                e.type_index = 29;
                e.head_index1 = 0;
                e.team_head_seq = 0;
            }
        }
    EXPECT_EQ(placed, 3);
    if (placed != 3) return;
    Order rtb;   // the team's way home after its last job (World::team_handout, 0x496310)
    rtb.kind = OrderKind::ReturnToBase;
    rtb.flags = kOrderAutoIssued;
    rtb.dest_col = static_cast<std::uint16_t>(hc);
    rtb.dest_row = static_cast<std::uint16_t>(hr);
    w.orders().assign(crew[0], rtb);
    w.orders().form_squad(crew[0], {static_cast<std::uint32_t>(crew[1]) + 1, static_cast<std::uint32_t>(crew[2]) + 1}, store);
    const auto far = [&](std::size_t i) {
        return std::max(std::abs(static_cast<int>(all[i].fine_col) - hc), std::abs(static_cast<int>(all[i].fine_row) - hr));
    };
    const int was[3] = {far(crew[0]), far(crew[1]), far(crew[2])};
    int t = 0;
    for (; t < 6000 && (far(crew[0]) > 4 || far(crew[1]) > 4 || far(crew[2]) > 4); ++t) {
        w.advance(0.03);
        if (w.planning()) w.begin_working_week();
    }
    std::printf("  from %d %d %d squares to %d %d %d in %d steps\n", was[0], was[1], was[2], far(crew[0]), far(crew[1]), far(crew[2]), t);
    for (const std::size_t i : crew) EXPECT(far(i) <= 4);
}

namespace {
struct Hunt {   // a hood of ours after a rival's hood, a few ticks into his order
    std::unique_ptr<World> w;
    std::size_t man = SIZE_MAX, target = SIZE_MAX;
    OrderKind kind;
    explicit Hunt(OrderKind k) : w(scene1()), kind(k) {
        if (!w) return;
        const int g = goc::game::human_gang_idx(*w);
        const auto& all = w->entities().all();
        man = team_man(*w, g);
        for (std::size_t i = 0; i < all.size() && target == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].gang >= 0 && all[i].gang != g && all[i].raw_tag == 29)
                target = i;
        if (man == SIZE_MAX || target == SIZE_MAX) return;
        goc::core::Order o;
        o.kind = k;
        o.target_index1 = static_cast<std::uint32_t>(target) + 1;
        o.target_id = all[target].id;
        o.flags |= goc::core::kOrderReport;
        w->orders().clear(man);
        w->orders().assign(man, o);
        w->orders().clear_result_log();
        w->debug_run_ticks(6);
    }
    bool ok() const { return man != SIZE_MAX && target != SIZE_MAX; }
    bool on() const {
        const auto* q = w->orders().queue(man);
        return q && q->current() && q->current()->kind == kind;
    }
    Entity& prey() { return w->entities_mutable().all_mutable()[target]; }
};
}  // namespace

// B24: a Kidnap that ends lets go of a man whom this kidnapper holds, never of one whom the police took first.
GOC_TEST(b24_an_arrested_man_stays_arrested) {
    Hunt h(OrderKind::Kidnap);
    if (!h.w) { std::printf(kSkip); return; }
    EXPECT(h.ok() && h.on());
    if (!h.ok()) return;
    h.prey().arrested = h.prey().custody = h.prey().wanted = true;
    h.prey().escort_officer = 0;
    h.w->debug_run_ticks(10);
    EXPECT(!h.on());
    EXPECT(h.prey().arrested && h.prey().custody);
}

// B25: whoever gets into a car is still hunted; the orders wait until he gets out (Kill always did).
GOC_TEST(b25_the_hunt_goes_on_while_the_target_drives) {
    for (const OrderKind k : {OrderKind::Kidnap, OrderKind::TailPerson, OrderKind::AssaultPerson, OrderKind::BribePerson,
                              OrderKind::IntimidatePerson, OrderKind::KillPerson}) {
        Hunt h(k);
        if (!h.w) { std::printf(kSkip); return; }
        EXPECT(h.ok() && h.on());
        if (!h.ok()) return;
        h.prey().aboard = true;
        h.w->debug_run_ticks(40);
        EXPECT(h.on());
        EXPECT(h.w->orders().result_log().empty());
        h.prey().aboard = false;
        h.w->debug_run_ticks(4);
        EXPECT(h.on());
    }
}

// Issue 7 (0x5DF4C0, 0x4D6E40 @0x4D7320): a Kill on a man his gang has just seen goes in after him. Out of sight, the
// hunter walks to where he was last seen, then up to 20 cells toward him; then an order given on the street has failed,
// and a planned one goes on asking in the bars.
namespace {
struct StreetHunt {
    std::unique_ptr<World> w;
    std::size_t hunter = SIZE_MAX, man = SIZE_MAX;
    int home_col = 0, home_row = 0;   // where the man is indoors
    int spot_col = -1, spot_row = 0;  // a street cell far from there
    int ph = -1;                      // the order's phase, -1 = over
    bool failed = false;

    explicit StreetHunt(int hunter_away) {
        w = scene1();
        if (!w) return;
        wire_app_combat_tables(*w);
        w->set_planning_enabled(false);
        if (w->planning()) w->begin_working_week();
        w->debug_run_ticks(2);
        const int g = goc::game::human_gang_idx(*w);
        hunter = team_man(*w, g);
        auto& all = w->entities_mutable().all_mutable();
        const auto steps = [&](int c, int r) { return w->movement().walkable(c, r) && w->movement().quad_walkable(c, r, 48, 48); };
        for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29 || e.gang < 0 || e.gang == g ||
                w->movement().walkable(e.fine_col, e.fine_row))
                continue;
            for (int d = 45; d < 70 && spot_col < 0; ++d)
                for (const int dc : {-d, d}) {
                    const int c = e.fine_col + dc, r = e.fine_row;
                    for (int k = 0; k < 9 && spot_col < 0; ++k)
                        if (c > 5 && r + k > 5 && steps(c, r + k)) { spot_col = c; spot_row = r + k; }
                }
            if (spot_col >= 0) man = i;
        }
        EXPECT(hunter != SIZE_MAX && man != SIZE_MAX);
        if (hunter == SIZE_MAX || man == SIZE_MAX) { w.reset(); return; }
        home_col = all[man].fine_col;
        home_row = all[man].fine_row;
        place(hunter, hunter_away, steps);
        all[hunter].weapon = 9;
        all[hunter].firearms = 255;
        if (all[hunter].head_index1 == 0) all[hunter].head_index1 = w->orders().own_team_link(static_cast<std::uint32_t>(hunter) + 1);
        all[all[hunter].head_index1 - 1].weapon = 9;   // the order asks for his leader's gun
    }
    template <typename Steps>
    void place(std::size_t i, int away, Steps steps) {   // on a street cell `away` cells from the man (home) or the spot
        auto& all = w->entities_mutable().all_mutable();
        const int c0 = away > 0 ? home_col : spot_col, r0 = away > 0 ? home_row : spot_row, d = std::abs(away);
        for (int k = 0; k <= d; ++k)
            for (const int s1 : {-1, 1})
                for (const int s2 : {-1, 1})
                    if (steps(c0 + s1 * d, r0 + s2 * k)) {
                        all[i].fine_col = static_cast<std::uint16_t>(c0 + s1 * d);
                        all[i].fine_row = static_cast<std::uint16_t>(r0 + s2 * k);
                        all[i].sub_x = all[i].sub_y = 48;
                        return;
                    }
    }
    void move_man(int c, int r) {
        Entity& e = w->entities_mutable().all_mutable()[man];
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
    }
    void order(bool on_street) {
        Order o;
        o.kind = OrderKind::KillPerson;
        o.flags = goc::core::kOrderAggressive;
        o.target_index1 = static_cast<std::uint32_t>(man) + 1;
        const auto& all = w->entities().all();
        o.target_id = all[man].id;
        o.dest_col = all[man].fine_col;
        o.dest_row = all[man].fine_row;
        w->orders().clear_feedback();
        if (on_street) {
            EXPECT_EQ(w->street_group_order(static_cast<std::size_t>(all[hunter].gang), {hunter}, o), 1);
            EXPECT(all[hunter].raw_tag == 28 && all[hunter].week_order_mode == 1);
        } else {
            w->entities_mutable().all_mutable()[hunter].raw_tag = 28;
            w->orders().set_order(hunter, o);
        }
    }
    int cells(int c, int r) const {
        const Entity& e = w->entities().all()[hunter];
        return std::max(std::abs(static_cast<int>(e.fine_col) - c), std::abs(static_cast<int>(e.fine_row) - r));
    }
    void tick(int seen) {   // -1: whoever sees him
        if (seen >= 0) w->entities_mutable().all_mutable()[man].seen_cooldown = {};
        if (seen > 0)
            w->entities_mutable().all_mutable()[man].seen_cooldown[static_cast<std::size_t>(w->entities().all()[hunter].gang)] =
                static_cast<std::uint8_t>(seen);
        w->debug_run_ticks(1);
        const auto* q = w->orders().queue(hunter);
        const Order* o = q ? q->current() : nullptr;
        ph = o && o->kind == OrderKind::KillPerson ? o->phase() : -1;
        for (const auto& f : w->orders().feedback())
            if (f.kind == OrderKind::KillPerson && f.entity_index == hunter) failed = true;
    }
};
}  // namespace

GOC_TEST(g07_a_man_seen_going_in_is_followed_in) {
    StreetHunt h(14);
    if (!h.w) { std::printf(kSkip); return; }
    h.order(true);
    for (int t = 0; t < 40; ++t) h.tick(166);   // his gang sees him go in, then nobody does
    bool searched = false, trailed = false, met = false;
    int t = 0;
    for (; t < 6000 && h.ph >= 0 && !met; ++t) {
        h.tick(0);
        searched = searched || h.ph == goc::core::kOrderPhaseKillSearch;
        trailed = trailed || h.ph == goc::core::kOrderPhaseKillTrail;
        const auto& all = h.w->entities().all();
        met = h.ph == goc::core::kOrderPhaseKillStrike || !all[h.man].alive || !all[h.hunter].alive;
    }
    std::printf("  after %d ticks: %d cells from his door, he is %s, the hunter %s\n", t, h.cells(h.home_col, h.home_row),
                h.w->entities().all()[h.man].alive ? "alive" : "dead", h.w->entities().all()[h.hunter].alive ? "alive" : "dead");
    EXPECT(trailed && met);
    EXPECT(!searched && !h.failed);
}

GOC_TEST(g07_a_man_lost_from_sight_is_looked_for_where_he_was) {
    for (const bool on_street : {true, false}) {
        StreetHunt h(-18);
        if (!h.w) { std::printf(kSkip); return; }
        h.move_man(h.spot_col, h.spot_row);
        h.order(on_street);
        h.tick(166);
        h.tick(166);
        EXPECT_EQ(h.ph, 2);
        for (int k = 0; k < 4 && h.ph == 2; ++k) h.tick(0);   // now nobody sees him (the hunter may in the first tick)
        EXPECT_EQ(h.ph, static_cast<int>(goc::core::kOrderPhaseKillTrail));
        h.move_man(h.home_col, h.home_row);   // indoors, 45 cells away
        int t = 0, at = 99, from = 0, left = 0;
        for (; t < 6000 && h.ph == goc::core::kOrderPhaseKillTrail; ++t) {
            h.tick(0);
            at = h.cells(h.spot_col, h.spot_row);
            from = h.cells(h.home_col, h.home_row);
        }
        EXPECT(at <= 1);
        EXPECT_EQ(h.ph, static_cast<int>(goc::core::kOrderPhaseKillNear));
        for (; t < 12000 && h.ph == goc::core::kOrderPhaseKillNear; ++t) {
            h.tick(0);
            left = h.cells(h.home_col, h.home_row);
        }
        std::printf("  %s: %d cells from the last place, then %d to %d cells from him, phase %d, failed %d (%d ticks)\n",
                    on_street ? "street order" : "planned order", at, from, left, h.ph, h.failed, t);
        EXPECT(left < from - 8 && left >= from - 22);
        EXPECT_EQ(h.ph, on_street ? -1 : static_cast<int>(goc::core::kOrderPhaseKillSearch));
        EXPECT_EQ(h.failed, on_street);
    }
}

GOC_TEST(issue16_6_crew_changes_leave_no_orphan_bookings) {
    for (int how : {0,1,2,3,4}) {
        auto w = scene1();
        if (!w) { goctest::skip(kSkip); return; }
        w->set_planning_enabled(true);
        w->enter_planning();
        const auto g = static_cast<std::size_t>(goc::game::human_gang_idx(*w));
        const auto hood = team_man(*w, static_cast<int>(g));
        EXPECT(hood != SIZE_MAX);
        if (hood == SIZE_MAX) return;
        const auto lt = w->orders().own_team_link(static_cast<std::uint32_t>(hood + 1));
        EXPECT(lt > 0 && lt <= w->entities().all().size());
        if (!lt || lt > w->entities().all().size()) return;
        Order o;
        o.kind = OrderKind::Explore;
        o.serial = 7301;
        w->plan_append(g, lt - 1, o);
        o.serial = 7302;
        w->plan_append(g, hood, o);
        if (how == 0) w->dismiss(lt - 1);
        if (how == 1) EXPECT(w->demote_team_member(hood));
        if (how == 2) w->dismiss(hood);
        if (how == 3) EXPECT(w->promote_member(hood, 0));
        if (how == 4) EXPECT(w->card_kill(hood));
        int count = 0;
        for (const auto& c : w->week_plan(g).entries) {
            if (c.order.serial != 7301 && c.order.serial != 7302) continue;
            EXPECT_EQ(c.unit_index1, lt);
            ++count;
        }
        EXPECT_EQ(count, how == 0 ? 0 : 2);
    }
}

GOC_TEST(planning_dismiss_or_replace_lawyer_clears_jobs_and_returns_car_once) {
    for (bool replace : {false, true}) {
        auto w = scene1();
        if (!w) { goctest::skip(kSkip); return; }
        w->set_planning_enabled(true);
        w->enter_planning();
        const auto g = static_cast<std::size_t>(goc::game::human_gang_idx(*w));
        const auto lawyer = goctest::hire_test_man(*w, 27);
        EXPECT(lawyer != SIZE_MAX);
        if (lawyer == SIZE_MAX) return;
        const auto law1 = static_cast<std::uint32_t>(lawyer + 1);
        Order job;
        job.kind = OrderKind::EmployPolice;
        w->plan_append(g, lawyer, job);
        const auto before = w->week_plan(g).entries.size();
        EXPECT(before > 0 && w->week_plan(g).entries.back().unit_index1 == law1);
        auto& all = w->entities_mutable().all_mutable();
        std::size_t car = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (World::is_gang_vehicle(all[i]) && all[i].gang == static_cast<int>(g) &&
                all[i].car_holder1 == 0) {
                car = i;
                break;
            }
        EXPECT(car != SIZE_MAX);
        if (car == SIZE_MAX) return;
        const int garage = w->gangs()[g].garage_vehicles;
        all[car].car_holder1 = law1;
        all[car].driver_index1 = law1;
        all[lawyer].vehicle_index1 = static_cast<std::uint32_t>(car + 1);
        all[lawyer].aboard = true;
        if (replace) {
            const auto successor = goctest::hire_test_man(*w, 27);
            EXPECT(successor != SIZE_MAX);
            EXPECT_EQ(w->gangs()[g].attorney_index1, successor + 1);
        } else {
            w->dismiss(lawyer);
            EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
        }
        EXPECT_EQ(w->week_plan(g).entries.size() + 1, before);
        for (const auto& c : w->week_plan(g).entries) EXPECT(c.unit_index1 != law1);
        EXPECT_EQ(all[car].car_holder1, 0u);
        EXPECT_EQ(all[car].driver_index1, 0u);
        EXPECT(!all[lawyer].aboard && !all[lawyer].vehicle_index1);
        EXPECT_EQ(w->gangs()[g].garage_vehicles, garage + 1);
    }
}

GOC_TEST(issue16_9_purchase_from_a_doorless_shop_corner) {
    auto w = scene1();
    if (!w || !w->grid()) { goctest::skip(kSkip); return; }
    const auto man = team_man(*w, goc::game::human_gang_idx(*w));
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const auto& mv = w->movement();
    const auto& cd = w->civilians();
    for (const Cell& part : w->grid()->cells()) {
        if (part.master_col == 0xFFFF || part.master_row == 0xFFFF ||
            cd.own_door(part.fine_col, part.fine_row, mv)) continue;
        const Cell* m = w->grid()->at(part.master_col, part.master_row);
        if (!m || m->type != 3 || !cd.own_door(m->fine_col, m->fine_row, mv) ||
            (m->order_flags & 0x480u) || m->works_state) continue;
        std::printf("  shop part %d,%d front %d,%d\n",part.fine_col,part.fine_row,m->fine_col,m->fine_row);
        for (bool fixes : {false, true}) {
            w->set_fix_original_bugs(fixes);
            Order o;
            o.kind = OrderKind::BuyPremises;
            o.dest_col = part.fine_col;
            o.dest_row = part.fine_row;
            o.money = 555;
            w->orders().clear(man);
            w->orders().assign(man, o);
            const Order* booked = w->orders().queue(man)->current();
            EXPECT(booked != nullptr);
            if (!booked) return;
            EXPECT_EQ(booked->dest_col, fixes ? m->fine_col : part.fine_col);
            EXPECT_EQ(booked->dest_row, fixes ? m->fine_row : part.fine_row);
            EXPECT_EQ(booked->money, 555);
            goc::core::Msvc1998Rng rng(5);
            EXPECT_EQ(cd.buy_site_gate(booked->dest_col, booked->dest_row, 0, mv, rng), fixes);
        }
        return;
    }
    EXPECT(false);
}
