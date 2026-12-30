// Order-system tests: queue contract,
// GoTo execution over the movement core, police patrol binding.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

GOC_TEST(orders_queue_contract) {
    goc::core::OrderQueue q;
    EXPECT(!q.has_current());
    goc::core::Order a;
    a.kind = goc::core::OrderKind::GoTo;
    goc::core::Order b;
    b.kind = goc::core::OrderKind::Patrol;
    q.assign(a);
    q.assign(b);
    EXPECT(q.has_current());
    EXPECT(q.current()->kind == goc::core::OrderKind::GoTo);
    EXPECT_EQ(q.pending_count(), 1u);
    q.complete_current();   // pop-front semantics (0x4C5D70)
    EXPECT(q.current()->kind == goc::core::OrderKind::Patrol);
    q.complete_current();
    EXPECT(!q.has_current());
    EXPECT_EQ(std::string(goc::core::order_name(goc::core::OrderKind::KillPerson)),
              std::string("Kill person"));
}

GOC_TEST(orders_goto_reaches_destination) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Pick an outdoor civilian and order it ~12 cells away (walkable dest).
    const auto& all = w->entities().all();
    std::size_t who = static_cast<std::size_t>(-1);
    int dest_c = -1, dest_r = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        // Find a walkable destination 12 cells east-ish.
        for (int dc = 12; dc >= 8 && dest_c < 0; --dc)
            for (int dr = -2; dr <= 2 && dest_c < 0; ++dr)
                if (w->movement().walkable(e.fine_col + dc, e.fine_row + dr)) {
                    dest_c = e.fine_col + dc;
                    dest_r = e.fine_row + dr;
                }
        if (dest_c >= 0) { who = i; break; }
    }
    EXPECT(who != static_cast<std::size_t>(-1));
    if (who == static_cast<std::size_t>(-1)) return;

    EXPECT(goctest::link_test_man(*w, who));
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    // Re-stage (round 6, site 2): Scene1's first outdoor person is a
    // class 28 / 31 gang head, whose GoTo exec 0x4CB870 ends a GoTo through 0x4C5D70 only with
    // 0x100 (the recode's kOrderNoDistract); a plain one becomes a Guard.
    if (all[who].raw_tag == 28 || all[who].raw_tag == 31) o.flags = goc::core::kOrderNoDistract;
    w->orders().assign(who, o);
    EXPECT(w->orders().queue(who) != nullptr);
    EXPECT(w->orders().queue(who)->has_current());

    // Poll in small slices and measure AT completion (afterwards the wander
    // systems legitimately move the person again).
    // Re-pin (gapmisc round 12): a gang head whose GoTo is over takes 0x4C3DD0's
    // idle arm, a new kind-0x10 order to 0x6E1350's spot, on his next update, so "the order is over"
    // is "the GoTo is no longer current" (the walk home follows), measured in 5-tick slices before
    // the walk home has taken him a cell.
    const auto goto_current = [&] {
        const auto* c = w->orders().queue(who)->current();
        return c && c->kind == goc::core::OrderKind::GoTo;
    };
    int dist = 9999;
    for (int slice = 0; slice < 800; ++slice) {
        w->debug_run_ticks(5);
        if (!goto_current()) {
            const auto& e = w->entities().all()[who];
            dist = std::max(std::abs(static_cast<int>(e.fine_col) - dest_c),
                            std::abs(static_cast<int>(e.fine_row) - dest_r));
            break;
        }
    }
    if (dist > 1)
        std::printf("  goto: completed %d cells from dest\n", dist);
    EXPECT(dist <= 1);                                  // arrived (or adjacent)
    EXPECT(!goto_current());                            // order completed
    // The next current order, when there is one, is his auto order home (never another GoTo).
    {
        const auto* c = w->orders().queue(who)->current();
        EXPECT(!c || (c->kind == goc::core::OrderKind::ReturnToBase &&
                      (c->flags & goc::core::kOrderAutoIssued) != 0));
    }
}

