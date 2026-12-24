// Lane DSP1 (2026-12-01): a human team's booked orders are spread over its
// men, as retail. Playtest reports (1.2): "extortion is nowhere near original on the amount
// that could be done in a week"; "one team just stood outside one place Monday to Friday".
// Cause: every order booked on a team tab went to the booked unit, the lieutenant
// (gang_page unit = sel_ent); his men stood all week at the muster. Retail: the human weekly
// 0x6D6860 runs 0x48FF60 per team (thunk 0x407ED7): the 0x4917D0 packer (0x493230 per bin
// list) gives each order a person row and a start slot, each row takes a man off the pool
// (0x49B540, the team record itself once the pool is spent), and 0x496310 -> 0x495C00 ->
// 0x4C8BB0 @0x496A44 hands each row's orders to its man; a crew-n order's rows form the
// head's squad. World::dispatch_team_orders (booking.cpp), MeetingSystem::finish's seats.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/setup_cover.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::CapturedOrder;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool dsp1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> dsp1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// Scene1 in week 1's planning: two lieutenants (promoted from the pool when short) and
// the pool shared between them, as the investigation harness set it.
struct Dsp1Game {
    std::optional<World> w;
    std::vector<std::size_t> lts;
};

Dsp1Game dsp1_week1(int speed_level = 4) {
    Dsp1Game g;
    g.w = dsp1_scene1();
    if (!g.w) return g;
    World& w = *g.w;
    wire_app_combat_tables(w);
    wire_app_chargen_table(w);
    wire_app_crime_table(w);
    wire_app_economics_table(w);
    wire_app_people_bank(w);
    w.reanchor_systems();
    w.set_planning_enabled(true);
    w.enter_planning();
    auto lts = goc::game::gang_roster(w);
    while (lts.size() < 2) {
        const auto pool = goc::game::ui::book::pool_hoods(w);
        if (pool.empty()) break;
        if (!w.promote_member(pool.front(), w.entities().all()[pool.front()].wage + 10)) break;
        lts = goc::game::gang_roster(w);
    }
    if (lts.size() < 2) return g;
    const auto pool = goc::game::ui::book::pool_hoods(w);
    for (std::size_t k = 0; k < pool.size(); ++k) w.assign_to_team(pool[k], lts[k % lts.size()]);
    w.begin_working_week();   // week 0: nothing booked
    w.scheduler().set_speed_level(speed_level);
    int guard = 0;
    while (!w.planning() && ++guard < 2000000) w.advance(0.25);
    g.lts = goc::game::gang_roster(w);
    return g;
}

// The extort plane's cells of block (bx, by) as one Extort order of `crew`.
Order dsp1_extort_block(const World& w, const goc::game::SetupSites& sites, int bx, int by,
                        int crew) {
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    const int fw = static_cast<int>(w.grid()->fine_width());
    const int fh = static_cast<int>(w.grid()->fine_height());
    o.area.resize(static_cast<std::uint16_t>(fw), static_cast<std::uint16_t>(fh));
    for (int y = by * 5; y < by * 5 + 5; ++y)
        for (int x = bx * 5; x < bx * 5 + 5; ++x)
            if (x >= 0 && y >= 0 && x < fw && y < fh && sites.extort.test(x, y)) {
                o.area.set(x, y);
                o.dest_col = static_cast<std::uint16_t>(x);
                o.dest_row = static_cast<std::uint16_t>(y);
            }
    o.crew = static_cast<std::uint8_t>(crew);
    return o;
}

// The blocks with extort cells around the HQ, nearest first.
std::vector<std::pair<int, int>> dsp1_blocks(const World& w, const goc::game::SetupSites& sites) {
    const int hq_c = w.gangs()[0].hq_col, hq_r = w.gangs()[0].hq_row;
    std::vector<std::pair<int, int>> out;
    for (int by = 0; by < static_cast<int>(w.grid()->height()); ++by)
        for (int bx = 0; bx < static_cast<int>(w.grid()->width()); ++bx) {
            bool any = false;
            for (int y = by * 5; y < by * 5 + 5 && !any; ++y)
                for (int x = bx * 5; x < bx * 5 + 5 && !any; ++x)
                    any = sites.extort.test(x, y);
            if (any) out.push_back({bx, by});
        }
    std::stable_sort(out.begin(), out.end(), [&](auto a, auto b) {
        return std::abs(a.first * 5 + 2 - hq_c) + std::abs(a.second * 5 + 2 - hq_r) <
               std::abs(b.first * 5 + 2 - hq_c) + std::abs(b.second * 5 + 2 - hq_r);
    });
    return out;
}

