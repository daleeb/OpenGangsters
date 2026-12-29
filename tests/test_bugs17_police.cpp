// Raids and the court, B58.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>
#include "core/police/justice.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"
namespace fs = std::filesystem;
using namespace goc::core;
namespace {
std::optional<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}
int human(const World& w) { for (std::size_t g = 0; g < w.gangs().size(); ++g) if (w.gangs()[g].human) return static_cast<int>(g); return 0; }
Cell* site(World& w, int gang) {
    auto& grid = const_cast<CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises || c.master_col != 0xFFFF || c.closed_weeks != 0 || c.works_state != 0) continue;
        if (c.fine_col % 5 == 2 && c.fine_row % 5 == 2) continue;
        if (!w.debug_site_has_door(c.fine_col, c.fine_row)) continue;
        bool near = false;
        for (const Entity& e : w.entities().all())
            if (e.alive && e.raw_tag == 17) { const int d = std::max(std::abs(e.fine_col - static_cast<int>(c.fine_col)), std::abs(e.fine_row - static_cast<int>(c.fine_row))); if (d >= 8 && d <= 24) { near = true; break; } }
        if (!near) continue;
        if (!w.install_premises(c.fine_col, c.fine_row, 12, gang, 500)) continue;
        c.premises->status = 0;
        return &c;
    }
    return nullptr;
}
// mode 0: nothing happens on the way. 1: the building is on fire (works state 2) when the squad gets there. 2: its raze
// is already booked (0x80). 0x584940's phase 1 asks 0x609CF0 again at the door and turns round on a no.
void b57_raid(int mode) {
    auto w = scene1();
    if (!w) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    const int hg = human(*w);
    Cell* host = site(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    w->debug_run_ticks(2);
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map() && all[i].gang == hg && all[i].raw_tag == 28 && !all[i].arrested) man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 57; c.state = CrimeState::Solved; c.owner = 1; c.gang = hg; c.suspicion = 100;
    c.grace = w->justice().crime_window(57);
    c.col = static_cast<std::uint16_t>(host->fine_col); c.row = static_cast<std::uint16_t>(host->fine_row);
    w->justice().crimes_mutable().push_back(c);
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), std::size_t{1});
    const auto phase = [&] { const auto& q = w->raid_squads().squads(); return q.empty() ? -1 : static_cast<int>(q.front().phase); };
    const auto news = [&] {
        return std::count_if(w->orders().news_events().begin(), w->orders().news_events().end(), [](const auto& n) { return n.type == 8; });
    };
    const auto before = news();
    int entered = -1;
    for (int t = 0; t < 14000 && phase() >= 0; ++t) {
        if (phase() == 0) {   // the man sits in the building all the time
            w->orders().clear(man);
            w->movement().cancel_goto(man);
            all[man].fine_col = static_cast<std::uint16_t>(host->fine_col);
            all[man].fine_row = static_cast<std::uint16_t>(host->fine_row);
            if (mode == 1) host->works_state = 2;
            if (mode == 2) host->order_flags = static_cast<std::uint16_t>(host->order_flags | 0x80);
        } else if (entered < 0) {
            entered = t;
        }
        w->debug_run_ticks(1);
        if (entered >= 0 && phase() != 1) break;
    }
    EXPECT(entered >= 0);
    std::printf("  mode %d: %td raid records, raze booked %d, man held %d\n", mode, news() - before, (host->order_flags & 0x80) != 0, all[man].arrested);
    EXPECT_EQ(news() - before, mode == 0 ? 1 : 0);
    EXPECT_EQ((host->order_flags & 0x80) != 0, mode != 1);
    if (mode != 0) EXPECT(!all[man].arrested);
}
}  // namespace

GOC_TEST(b57_a_raid_tears_the_building_down) { b57_raid(0); }
GOC_TEST(b57_no_raid_on_a_burning_building) { b57_raid(1); }
GOC_TEST(b57_no_second_raid_on_a_booked_building) { b57_raid(2); }

// B58: 0x485030's not guilty ends the custody as well: he stands on the map in the planning behind it.
GOC_TEST(b58_a_man_found_not_guilty_is_free) {
    auto w = scene1();
    if (!w) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    const int hg = human(*w);
    auto& ents = const_cast<EntityStore&>(w->entities());
    w->set_ticks_per_week(400);
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size() && man == SIZE_MAX; ++i) {
        const Entity& e = ents.all()[i];
        if (e.kind == EntityKind::Person && e.on_map() && e.gang == hg && e.raw_tag >= 28 && e.raw_tag <= 29 && !e.arrested) man = i;
    }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    DefaultRng rng(5);
    const std::uint32_t s = w->justice().file_crime(0x12, ents, man, 0, ents.all()[man].fine_col, ents.all()[man].fine_row, w->grid(), rng);
    EXPECT(s != 0);
    for (auto& c : w->justice().crimes_mutable()) if (c.serial == s) c.suspicion = 20;
    { Entity& e = ents.all_mutable()[man]; e.wanted = e.custody = e.arrested = true; e.loyalty = 250; }
    w->justice().mark_suspect_captured(static_cast<std::uint32_t>(man) + 1);
    for (int k = 0; k < 14; ++k) {
        for (auto& e : ents.all_mutable()) if (e.kind == EntityKind::Person && e.raw_tag == 22) e.attitude_hostility[static_cast<std::size_t>(hg)] = 0;
        for (auto& c : const_cast<CityGrid&>(*w->grid()).cells_mutable()) c.occ_hostility[static_cast<std::size_t>(hg)] = 0;
        for (auto& c : w->justice().crimes_mutable()) if (c.serial == s) c.suspicion = std::min<int>(c.suspicion, 20);
        ents.all_mutable()[man].loyalty = 250;
        const_cast<std::vector<GangDef>&>(w->gangs())[static_cast<std::size_t>(hg)].attorney_index1 = 0;
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 40000) w->advance(0.002);
        const Entity& e = ents.all()[man];
        int st = -1, verdict = -1;
        for (const auto& c : w->justice().crimes()) if (c.serial == s) st = static_cast<int>(c.state);
        for (const auto& cc : w->justice().court_cases()) if (cc.crime_serial == s) verdict = static_cast<int>(cc.verdict);
        if (verdict < 1 || st < 6) continue;
        EXPECT(e.alive && e.on_map() && !e.arrested && !e.custody && !e.wanted);
        return;
    }
    EXPECT(false);   // no verdict in fourteen weeks
}