// (shape (b) — mode 0): a gang field
// unit whose order queue EMPTIES while standing on a drivable road cell
// is re-berthed off the traffic bands at the go-idle seam — retail's
// order pump actively manages idle stand placement (ReturnHome re-issue;
// walkable anchor perturbation), so idle men never camp the carriageway
// holding journey cars off their berths (the round-10 park-berth class).
// The recode's street pavement is a walk QUADRANT of the road cell (no
// stand-clear cells exist on the street grid), so the placement contract
// is sub-cell: the unit ends on a walkable quadrant's OUTER CORNER
// (sub 8/88) — ≥16 px clear of every car corridor (lane points 24/72,
// park bands 44/52, footprint across-half 14).
GOC_TEST(orders_go_idle_steps_clear_of_roadway) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // A human-side field unit (tags 28/29/31) — the class the capture
    // enumerated (idle gang hoods).
    std::size_t u = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang >= 0 &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31)) {
            u = i;
            break;
        }
    }
    EXPECT(u != static_cast<std::size_t>(-1));
    if (u == static_cast<std::size_t>(-1)) return;
    // The captured berth cell itself: the walkable roadway cell (109,51)
    // whose kerb quadrant held the wk-4 journey car off its park band.
    // Fall back to any walkable+drivable cell with a walkable quadrant
    // corner if the authored map ever moves.
    int rc = -1, rr = -1;
    const auto quad_corner_ok = [&](int c, int r) {
        return w->movement().ped_safe_at(c, r, 8, 8) ||
               w->movement().ped_safe_at(c, r, 8, 88) ||
               w->movement().ped_safe_at(c, r, 88, 8) ||
               w->movement().ped_safe_at(c, r, 88, 88);
    };
    if (goc::core::TrafficSystem::drivable(w->grid()->at(109, 51)) &&
        w->movement().walkable(109, 51) && quad_corner_ok(109, 51)) {
        rc = 109;
        rr = 51;
    }
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (rc >= 0) break;
        if (!goc::core::TrafficSystem::drivable(&c)) continue;
        if (!w->movement().walkable(c.fine_col, c.fine_row)) continue;
        if (!quad_corner_ok(c.fine_col, c.fine_row)) continue;
        rc = c.fine_col;
        rr = c.fine_row;
    }
    EXPECT(rc >= 0);
    if (rc < 0) return;
    EXPECT(goctest::link_test_man(*w, u));
    // Park the unit ON the park band (the captured holders' pose — ent
    // 3741 stood at sub (39,53), inside the 44-band corridor) and
    // complete a trivial order there (dest 0xFFFF completes at first
    // dispatch — the queue empties with the unit still on the roadway).
    all[u].fine_col = static_cast<std::uint16_t>(rc);
    all[u].fine_row = static_cast<std::uint16_t>(rr);
    all[u].sub_x = 39;
    all[u].sub_y = 53;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;   // no dest -> completes now
    w->orders().assign(u, o);
    w->debug_run_ticks(2);
    const auto& e = w->entities().all()[u];
    EXPECT(!w->orders().queue(u)->has_current());
    // The go-idle re-berth landed the unit on a walkable quadrant's
    // outer corner (or a rad-2 stand-clear cell on courtyard geometry):
    // clear of the lane points AND the kerb park bands either way.
    const bool corner_park =
        (e.sub_x == 8 || e.sub_x == 88) && (e.sub_y == 8 || e.sub_y == 88) &&
        w->movement().ped_safe_at(e.fine_col, e.fine_row, e.sub_x, e.sub_y);
    const bool cell_park =
        w->movement().stand_clear_of_traffic(e.fine_col, e.fine_row);
    EXPECT(corner_park || cell_park);
    EXPECT(std::abs(static_cast<int>(e.fine_col) - rc) <= 2);
    EXPECT(std::abs(static_cast<int>(e.fine_row) - rr) <= 2);
    if (corner_park) {
        // ≥16 px from every corridor band on both axes (bands 24-72,
        // box across-half 14 -> the corridor envelope is (10,86)).
        EXPECT(e.sub_x <= 9 || e.sub_x >= 87);
        EXPECT(e.sub_y <= 9 || e.sub_y >= 87);
    }
}