goc::game::SetupSites dsp1_sites(World& w) {
    return goc::game::build_setup_sites(*w.grid(), w.entities().all(), 0,
                                        &w.movement().walk_quad_rows());
}

bool dsp1_on_team(const World& w, std::uint32_t u1, std::size_t lt) {
    if (u1 == 0 || u1 > w.entities().all().size()) return false;
    return u1 == lt + 1 || w.entities().all()[u1 - 1].crew_leader_index1 == lt + 1;
}

// The gang-0 meetings' captured orders (seats apart) and seats.
// The week's entries as handed out, the lieutenant's own group from its meeting and
// every other order from the direct hand-out (0x496310 -> 0x4C8BB0; a crew meets only around its
// team record, 0x4C3DD0 -> 0x4DC340), which no longer passes through a meeting.
void dsp1_captured(const World& w, std::vector<CapturedOrder>& orders,
                   std::vector<CapturedOrder>* seats = nullptr) {
    std::vector<const goc::core::Meeting*> recs;
    for (const auto& m : w.meetings().meetings())
        if (m.gang == 0 && !m.done) recs.push_back(&m);
    for (const auto& m : w.meetings().direct_releases())
        if (m.gang == 0) recs.push_back(&m);
    for (const goc::core::Meeting* mp : recs) {
        const auto& m = *mp;
        for (const CapturedOrder& c : m.captured) {
            if (goc::core::is_squad_seat(c)) {
                if (seats) seats->push_back(c);
            } else {
                orders.push_back(c);
            }
        }
    }
}

// Books `n` crew-`crew` Extorts (one block each) on the lieutenant's own tab; returns the
// orders kept.
int dsp1_book(World& w, std::size_t lt, const goc::game::SetupSites& sites,
              const std::vector<std::pair<int, int>>& blocks, std::size_t& next_block, int n,
              int crew, std::size_t unit = SIZE_MAX) {
    int kept = 0;
    for (int k = 0; k < n && next_block < blocks.size(); ++k) {
        const auto [bx, by] = blocks[next_block++];
        const Order o = dsp1_extort_block(w, sites, bx, by, crew);
        if (w.plan_assign(0, unit == SIZE_MAX ? lt : unit, o) == goc::core::kRefusalNone) ++kept;
    }
    return kept;
}

// Runs until gang 0 holds no open meeting (the releases are done).
void dsp1_run_to_release(World& w, int max_steps = 20000) {
    for (int i = 0; i < max_steps; ++i) {
        bool open = false;
        for (const auto& m : w.meetings().meetings())
            if (m.gang == 0 && !m.done) open = true;
        if (!open) return;
        w.advance(0.03);
    }
}

int dsp1_rackets(const World& w, int g) {
    int n = 0;
    for (const auto& c : w.grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.racket_gang == g)
            ++n;
    return n;
}

}  // namespace

// Scene1's 3x3 band immediately west of HQ used to trim to 24 cells and
// consume all 24 slots for just ten shops. Check the actual booking, dial
// and the order handed to the crew, with the app's Crime.xtx loaded.
GOC_TEST(extort_time_scene1_west_band_survives_booking_and_dispatch) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && !game.lts.empty());
    if (!game.w || game.lts.empty()) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto lt = game.lts.front();
    const int bx = w.gangs()[0].hq_col / 5, by = w.gangs()[0].hq_row / 5;
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    o.crew = static_cast<std::uint8_t>(w.team_size(lt) + 1);
    o.area.resize(200, 160);
    for (int y = 5 * (by - 1); y < 5 * (by + 2); ++y)
        for (int x = 5 * (bx - 3); x < 5 * bx; ++x)
            if (sites.extort.test(x, y)) {
                if (o.dest_col == 0xFFFF) {
                    o.dest_col = static_cast<std::uint16_t>(x);
                    o.dest_row = static_cast<std::uint16_t>(y);
                }
                o.area.set(x, y);
            }
    EXPECT_EQ(o.area.count(), 48);
    EXPECT_EQ(w.plan_assign(0, lt, o), goc::core::kRefusalNone);
    EXPECT_EQ(w.team_time_used(0, lt), 8500);   // 13 shops, 6 blocks, 17 slots
    w.begin_working_week();
    std::vector<CapturedOrder> orders;
    dsp1_captured(w, orders);
    EXPECT(std::any_of(orders.begin(), orders.end(), [&](const CapturedOrder& c) {
        return c.order.kind == o.kind && c.order.area.bits == o.area.bits &&
               c.order.crew == o.crew && dsp1_on_team(w, c.unit_index1, lt);
    }));
}

