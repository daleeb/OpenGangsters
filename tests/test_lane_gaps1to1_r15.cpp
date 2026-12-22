// Lane gaps1to1 round 15: retail-rule pins (" round 15").
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/crew_list.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity> six_men() {
    std::vector<Entity> v(6);
    for (Entity& e : v) {
        e.kind = EntityKind::Person;
        e.gang = 0;
    }
    return v;
}

}  // namespace

// GT1: city +2EC4 skips an employer's +13C and +15C members
// (0x664BF7 / 0x664C30). The fall runs once on the person tick
// (0x6D7D0C / 0x6D7DAC), never again on the intervening light tick.
GOC_TEST(gt1_pool_and_parked_falls_advance_once_per_person_update) {
    if (!install_present()) { std::printf("  (skipped: no install)\\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->reanchor_systems();
    auto& store = w->entities_mutable();
    auto& lists = w->gang_lists_mutable(0);
    const auto first = store.size();
    for (bool parked : {false, true}) {
        Entity man;
        man.kind = EntityKind::Person;
        man.raw_tag = 29;
        man.type_index = 29;
        man.gang = 0;
        man.no_employer = false;
        man.alive = true;
        man.parked = parked;
        store.add(man);
        (parked ? lists.parked : lists.pool).add(static_cast<std::uint32_t>(store.size()));
    }
    const auto members = w->debug_gang_update_order(0);
    for (auto i : {first, first + 1}) {
        EXPECT_EQ(std::count(members.begin(), members.end(), i), 1);
        auto& e = store.all_mutable()[i];
        e.alive = false;
        e.action = 23;
        e.falling = true;
        e.frame = 0;
    }
    const auto order = w->debug_person_update_order();
    for (auto i : {first, first + 1}) EXPECT_EQ(std::count(order.begin(), order.end(), i), 1);
    goc::core::DefaultRng rng(1);
    for (bool person_tick : {true, false}) {
        w->orders().set_person_update(person_tick);
        w->orders().tick_prelude(w->movement(), store, rng);
        for (auto i : {first, first + 1}) {
            EXPECT(store.all()[i].falling);
            EXPECT_EQ(store.all()[i].frame, 1);
        }
    }
}

// 0x663EF0: +2EC4 updates a missing man through a non-null
// link. With none, control advances without calling vt+4C.
GOC_TEST(ext4_unlinked_man_skips_the_fallback_pass) {
    World w;
    auto& all = w.entities_mutable().all_mutable();
    all = six_men();
    for (auto& e : all) {
        e.raw_tag = 29;
        e.no_employer = true;
    }
    all[1].head_index1 = 6;
    all[2].crew_leader_index1 = 6;
    all[3].no_employer = false;
    all[4].raw_tag = 16;
    all[4].gang = -1;
    const auto order = w.debug_person_update_order();
    const auto visits = [&](std::size_t i) {
        return std::count(order.begin(), order.end(), i);
    };
    EXPECT_EQ(visits(0), 0);
    EXPECT_EQ(visits(1), 1);
    EXPECT_EQ(visits(2), 1);
    EXPECT_EQ(visits(3), 1);
    EXPECT_EQ(visits(4), 1);
    EXPECT_EQ(visits(5), 0);
}

// (0x663EF0): the newspaper orgs +0x44 are walked between the spies +0x144 and the
// D.A.s +0x104: the orgs' slot comes after every spy and before every D.A. / judge / free hood / gang man.
GOC_TEST(gaps1to1_r15_the_orgs_update_between_the_spies_and_the_das) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    const auto& all = w->entities().all();
    std::size_t slot = SIZE_MAX;
    const std::vector<std::size_t> ord = w->debug_person_update_order(&slot);
    EXPECT(slot != SIZE_MAX && slot <= ord.size());
    std::vector<std::size_t> pos(all.size(), 0);
    for (std::size_t k = 0; k < ord.size(); ++k) pos[ord[k]] = k;
    std::size_t nda = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && (all[i].raw_tag == 22 || all[i].raw_tag == 21)) {
            ++nda;
            EXPECT(pos[i] >= slot);
        }
    EXPECT(nda > 0);
    for (const auto& sp : w->spy_patrol().spies())
        if (sp.entity_index < all.size()) EXPECT(pos[sp.entity_index] < slot);
    EXPECT(slot > 0);
}