GOC_TEST(orders_police_patrol_beats) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // CHECKS14 JT1-CONSTABLE-BEAT re-pin: at the load only the authored sergeant beat
    // patrols. Retail deserializes the department as the file holds it (0x450F80 -> vt+0xC
    // 0x44D4F0: no roster draw); street duty comes from the formers of 0x56D5E0 step 11 at
    // the first pass. The stacked roster waits inside the stations as the pool. Was: >= 5
    // (the recode-only 2 + rand(5) "day-one beat" quota per station + the sergeant).
    std::size_t police_orders = 0, police_total = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.raw_tag != 17 && e.raw_tag != 18) continue;
        ++police_total;
        const auto* q = w->orders().queue(i);
        if (q && q->has_current() &&
            q->current()->kind == goc::core::OrderKind::Patrol)
            ++police_orders;
    }
    std::printf("  patrols=%zu of %zu police\n", police_orders, police_total);
    EXPECT_EQ(police_orders, 1u);   // the sergeant's authored beat only

    // After a patrol interval, beat officers walk but remain near their
    // anchors (radius 6 + slack); the reserve never leaves the station.
    // CHECKS14: the beat man is the tag-18 sergeant (was: the tag-17 quota men).
    std::vector<std::pair<int, int>> anchors(all.size(), {-1, -1});
    std::vector<bool> on_beat(all.size(), false);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].raw_tag != 17 && all[i].raw_tag != 18) continue;
        anchors[i] = {all[i].fine_col, all[i].fine_row};
        const auto* q = w->orders().queue(i);
        on_beat[i] = q && q->has_current() &&
                     q->current()->kind == goc::core::OrderKind::Patrol;
    }
    w->debug_run_ticks(3000);
    std::size_t moved = 0, strayed = 0, reserve_moved = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (anchors[i].first < 0) continue;
        const auto& e = w->entities().all()[i];
        const int d = std::max(std::abs(static_cast<int>(e.fine_col) - anchors[i].first),
                               std::abs(static_cast<int>(e.fine_row) - anchors[i].second));
        if (on_beat[i]) {
            if (d > 0) ++moved;
            // gaptraffic r20 re-pin: the rule, not a band. The beat man walks his section-15 beat
            // (OTGT blob A, 1 bit per 5 x 5 block; the Patrol exec's area point, 0x4CEF70 ->
            // 0x4D9280): every leg ends on a cell of a SET block, and he is never further from his
            // anchor than the beat reaches, + 2 (the pocket-exit hop). Was: d > 14, which the beat
            // (17 here) exceeds by the luck of the shared stream. First divergence (base 0bcc81a0):
            // round 19's police cars hold their kerb seats (0x614E10's tail, +0x2C bit 7;
            // 0x663EF0),
            // a van at (103,74) leaves its line beside them at tick 1221 and the stream
            // moves at 1253; the sergeant's next leg lands 16 cells out, inside his beat.
            const auto* pa = e.patrol_area.get();
            EXPECT(pa != nullptr && !pa->bits.empty());
            if (!pa || pa->bits.empty()) continue;
            int reach = 0;
            for (int br = 0; br < static_cast<int>(pa->h); ++br)
                for (int bc = 0; bc < static_cast<int>(pa->w); ++bc) {
                    if (!pa->has(bc, br)) continue;
                    const int dx = std::max(std::abs(bc * 5 - anchors[i].first),
                                            std::abs(bc * 5 + 4 - anchors[i].first));
                    const int dy = std::max(std::abs(br * 5 - anchors[i].second),
                                            std::abs(br * 5 + 4 - anchors[i].second));
                    reach = std::max(reach, std::max(dx, dy));
                }
            if (d > reach + 2) ++strayed;
            const auto wp = w->movement().walk_probe(i);
            if (wp.has_agent && wp.directed)
                EXPECT(pa->has(wp.dest_col / 5, wp.dest_row / 5));   // the leg ends in the beat
            std::printf("  beat: anchor (%d,%d) at (%d,%d) d=%d reach=%d\n", anchors[i].first,
                        anchors[i].second, static_cast<int>(e.fine_col), static_cast<int>(e.fine_row), d,
                        reach);
        } else if (d > 0) {
            ++reserve_moved;
        }
    }
    std::printf("  patrol: moved=%zu strayed=%zu reserve_moved=%zu\n", moved,
                strayed, reserve_moved);
    EXPECT_EQ(moved, 1u);        // the sergeant's beat is walking (was >= 3: the quota men)
    EXPECT_EQ(strayed, 0u);      // nobody leaves the beat's reach
    EXPECT_EQ(reserve_moved, 0u);   // the roster stays in the station
}