// The same band in play: taken back, booked again smaller, saved and loaded in between, then
// a whole working week.
GOC_TEST(extort_time_scene1_west_band_cancel_edit_and_week) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && !game.lts.empty());
    if (!game.w || game.lts.empty()) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto lt = game.lts.front();
    const int bx = w.gangs()[0].hq_col / 5, by = w.gangs()[0].hq_row / 5;
    const auto band = [&](int first_block) {
        Order o;
        o.kind = OrderKind::ExtortBusiness;
        o.crew = static_cast<std::uint8_t>(w.team_size(lt) + 1);
        o.area.resize(200, 160);
        for (int y = 5 * (by - 1); y < 5 * (by + 2); ++y)
            for (int x = 5 * (bx - first_block); x < 5 * bx; ++x)
                if (sites.extort.test(x, y)) {
                    if (o.dest_col == 0xFFFF) {
                        o.dest_col = static_cast<std::uint16_t>(x);
                        o.dest_row = static_cast<std::uint16_t>(y);
                    }
                    o.area.set(x, y);
                }
        return o;
    };
    const Order whole = band(3), part = band(2);
    EXPECT(part.area.count() < whole.area.count());
    EXPECT_EQ(w.plan_assign(0, lt, whole), goc::core::kRefusalNone);
    const int full = w.team_time_used(0, lt);
    // Edit and Cancel take the entry out; the dial is free again.
    EXPECT(w.plan_remove(0, w.week_plan(0).entries.size() - 1));
    EXPECT_EQ(w.last_cancel_refusal(), goc::core::kRefusalNone);
    EXPECT_EQ(w.team_time_used(0, lt), 0);
    EXPECT_EQ(w.plan_assign(0, lt, part), goc::core::kRefusalNone);
    const int less = w.team_time_used(0, lt);
    EXPECT(less > 0 && less < full);
    EXPECT(w.plan_remove(0, w.week_plan(0).entries.size() - 1));
    EXPECT_EQ(w.plan_assign(0, lt, whole), goc::core::kRefusalNone);
    EXPECT_EQ(w.team_time_used(0, lt), full);
    // A save made while planning carries the same order at the same price.
    const std::string file = goctest::temp_fixture("goc_extort_time");
    EXPECT(goc::core::save_world_state(w, "Scene1", file));
    {
        auto back = dsp1_scene1();
        EXPECT(back.has_value());
        if (!back) return;
        wire_app_crime_table(*back);
        EXPECT(goc::core::load_world_state(*back, "Scene1", file));
        EXPECT_EQ(back->team_time_used(0, lt), full);
        EXPECT(back->week_plan(0).entries.back().order.area.bits == whole.area.bits);
    }
    // The week: which shops of the band get their confrontation, and when the last one does.
    std::set<std::pair<int, int>> shops, done;
    for (int y = 0; y < 160; ++y)
        for (int x = 0; x < 200; ++x)
            if (whole.area.test(x, y)) {
                const auto* c = w.grid()->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                shops.insert(c->master_col != 0xFFFF ? std::pair<int, int>{c->master_col, c->master_row}
                                                     : std::pair<int, int>{x, y});
            }
    EXPECT_EQ(shops.size(), 13u);
    std::vector<std::uint32_t> flags;
    for (const auto& [x, y] : shops)
        flags.push_back(w.grid()->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y))->order_flags);
    w.begin_working_week();
    std::uint64_t last = 0;
    int guard = 0;
    while (!w.planning() && ++guard < 2000000) {
        const std::uint64_t at = w.week_progress_ticks();
        std::size_t k = 0;
        for (const auto& s : shops) {
            const auto* c = w.grid()->at(static_cast<std::uint32_t>(s.first), static_cast<std::uint32_t>(s.second));
            if (!done.count(s) && (c->racket_gang == 0 || c->order_flags != flags[k])) {
                done.insert(s);
                last = at;
            }
            ++k;
        }
        w.advance(0.25);
    }
    std::printf("  %zu of %zu shops settled, the last at %.0f%% of the week, %d rackets\n", done.size(),
                shops.size(), 100.0 * static_cast<double>(last) / static_cast<double>(w.ticks_per_week()),
                dsp1_rackets(w, 0));
    EXPECT(done.size() > 10);   // ten was all that the old price let him book
    EXPECT(last * 5 > 2 * w.ticks_per_week());   // past Tuesday
}

