// (2026-11-13): the pacing stack on lane/s13 (onward).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;

bool s21_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> s21_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& s21_people(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t s21_first_ai_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

// Every order gang g holds after a think: the crew meetings' captured lists plus the
// directly released queues (test_lane_b3.cpp's orders_of).
std::vector<goc::core::Order> s21_orders_of(const goc::core::World& w, int g) {
    std::vector<goc::core::Order> out;
    const auto& all = w.entities().all();
    for (const auto& mt : w.meetings().meetings())
        for (const auto& c : mt.captured)
            if (c.unit_index1 > 0 && c.unit_index1 <= all.size() &&
                all[c.unit_index1 - 1].gang == g)
                out.push_back(c.order);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang != g) continue;
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (!q) continue;
        if (q->current()) out.push_back(*q->current());
        for (const auto& o : q->pending()) out.push_back(o);
    }
    return out;
}

}  // namespace

// S21: an AI gang's task-6 Buy and Set Up orders carry no money. 0x6937D0
// builds each through the factory 0x6751F0 (thunk 0x4075E0) and writes only the cell
// (+0x18 / +0x1A) and, for a Set Up,
// the mode / kind / host bytes +0x4C..+0x50. The order's money word
// (task order +0x24, the 0x4C order's +0x1C) is the one the base ctor 0x566900 zeroes
// (`this[7] = 0`, L28); the bribe planter 0x4B1360 L137 and the DeliverMoney planter
// 0x4B35F0 L63 write it, task 6 never does. The quote is charged to the +0x518 budget at plan time
// only.
//Retail's two C10 runs book +0x508 = 0 for every AI gang in every week
// (the lanes), with task 6 planting about one Buy or Set Up a week per gang.
GOC_TEST(s21_task6_orders_carry_no_money) {
    if (!s21_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int planted = 0, priced = 0;
    for (int profile = 1; profile <= 2; ++profile) {
        auto w = s21_scene1();
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        const std::size_t g = s21_first_ai_gang(*w);
        EXPECT(g != SIZE_MAX);
        if (g == SIZE_MAX) return;
        w->debug_set_gang_cash(g, 200000);
        w->debug_set_gang_budget(g, 200000);
        // GainMoney's rows 1 and 2 (0x7BAE68) put task 6 first (sweep14_unwatched_task6_buys_a_shop).
        const_cast<std::vector<goc::core::GangDef>&>(w->gangs())[g].profile[2] =
            static_cast<std::uint8_t>(profile);
        w->debug_run_gang_ai();
        for (const goc::core::Order& o : s21_orders_of(*w, static_cast<int>(g))) {
            if (o.kind != OrderKind::BuyPremises && o.kind != OrderKind::SetUpBusiness) continue;
            ++planted;
            if (o.money != 0) ++priced;
        }
    }
    std::printf("  task-6 Buy / Set Up orders %d, with money %d\n", planted, priced);
    EXPECT(planted >= 1);
    EXPECT_EQ(priced, 0);
}

// S21: the money-less AI Buy settles for nothing. 0x4CC8F0 charges the order's own word
// (`+0x514 -= a2+0x1C`, `+0x508 += a2+0x1C`) and the debrief 0x49B700
// case 6 gates it on `treasury >= that word`, so a card with no money takes the shop
// and moves no cash. The quote fallback stays for the book's own cards (bizops tests).
GOC_TEST(s21_ai_buy_with_no_money_takes_the_shop_free) {
    if (!s21_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s21_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s21_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto& all = s21_people(*w);
    std::size_t thug = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == 29) {
            thug = i;
            break;
        }
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    goc::core::Cell* target = nullptr;
    for (auto& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.runner_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.closed_weeks != 0) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    {
        auto& mv = w->movement();
        bool parked = false;
        for (int r = 1; r <= 5 && !parked; ++r)
            for (int dy = -r; dy <= r && !parked; ++dy)
                for (int dx = -r; dx <= r && !parked; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    const int c = target->fine_col + dx, rr = target->fine_row + dy;
                    if (!mv.walkable(c, rr)) continue;
                    all[thug].fine_col = static_cast<std::uint16_t>(c);
                    all[thug].fine_row = static_cast<std::uint16_t>(rr);
                    parked = true;
                }
        EXPECT(parked);
    }
    w->debug_set_gang_cash(g, 50000);
    const std::int64_t cash0 = w->gangs()[g].cash;
    const std::int64_t setup0 = w->gangs()[g].ledger.setup_paid;
    goc::core::Order buy;
    buy.kind = OrderKind::BuyPremises;
    buy.flags = goc::core::kOrderAutoIssued;
    buy.dest_col = target->fine_col;
    buy.dest_row = target->fine_row;
    buy.money = 0;
    w->orders().clear(thug);
    w->orders().assign(thug, buy);
    // (main's ruling): 12000, not 3000. BuyPremises hands the shop's
    // street door to the 0x4BFE00 gate, which wants the gang car once it stands
    // over 1800 fine units from the door; the route has existed since the
    // 0x5F6880 median fix, so he walks to the car and drives
    // back (a scratch probe buys at about tick 10,748). Before that fix he only
    // walked because the cut lane net made plan_route refuse.
    // (main-approved): the AI card's buyer stands posted at phase 4
    // with the order alive (0x4CC470 @0x4CC7D2 / @0x4CC8A4) until the rollover's report
    // settles it (0x4C7DE0 case 6 @0x4C7EDB -> 0x4CC8F0); the walk stops at the post.
    const auto posted = [&] {
        const goc::core::Order* cur = w->orders().queue(thug)->current();
        return cur && cur->phase() == 4;
    };
    for (int t = 0; t < 12000 && w->orders().queue(thug)->has_current() && !posted(); ++t)
        w->debug_run_ticks(1);
    w->debug_settle_week_buys();
    std::printf("  runner g%d, cash %lld -> %lld, setup lane +%lld\n",
                static_cast<int>(target->runner_gang), static_cast<long long>(cash0),
                static_cast<long long>(w->gangs()[g].cash),
                static_cast<long long>(w->gangs()[g].ledger.setup_paid - setup0));
    EXPECT_EQ(static_cast<int>(target->runner_gang), static_cast<int>(g));
    EXPECT_EQ(w->gangs()[g].ledger.setup_paid, setup0);
}

// S21: the AI's weapon and car buys move the treasury and the +0x518 budget and book no lane.
// Task 45 0x4B76B0 writes `v2[325]` (+0x514) and `v2[326]` (+0x518) only; task 46 0x4B79B0
// the same pair. The +0x500 lane's writers are the bribes 0x4DD6A0 and
// 0x75F940. Retail g1 / g3 book +0x500 = 0 every week of C10 run 2 while their
// treasury falls 5,500 / 8,900 a week below legal + illegal - wages - levy.
GOC_TEST(s21_ai_weapon_and_car_buys_book_no_lane) {
    if (!s21_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s21_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s21_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_set_gang_need_vehicles(g, true);
    const std::int64_t cash0 = w->gangs()[g].cash;
    const std::int64_t budget0 = w->gangs()[g].ledger.ai_budget;
    const std::int64_t buys0 = w->gangs()[g].ledger.purchases_paid;
    w->debug_run_ai_purchases(g);
    const std::int64_t spent = cash0 - w->gangs()[g].cash;
    std::printf("  spent %lld, budget -%lld, purchases lane +%lld\n",
                static_cast<long long>(spent),
                static_cast<long long>(budget0 - w->gangs()[g].ledger.ai_budget),
                static_cast<long long>(w->gangs()[g].ledger.purchases_paid - buys0));
    EXPECT(spent > 0);
    EXPECT_EQ(budget0 - w->gangs()[g].ledger.ai_budget, spent);
    EXPECT_EQ(w->gangs()[g].ledger.purchases_paid, buys0);
}

// S21, restaged by lane ACB1 (ACB1.2 / ACB1.4): the judge bribe
// needs one of the gang's own men in the dock. Retail's judge bribe is task 40 A Case
// 0x4B2150's rank-4 arm (@0x4B21FD): task 34 0x4B2E90's second arm (@0x4B3007) plants a 40 per
// court record (city+0x6F20) not yet taken whose verdict roll 0x484670 reads guilty, ranked
// by the gang's own suspects on the crime (+0x10): the command (class 30) -> 4. Rank 4 runs
// 36 on the judge (+0x30), which books the lawyer's kind-41 order (0x4B3970 -> 0x75F940; with
// no lawyer it plants 39). With no man of the gang on the crime the rank stays 0 and the 40
// does nothing. (34's first arm bribes investigation details, not judges - the staged block's
// "any case against the gang" judge bribe was a misread.)
GOC_TEST(s21_judge_bribe_needs_a_defendant_of_the_gang) {
    if (!s21_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int booked[2] = {0, 0};
    std::int64_t paid[2] = {0, 0};
    for (int docked = 0; docked <= 1; ++docked) {
        auto w = s21_scene1();
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        const std::size_t g = s21_first_ai_gang(*w);
        EXPECT(g != SIZE_MAX);
        if (g == SIZE_MAX) return;
        auto& all = s21_people(*w);
        std::uint32_t judge1 = 0, da1 = 0, other1 = 0;
        std::vector<std::uint32_t> jurors;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != EntityKind::Person || !all[i].alive) continue;
            const auto i1 = static_cast<std::uint32_t>(i) + 1;
            if (judge1 == 0 && all[i].raw_tag == 21) judge1 = i1;
            if (da1 == 0 && all[i].raw_tag == 22) da1 = i1;
            if (other1 == 0 && all[i].raw_tag == 29 && all[i].gang >= 0 &&
                all[i].gang != static_cast<int>(g))
                other1 = i1;
        }
        // The jury is 12 keepers' cells.
        w->justice().set_grid(w->grid());
        for (const std::uint32_t ref : w->justice().juror_pool())
            if (jurors.size() < 12) jurors.push_back(ref);
        const std::uint32_t boss1 = w->designated_boss_index1(g);
        EXPECT(judge1 != 0 && da1 != 0 && other1 != 0 && boss1 != 0 && jurors.size() == 12);
        if (judge1 == 0 || da1 == 0 || other1 == 0 || boss1 == 0 || jurors.size() < 12) return;
        for (const std::uint32_t j1 : jurors)
            const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()[j1 - 1].occ_hostility[g] = 255;
        all[da1 - 1].attitude_hostility[g] = 255;
        goc::core::CrimeEvent c;
        c.serial = 999001;
        c.order_type = 0x1A;
        c.state = goc::core::CrimeState::InCourt;
        c.gang = static_cast<int>(g);
        c.suspicion = 2000;   // guilty at any defence
        c.suspects.push_back(docked ? boss1 : other1);
        c.judge_index1 = judge1;
        c.attorney_index1 = da1;
        c.jurors = jurors;
        w->justice().crimes_mutable().push_back(c);
        goc::core::CourtCase r;
        r.state = 1;
        r.timer = 4;
        r.docket = 1;
        r.crime_serial = 999001;
        w->justice().court_cases_mutable().push_back(r);
        w->debug_set_gang_cash(g, 200000);
        w->debug_set_gang_budget(g, 200000);
        const std::int64_t b0 = w->gangs()[g].ledger.purchases_paid;
        w->debug_run_gang_ai();
        const std::uint32_t li1 = w->gangs()[g].attorney_index1;
        if (const goc::core::OrderQueue* q = li1 ? w->orders().queue(li1 - 1) : nullptr) {
            const auto hit = [&](const goc::core::Order& o) {
                return o.kind == goc::core::OrderKind::BribeOfficial && o.target_index1 == judge1;
            };
            if (q->has_current() && hit(*q->current())) booked[docked] = 1;
            for (const goc::core::Order& o : q->pending())
                if (hit(o)) booked[docked] = 1;
        }
        // No lawyer: the judge's 36 is kept with its 39 below it.
        std::vector<const goc::core::GangTask*> stack{w->debug_strategy(g).root.get()};
        while (!stack.empty()) {
            const goc::core::GangTask* t = stack.back();
            stack.pop_back();
            if (!t) continue;
            if (li1 == 0 && t->type == 36 && t->pC == 0x15 &&
                t->p8 == static_cast<int>(judge1))
                booked[docked] = 1;
            for (const auto& ch : t->children) stack.push_back(ch.get());
        }
        paid[docked] = w->gangs()[g].ledger.purchases_paid - b0;
    }
    std::printf("  judge bribe booked / paid: no man in the dock %d / %lld, his command in the "
                "dock %d / %lld\n", booked[0], static_cast<long long>(paid[0]), booked[1],
                static_cast<long long>(paid[1]));
    EXPECT_EQ(booked[0], 0);
    EXPECT_EQ(paid[0], 0);
    EXPECT_EQ(booked[1], 1);
    EXPECT_EQ(paid[1], 0);   // booked, not paid: the answer pays (0x75F940)
}