namespace {

// First LIVING field member of the human gang standing outdoors (walkable
// cell) — the wire assertions below need a human-gang reporter (the
// telegram builder only composes into the human inbox).
std::size_t find_human_gangster(goc::core::World& w) {
    std::size_t hg = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { hg = g; break; }
    if (hg == SIZE_MAX) return SIZE_MAX;
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (int outdoor = 1; outdoor >= 0; --outdoor)
        for (int tag : {29, 28, 31})
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto& e = all[i];
                if (e.kind != goc::core::EntityKind::Person || !e.alive)
                    continue;
                if (e.gang != static_cast<int>(hg) || e.raw_tag != tag)
                    continue;
                if (e.arrested || e.custody) continue;
                if (outdoor && !mv.walkable(e.fine_col, e.fine_row)) continue;
                return i;
            }
    return SIZE_MAX;
}

std::size_t gang_headcount(const goc::core::World& w, int g) {
    std::size_t n = 0;
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == g)
            ++n;
    return n;
}

bool composed_contains(const goc::core::World& w, const char* needle) {
    for (const auto& t : w.telegram_feed().composed())
        if (t.message.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

// = (round-8 P2): kind 0x0F is RECRUIT — the retail 0x4CF0A0
// body is the offer/pool-insert machine (orders.h adjudication note), the
// canonical 0xF name is "recruit" and the status row is
// "Recruiting". The old CombatAtDestination port must be gone: a picker
// Recruit issue travels, HIRES (roster grows, no combat) and wires the
// right order name.
GOC_TEST(orders_recruit_kind_adjudication) {
    using goc::core::OrderKind;
    EXPECT_EQ(static_cast<int>(OrderKind::Recruit), 0x0F);
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::Recruit)),
              std::string("Recruit"));
    // Neighbour pins — the 42-kind audit (verb table
    // rows around 0xF; the rest of the table is pinned by usage tests).
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::Patrol)),
              std::string("Patrol"));
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::ReturnToBase)),
              std::string("Return to base"));
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::ExportGoods)),
              std::string("Export goods"));
}