// Six crew-1 Extorts on each lieutenant's tab: each order goes to a different man of his
// team (the rows' men), not all to the lieutenant.
GOC_TEST(dsp1_team_crew1_orders_each_go_to_a_different_man) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    int kept[2] = {};
    for (int t = 0; t < 2; ++t) kept[t] = dsp1_book(w, game.lts[t], sites, blocks, nb, 6, 1);
    w.begin_working_week();
    std::vector<CapturedOrder> cap;
    dsp1_captured(w, cap);
    for (int t = 0; t < 2; ++t) {
        std::set<std::uint32_t> men;
        int on_team = 0, extorts = 0;
        for (const CapturedOrder& c : cap) {
            if (c.order.kind != OrderKind::ExtortBusiness || !dsp1_on_team(w, c.unit_index1, game.lts[t]))
                continue;
            ++extorts;
            ++on_team;
            men.insert(c.unit_index1);
        }
        std::printf("  team %d (lt #%zu, %d men): kept %d, captured %d on %zu men\n", t,
                    game.lts[t], w.team_size(game.lts[t]), kept[t], extorts, men.size());
        EXPECT(kept[t] >= 4);
        EXPECT_EQ(extorts, kept[t]);
        EXPECT_EQ(static_cast<int>(men.size()), kept[t]);
        EXPECT(on_team == kept[t]);
    }
    // At the release each man holds his own Extort: no team man left idle beside them.
    dsp1_run_to_release(w);
    for (int t = 0; t < 2; ++t) {
        int working = 0;
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (!dsp1_on_team(w, static_cast<std::uint32_t>(i) + 1, game.lts[t])) continue;
            const auto* q = w.orders().queue(i);
            if (q && q->has_current() && q->current()->kind == OrderKind::ExtortBusiness) ++working;
        }
        std::printf("  team %d: %d men working an Extort after the release\n", t, working);
        EXPECT_EQ(working, kept[t]);
    }
}

// A crew-3 order spans three rows: its head takes the other two rows' men as his squad.
GOC_TEST(dsp1_crew3_order_takes_its_three_row_men) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    const std::size_t lt = game.lts[0];
    EXPECT_EQ(dsp1_book(w, lt, sites, blocks, nb, 1, 3), 1);
    EXPECT_EQ(dsp1_book(w, lt, sites, blocks, nb, 2, 1), 2);
    w.begin_working_week();
    std::vector<CapturedOrder> cap, seats;
    dsp1_captured(w, cap, &seats);
    std::uint32_t head1 = 0;
    for (const CapturedOrder& c : cap)
        if (c.order.crew == 3) head1 = c.unit_index1;
    std::printf("  crew-3 head #%u, %zu seats\n", head1 - 1, seats.size());
    EXPECT(dsp1_on_team(w, head1, lt));
    EXPECT_EQ(seats.size(), static_cast<std::size_t>(2));
    std::set<std::uint32_t> row_men{head1};
    for (const CapturedOrder& s : seats) {
        EXPECT(dsp1_on_team(w, s.unit_index1, lt));
        row_men.insert(s.unit_index1);
    }
    EXPECT_EQ(row_men.size(), static_cast<std::size_t>(3));
    // The crew-1 orders run on other men than the squad.
    for (const CapturedOrder& c : cap)
        if (c.order.crew == 1) EXPECT(row_men.count(c.unit_index1) == 0);
    dsp1_run_to_release(w);
    const Entity& h = w.entities().all()[head1 - 1];
    std::printf("  after the release: head squad %zu\n", h.squad.size());
    EXPECT_EQ(h.squad.size(), static_cast<std::size_t>(2));
    for (const CapturedOrder& s : seats)
        EXPECT(std::find(h.squad.begin(), h.squad.end(), s.unit_index1) != h.squad.end());
}