// A head's +0x114 is the order retail's 0x40385F appended the men in (tail, append-unique):
// not store order. A man relinked under the same head keeps his place; one unlinked and linked again goes on at the tail.
GOC_TEST(gaps1to1_r15_the_crew_list_is_the_insertion_order) {
    std::vector<Entity> v = six_men();
    goc::core::link_head(v, 4, 1);
    goc::core::link_head(v, 2, 1);
    goc::core::link_head(v, 3, 1);
    const std::vector<std::uint32_t> a = goc::core::crew_list(v, 1);
    EXPECT_EQ(a.size(), 3u);
    if (a.size() == 3) { EXPECT_EQ(a[0], 5u); EXPECT_EQ(a[1], 3u); EXPECT_EQ(a[2], 4u); }
    goc::core::link_head(v, 2, 1);   // already on the list: keeps his place
    EXPECT_EQ(goc::core::crew_list(v, 1)[1], 3u);
    goc::core::link_head(v, 2, 0);
    goc::core::link_head(v, 2, 1);   // appended afresh: the tail
    const std::vector<std::uint32_t> b = goc::core::crew_list(v, 1);
    EXPECT_EQ(b.size(), 3u);
    if (b.size() == 3) { EXPECT_EQ(b[0], 5u); EXPECT_EQ(b[1], 4u); EXPECT_EQ(b[2], 3u); }
    // The v97 tail stores pairs in index order. A legacy pair has no v285
    // stamp. Preserve both unstamped entries ahead of subsequent appends.
    v[5].head_index1 = 1;
    v[5].head_seq = 0;
    v[1].head_index1 = 1;
    v[1].head_seq = 0;
    const auto mixed = goc::core::crew_list(v, 1);
    EXPECT((mixed == std::vector<std::uint32_t>{2, 6, 5, 4, 3}));
}

// 0x6D93B0 /95-103 and 0x4C3DD0. The head's
// nested crew can be the reverse of the lieutenant's own roster.
GOC_TEST(ext61_nested_head_order_rebuilds_after_reappend) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& es = w->entities_mutable();
    auto& all = es.all_mutable();
    const auto add = [&](unsigned tag, unsigned type, std::uint32_t lt) {
        Entity e{};
        e.kind = EntityKind::Person;
        e.alive = true;
        e.gang = 0;
        e.source_section = 0xfe;
        e.raw_tag = static_cast<std::uint8_t>(tag);
        e.type_index = static_cast<std::uint8_t>(type);
        e.crew_leader_index1 = lt;
        es.add(e);
        return static_cast<std::uint32_t>(all.size());
    };
    for (bool second : {false, true}) {
        const auto lt = add(28, 31, 0);
        all[lt - 1].second_list = second;
        const auto h = add(28, 28, lt);
        const auto a = add(29, 29, lt), b = add(29, 29, lt);
        goc::core::link_head(all, b - 1, h);
        goc::core::link_head(all, a - 1, h);
        const auto check = [&](const std::vector<std::size_t>& order, unsigned first, unsigned next) {
            const auto it = std::find(order.begin(), order.end(), h - 1);
            EXPECT(order.end() - it >= 3 && it[1] == first - 1 && it[2] == next - 1);
        };
        check(w->debug_gang_snapshot_6d93b0(0), b, a);
        check(w->debug_gang_update_order(0), b, a);
        const auto n = w->debug_gang_order_rebuilds();
        check(w->debug_gang_update_order(0), b, a);
        EXPECT_EQ(w->debug_gang_order_rebuilds(), n);
        goc::core::link_head(all, b - 1, 0);
        goc::core::link_head(all, b - 1, h);
        check(w->debug_gang_update_order(0), a, b);
        EXPECT_EQ(w->debug_gang_order_rebuilds(), n + 1);
        check(w->debug_gang_snapshot_6d93b0(0), a, b);
    }
}

// ... and the stamps are saved (GOCS v285): a head's list comes back in the same order.
GOC_TEST(gaps1to1_r15_the_crew_list_order_round_trips_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    auto w2 = world_of("Scene1");
    if (!w || !w2) { std::printf("  (skipped: no Scene1)\n"); return; }
    auto& all = w->entities_mutable().all_mutable();
    std::size_t head = SIZE_MAX;
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang == 0 && all[i].head_index1 == 0 &&
            goc::core::crew_by_link(all, static_cast<std::uint32_t>(i) + 1).empty()) {
            if (head == SIZE_MAX) head = i;
            else if (men.size() < 3) men.push_back(i);
        }
    EXPECT(head != SIZE_MAX && men.size() == 3);
    if (men.size() < 3) return;
    const auto h1 = static_cast<std::uint32_t>(head) + 1;
    goc::core::link_head(all, men[2], h1);
    goc::core::link_head(all, men[0], h1);
    goc::core::link_head(all, men[1], h1);
    const std::string tmp = goctest::temp_fixture("goc_g15_crew_order");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const std::vector<std::uint32_t> got = goc::core::crew_list(w2->entities().all(), h1);
    EXPECT_EQ(got.size(), 3u);
    if (got.size() == 3) {
        EXPECT_EQ(got[0], static_cast<std::uint32_t>(men[2]) + 1);
        EXPECT_EQ(got[1], static_cast<std::uint32_t>(men[0]) + 1);
        EXPECT_EQ(got[2], static_cast<std::uint32_t>(men[1]) + 1);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