GOC_TEST(orders_recruit_executor_hires_no_combat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    const std::size_t rec = find_human_gangster(*w);
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    EXPECT(goctest::link_test_man(*w, rec));
    const int g = all[rec].gang;
    all[rec].intimidation = 128;         // mid-scale recruiter (roll gate)
    w->debug_set_gang_budget(static_cast<std::size_t>(g), 500);

    // Destination: a walkable spot a few cells away. RE-PIN: the old
    // pin hired from the retired roll-anywhere "local pool"; free agents
    // now exist only where the weekly supply (0x661160) stations them, so
    // the test stations three free hoods (gang code 15) on the spot itself
    // — what the supply pass does at a recruiting site.
    // S25 set-up re-pin (main's approval): 0x4CF0A0 ph3 sweeps the occupant chain
    // of the type 1..10 building at the order's cell (a street cell finds nobody) and refuses a
    // hood whose top skill passes (40 + Intelligence) / 4. The spot is the nearest
    // type-3 master with no free man on it, the three hoods on it with low skills.
    int dest_c = -1, dest_r = -1, best = 1 << 30;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int d = std::abs(c.fine_col - all[rec].fine_col) +
                      std::abs(c.fine_row - all[rec].fine_row);
        if (d < 3 || d >= best) continue;
        bool held = false;
        for (const auto& e : all)
            if (e.kind == goc::core::EntityKind::Person && e.gang < 0 &&
                (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29) &&
                e.fine_col == c.fine_col && e.fine_row == c.fine_row)
                held = true;
        if (held) continue;
        best = d;
        dest_c = c.fine_col;
        dest_r = c.fine_row;
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    for (int k = 0; k < 3; ++k) {
        goc::core::Entity fa;
        fa.id = 0xFA000000u + static_cast<std::uint32_t>(k);
        fa.kind = goc::core::EntityKind::Person;
        fa.raw_tag = 29;
        fa.source_section = 0xFE;
        fa.gang = -1;
        fa.fine_col = static_cast<std::uint16_t>(dest_c);
        fa.fine_row = static_cast<std::uint16_t>(dest_r);
        fa.intelligence = 40;
        fa.stealth = fa.intimidation = fa.firearms = fa.business = fa.organisation = 10;
        fa.skills_aux = {6, 7, 8, 9, 10};
        ents.add(fa);
    }

    const std::size_t before = gang_headcount(*w, g);
    std::vector<bool> alive0(ents.all().size());
    for (std::size_t i = 0; i < ents.all().size(); ++i)
        alive0[i] = ents.all()[i].alive;

    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    // Exercise the named start wire with the player's Priority box checked.
    // A silent recruit has no start wire (see telegram_order_reports_lifecycle).
    o.flags = goc::core::kOrderReport | goc::core::kOrderAggressive;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->telegram_feed().composed().clear();
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    int t = 0;
    for (; t < 3000 && w->orders().queue(rec)->has_current(); ++t)
        w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(rec)->has_current());

    const std::size_t after = gang_headcount(*w, g);
    std::size_t deaths = 0;
    for (std::size_t i = 0; i < alive0.size(); ++i)
        if (alive0[i] && !w->entities().all()[i].alive) ++deaths;
    std::printf("  recruit: %d ticks, roster %zu -> %zu, deaths %zu\n", t,
                before, after, deaths);
    // (re-pinned on main's approval): 0x4CF0A0 has no human arm - the men go
    // on the human's +0x27C list and wait for his hire screen.
    EXPECT_EQ(after, before);
    EXPECT(after <= before + 5);     // retail's 5-per-visit cap
    EXPECT_EQ(w->recruit_list(static_cast<std::size_t>(g)).size(), std::size_t{3});
    EXPECT_EQ(deaths, 0u);           // NO combat anywhere (the old sweep)
    // The wire names the right order (the round-8 filing showed "I'm about
    // to start the Combat at destination order" here).
    EXPECT(composed_contains(*w, "the Recruit order"));
    EXPECT(!composed_contains(*w, "Combat at destination"));

    // A spot with no free agent hires NOBODY now (the old fallback
    // minted hoods there) — the order reports failure.
    o.dest_col = static_cast<std::uint16_t>(all[rec].fine_col);
    o.dest_row = static_cast<std::uint16_t>(all[rec].fine_row);
    w->orders().clear_feedback();
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    bool failed = false;
    for (int k = 0; k < 3000 && w->orders().queue(rec)->has_current(); ++k) {
        w->debug_run_ticks(1);
        for (const auto& fb : w->orders().feedback())
            if (fb.kind == goc::core::OrderKind::Recruit) failed = true;
    }
    EXPECT(!w->orders().queue(rec)->has_current());
    EXPECT_EQ(gang_headcount(*w, g), after);
    // The human's order runs the S24 area form (a one-cell area); 0x4CF0A0
    // ph0 with no cell left ends (0x1400 | 1) with no Msg_OrderFailed.
    EXPECT(!failed);
}