// A card with a preferred hood keeps its order on him (0x5B6900); the lieutenant's
// own cards go to the other men.
GOC_TEST(dsp1_preferred_hood_keeps_his_order) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    const std::size_t lt = game.lts[0];
    std::size_t pref = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && pref == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].crew_leader_index1 == lt + 1)
            pref = i;
    EXPECT(pref != SIZE_MAX);
    if (pref == SIZE_MAX) return;
    EXPECT_EQ(dsp1_book(w, lt, sites, blocks, nb, 1, 1, pref), 1);
    const int own = dsp1_book(w, lt, sites, blocks, nb, 3, 1);
    EXPECT_EQ(own, 3);
    const Order first_pref_area = dsp1_extort_block(w, sites, blocks[0].first, blocks[0].second, 1);
    w.begin_working_week();
    std::vector<CapturedOrder> cap;
    dsp1_captured(w, cap);
    int on_pref = 0, others = 0, rtb_pref = 0, rtb_other = 0;
    for (const CapturedOrder& c : cap) {
        if (!dsp1_on_team(w, c.unit_index1, lt)) continue;
        // r17: 0x48FF60 @0x491137 hands the preferred man's group a
        // Return-to-Base (0x403AD0(0, 1): no 0x20, the gang's +0x2D0) behind his records.
        if (c.order.kind == OrderKind::ReturnToBase) {
            EXPECT((c.order.flags & goc::core::kOrderReport) == 0);
            EXPECT((c.order.flags & goc::core::kOrderAutoIssued) != 0);
            if (c.unit_index1 == pref + 1) ++rtb_pref; else ++rtb_other;
            continue;
        }
        if (c.unit_index1 == pref + 1) {
            ++on_pref;
            EXPECT(c.order.dest_col == first_pref_area.dest_col &&
                   c.order.dest_row == first_pref_area.dest_row);
        } else {
            ++others;
        }
    }
    std::printf("  preferred #%zu holds %d, the rest %d\n", pref, on_pref, others);
    EXPECT_EQ(on_pref, 1);
    EXPECT_EQ(others, 3);
    EXPECT_EQ(rtb_pref, 1);   // one RTB for the preferred man, after his last record
    (void)rtb_other;          // whole-week leaders' RTBs (@0x4912FD): none with this booking
}

namespace {

// The week tick at which the first man of team 0 steps off the HQ cell after the commit,
// at speed level `level` (0 = 1X, 4 = 10X); the week runs paced (no fast-path clock).
std::uint64_t dsp1_leave_tick(int level) {
    Dsp1Game game = dsp1_week1();
    if (!game.w || game.lts.size() < 2) return 0;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    // The booking goes straight to its row man (0x496310 -> 0x4C8BB0; no
    // rendezvous unless the team record holds an order, 0x4C3DD0 -> 0x4DC340), so the first
    // step off the HQ is his own walk to the job: book a block he has to walk to (on the
    // nearest block his Extort ended inside 20000 week ticks without a step off the HQ cell).
    std::size_t nb = 4;
    dsp1_book(w, game.lts[0], sites, blocks, nb, 1, 1);
    const int hq_c = w.gangs()[0].hq_col, hq_r = w.gangs()[0].hq_row;
    w.begin_working_week();
    w.scheduler().set_speed_level(level);
    for (int i = 0; i < 200000 && !w.planning(); ++i) {
        w.advance(0.03);
        const auto& all = w.entities().all();
        for (std::size_t k = 0; k < all.size(); ++k) {
            if (!dsp1_on_team(w, static_cast<std::uint32_t>(k) + 1, game.lts[0])) continue;
            if (all[k].fine_col != hq_c || all[k].fine_row != hq_r) return w.week_progress_ticks();
        }
        if (w.week_progress_ticks() > 20000) break;
    }
    return 0;
}

}  // namespace

// P2: the crews leave the HQ at the same game time at 10X as at 1X. A flat per-tick walk
// plan budget held them ten times longer in game time at 10X (movement.cpp, the budget now
// scales with the tick's game time).
GOC_TEST(dsp1_crews_leave_the_hq_at_the_same_game_time_at_10x_and_1x) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const std::uint64_t t1 = dsp1_leave_tick(0);
    const std::uint64_t t10 = dsp1_leave_tick(4);
    std::printf("  first step off the HQ: 1X t=%llu, 10X t=%llu (week ticks)\n",
                static_cast<unsigned long long>(t1), static_cast<unsigned long long>(t10));
    EXPECT(t1 > 0 && t10 > 0);
    const long long d = static_cast<long long>(t10) - static_cast<long long>(t1);
    EXPECT(d < 100 && d > -100);
}

// Six crew-1 Extorts per team for the week (the playtest's two teams): the week's rackets.
// Before the fix the investigation harness read 26 in this set-up (all by the lieutenants).
GOC_TEST(dsp1_week_of_team_extorts_takes_more_rackets) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    int kept = 0;
    for (int t = 0; t < 2; ++t) kept += dsp1_book(w, game.lts[t], sites, blocks, nb, 6, 1);
    const int r0 = dsp1_rackets(w, 0);
    w.begin_working_week();
    w.scheduler().set_speed_level(4);
    for (int i = 0; i < 4000000 && !w.planning(); ++i) w.advance(0.03);
    const int gained = dsp1_rackets(w, 0) - r0;
    std::printf("  %d orders kept, %d men in the two teams: +%d rackets in the week\n", kept,
                w.team_size(game.lts[0]) + w.team_size(game.lts[1]) + 2, gained);
    EXPECT(gained > kept);
}

// W51L474 item 1: the retail drop arm loc_4909F7 (0x48FF60 @0x49145C) reached as retail reaches
// it. The team count (+0x1AC) and the pick pool are one +0x1A0 list, so the pool is never short
// of the rows; the failure is 0x49B540's: it returns null when no man's average score reaches 0
// (best starts at -1, strict >). Hoods with intelligence and masked skills 0 score 0 + noise*n,
// and a head with a wide spread (hostility 255, fear 0, intelligence 0, Organisation 0) draws
// noise <= -2 about 45% of the time; the first failed row pick uses the team record (v208), the
// second jumps to loc_4909F7 and the commit returns 0 with no row handed (0x496310 not reached).
GOC_TEST(w51l474_row_pick_failing_twice_aborts_the_commit_and_hands_no_row) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const std::size_t lt = game.lts[0];
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    int pool = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& m = all[i];
        if (m.kind == EntityKind::Person && m.alive && m.raw_tag == 29 &&
            m.crew_leader_index1 == lt + 1 && !m.parked && !m.held_list) {
            m.intelligence = 0;
            m.set_hood_skills({0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
            ++pool;
        }
    }
    EXPECT(pool >= 3);
    Entity& head = all[lt];
    head.attitude_hostility[0] = 255;
    head.attitude_fear[0] = 0;
    head.intelligence = 0;
    {
        auto sk = head.hood_skills();
        sk[9] = 0;
        head.set_hood_skills(sk);
    }
    const int rows = w.team_size(lt) + 1;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    const int kept = dsp1_book(w, lt, sites, blocks, nb, rows, 1);
    // Retail-rule re-stage (lane teamsched r3, main's merge-81 red): the score failure above is
    // a draw (noise <= -2 at 14 of 31) and the commit needs two of them, so whether the drop arm
    // is reached rode on the sim stream (merges 79-81 moved it: 8 rows handed). The rule pinned
    // is the drop arm itself: a null 0x49B540 pick - here every pool man leaves +0x1A0 for the
    // held list +0x1E0 after the booking, so each row pick finds no candidate (best stays -1)
    // - takes the team record once (v208) and the second null jumps to loc_4909F7 (@0x49145C):
    // the commit returns with no row handed. The score arm's null is pinned on its own with a
    // fixed draw (teamsched_w51l474_pool_pick_returns_null_when_no_average_reaches_zero).
    for (Entity& m : all)
        if (m.kind == EntityKind::Person && m.alive && m.raw_tag == 29 &&
            m.crew_leader_index1 == lt + 1 && !m.parked)
            m.held_list = true;
    w.begin_working_week();
    std::vector<CapturedOrder> cap;
    dsp1_captured(w, cap);
    int on_team = 0, on_record = 0;
    for (const CapturedOrder& c : cap)
        if (dsp1_on_team(w, c.unit_index1, lt)) {
            ++on_team;
            if (c.unit_index1 == lt + 1) ++on_record;
        }
    std::printf("  %d pool men, %d rows, %d kept at booking, %d handed (%d to the team record)\n",
                pool, rows, kept, on_team, on_record);
    EXPECT(kept >= rows - 1);
    // No row record goes out. A whole-week record ahead of the rows takes the team record (the
    // v208 latch: the team count is short of its crew) and 0x48FF60 hands it
    // itself (@0x4912E6) before the row loop; the first null row pick then reaches loc_4909F7.
    EXPECT_EQ(on_team - on_record, 0);
    EXPECT(on_record <= 1);
}