// The weekly recruitment-site supply (0x661160) keeps each site's
// quota of FREE agents on its anchor — accountancy kind 0 x1 / 67 x5, law
// firm 70 x1, gyms/pool halls 57/91 x2 hoods, docks 124 x5 hoods, the
// Courthouse (type-8 sub-kind 1) x5 lawyers, the Employment Exchange
// (sub-kind 2) x5 hoods; one anchor per municipal building.
GOC_TEST(population_recruit_site_supply_quotas_ai11) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    const auto step = [&]() {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    };
    step();
    struct Want { bool civic; int key, keep, tag; };
    static const Want kWant[] = {{false, 57, 2, 29}, {false, 91, 2, 29},
                                 {false, 124, 5, 29}, {true, 1, 5, 27},
                                 {true, 2, 5, 29}};
    int sites = 0, short_sites = 0;
    const auto& grid = *w->grid();
    for (const auto& c : grid.cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const Want* hit = nullptr;
        for (const Want& wt : kWant) {
            // Re-pin: GetType 3 only (0x66155D; type 9 is never a site).
            if (!wt.civic && c.type == 3 && c.biz_kind == wt.key)
                hit = &wt;
            if (wt.civic && c.type == 8 && c.civic_kind == wt.key) {
                // only the building's anchor (first same-sub-kind cell in
                // the block) is a site
                const std::size_t blk = grid.cell_index_of(c) / 25;
                bool first = true;
                for (int sub = 0; sub < 25; ++sub) {
                    const auto& s = grid.cells()[blk * 25 +
                                                 static_cast<std::size_t>(sub)];
                    if (&s == &c) break;
                    if (s.type == 8 && s.civic_kind == c.civic_kind)
                        first = false;
                }
                if (first) hit = &wt;
            }
        }
        if (!hit) continue;
        // Re-pin: a site failing the 0x609CF0 road-exit gate is
        // never stocked.
        if (!w->debug_site_has_door(c.fine_col, c.fine_row)) continue;
        ++sites;
        int free_here = 0, class_here = 0;
        for (const auto& e : w->entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive ||
                e.gang >= 0 || e.fine_col != c.fine_col ||
                e.fine_row != c.fine_row)
                continue;
            if (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29)
                ++free_here;
            if (e.raw_tag == hit->tag) ++class_here;
        }
        if (free_here < hit->keep) ++short_sites;
        EXPECT(class_here >= 1);   // the site's own class is present
    }
    std::printf("  %d recruiting sites stocked (%d short)\n", sites,
                short_sites);
    EXPECT(sites >= 1);
    EXPECT_EQ(short_sites, 0);
}

// Round-8 soak obs-1a: an attacker who DIES mid-order must not wire
// starting/completed reports from his own corpse (retail: a dead person's
// exec never reaches the 0x4C5D70 completion site).
GOC_TEST(orders_dead_sender_reports_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    const std::size_t thug = find_human_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;

    // Queue an order, then kill the sender before the next tick: neither
    // the starting nor the completed wire may fire; the queue clears.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = all[thug].fine_col;
    o.dest_row = all[thug].fine_row;
    w->telegram_feed().composed().clear();
    w->orders().clear(thug);
    w->debug_run_ticks(1);   // settle the clear's generation bump
    w->telegram_feed().composed().clear();
    w->orders().assign(thug, o);
    all[thug].alive = false;
    w->debug_run_ticks(4);
    EXPECT(w->orders().queue(thug) == nullptr ||
           !w->orders().queue(thug)->has_current());
    EXPECT(!composed_contains(*w, "about to start"));
    EXPECT(!composed_contains(*w, "I've completed"));
    all[thug].alive = true;   // leave the scene tidy for later tests
}