// Main's ruling (2): a squad member's own row orders are his own. The squad copy sits over
// them; once the head's crew order ends they run (0x4C5D70 -> 0x495770 -> 0x496310).
GOC_TEST(dsp1_squad_member_runs_his_own_orders_after_the_squad) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const std::size_t lt = game.lts[0];
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    EXPECT_EQ(dsp1_book(w, lt, sites, blocks, nb, 1, 3), 1);
    dsp1_book(w, lt, sites, blocks, nb, w.team_size(lt) + 3, 1);
    w.begin_working_week();
    std::vector<CapturedOrder> cap, seats;
    dsp1_captured(w, cap, &seats);
    // (lane teamsched) re-pin: the seat man's own records wait in his row of the team's
    // table (0x496310 hands one record per row group); was: queued under the squad copy at the
    // commit (the DSP1 pre-queue).
    std::uint32_t member = 0;
    for (const CapturedOrder& s : seats)
        for (const goc::core::TeamSchedule& t : w.team_schedules())
            for (const goc::core::TeamRow& r : t.rows) {
                if (r.man1 != s.unit_index1 || member != 0) continue;
                int recs = 0;
                for (const std::int16_t sl : r.slot) recs += sl != 0 ? 1 : 0;
                if (recs >= 2) member = s.unit_index1;
            }
    std::printf("  %zu seats; seat man with his own records: #%d\n", seats.size(),
                static_cast<int>(member) - 1);
    EXPECT(member != 0);
    if (member == 0) return;
    dsp1_run_to_release(w);
    std::printf("  after the release: squad leader #%d\n",
                static_cast<int>(w.entities().all()[member - 1].squad_leader1) - 1);
    bool own_ran = false;
    w.scheduler().set_speed_level(4);
    for (int i = 0; i < 200000 && !w.planning() && !own_ran; ++i) {
        w.advance(0.03);
        const auto* qq = w.orders().queue(member - 1);
        own_ran = qq && qq->has_current() &&
                  qq->current()->kind == OrderKind::ExtortBusiness &&
                  (qq->current()->flags & goc::core::kOrderAutoIssued) == 0 &&
                  w.entities().all()[member - 1].squad_leader1 == 0;
    }
    std::printf("  his own Extort ran as his own: %d (week tick %llu)\n", own_ran ? 1 : 0,
                static_cast<unsigned long long>(w.week_progress_ticks()));
    EXPECT(own_ran);
}

// (review r2): the human weekly 0x6D6860 moves nobody; a pool hood (no team) is not
// bound into a team at Begin, and he attends no muster.
GOC_TEST(dsp1_par4_pool_hood_stays_in_the_pool_at_begin) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].crew_leader_index1 == game.lts[1] + 1)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    all[hood].crew_leader_index1 = 0;   // demoted to the pool
    all[hood].head_index1 = 0;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    EXPECT_EQ(dsp1_book(w, game.lts[0], sites, blocks, nb, 2, 1), 2);
    w.begin_working_week();
    bool summoned = false;
    for (const auto& m : w.meetings().meetings())
        if (std::find(m.en_route.begin(), m.en_route.end(), hood + 1) != m.en_route.end() ||
            std::find(m.arrived.begin(), m.arrived.end(), hood + 1) != m.arrived.end())
            summoned = true;
    std::printf("  pool hood #%zu: crew %u, summoned %d\n", hood,
                w.entities().all()[hood].crew_leader_index1, summoned ? 1 : 0);
    EXPECT_EQ(w.entities().all()[hood].crew_leader_index1, 0u);
    EXPECT(!summoned);
}

// (review r2): a team hood who runs a shop is retail's posted class-28 head (0x495C00 at
// the commit; +0x150 bit 0): no row of his team, no muster, the weekly reset leaves him at his
// post (0x4C3AA0), and a sack keeps the shop hosted (0x4D93F0).
GOC_TEST(dsp1_par2_posted_hood_stays_at_his_post) {
    if (!dsp1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    Dsp1Game game = dsp1_week1();
    EXPECT(game.w.has_value() && game.lts.size() >= 2);
    if (!game.w || game.lts.size() < 2) return;
    World& w = *game.w;
    const std::size_t lt = game.lts[0];
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].crew_leader_index1 == lt + 1)
            hood = i;
    goc::core::Cell* shop = nullptr;
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    const int hq_c = w.gangs()[0].hq_col, hq_r = w.gangs()[0].hq_row;
    for (auto& c : grid->cells_mutable())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang == 0 &&
            (c.fine_col != hq_c || c.fine_row != hq_r) && !shop)
            shop = &c;
    EXPECT(hood != SIZE_MAX && shop != nullptr);
    if (hood == SIZE_MAX || !shop) return;
    const int people_before = w.team_size(lt);
    // C: +0x150 bit 0 exists only on the 0x160 / 0x284 records (0x525710), so
    // the man a cell names is the class-28 head 0x495C00 made of him, not a rank-29 hood.
    all[hood].raw_tag = 28;
    all[hood].type_index = 28;
    shop->runner_entity = static_cast<std::uint32_t>(hood) + 1;
    all[hood].fine_col = shop->fine_col;
    all[hood].fine_row = shop->fine_row;
    // The install (0x525710 @) makes the shop his home (+0x3E / +0x3F), which the
    // posted weekly (0x4C3AA0) stands him on; the fixture wrote only the cell's pointer.
    all[hood].home_col = static_cast<std::uint8_t>(shop->fine_col);
    all[hood].home_row = static_cast<std::uint8_t>(shop->fine_row);
    all[hood].has_home = true;
    const auto sites = dsp1_sites(w);
    const auto blocks = dsp1_blocks(w, sites);
    std::size_t nb = 0;
    dsp1_book(w, lt, sites, blocks, nb, 3, 1);
    w.begin_working_week();
    std::vector<CapturedOrder> cap;
    dsp1_captured(w, cap);
    bool his = false, summoned = false;
    for (const CapturedOrder& c : cap) his = his || c.unit_index1 == hood + 1;
    for (const auto& m : w.meetings().meetings())
        if (std::find(m.en_route.begin(), m.en_route.end(), hood + 1) != m.en_route.end())
            summoned = true;
    EXPECT(!his);
    EXPECT(!summoned);
    w.scheduler().set_speed_level(4);
    for (int i = 0; i < 4000000 && !w.planning(); ++i) w.advance(0.03);
    const Entity& h = w.entities().all()[hood];
    std::printf("  posted hood #%zu (team %d men): after the rollover at (%u,%u), shop (%u,%u), "
                "HQ (%d,%d)\n",
                hood, people_before, h.fine_col, h.fine_row, shop->fine_col, shop->fine_row,
                hq_c, hq_r);
    EXPECT(h.fine_col != hq_c || h.fine_row != hq_r);
    // The roster sack (0x6D87A0 -> 0x4D93F0): the gang keeps the shop, hosted.
    w.dismiss(hood);
    std::printf("  after the sack: runner %u, host gang %d\n", shop->runner_entity,
                w.debug_cell_host_gang(*shop));
    EXPECT_EQ(w.debug_cell_host_gang(*shop), 0);
}
