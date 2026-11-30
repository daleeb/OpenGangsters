// pins: the order record carries retail's +32 class
// byte, so a booked area Recruit names its class (PT11; PT9's question 2).
// Retail: the record ctor 0x566900 sets +32 = 16 (no class); the job card's Recruit
// (0x5B8DC0 case 0xB) writes the card's +12649 there (the type strip 754 / 755 / 756 = 26 /
// 27 / 29, 0x5B10E0); the browse 0x5B3440 case 0xF reads it back into +12649 and prints its
// caption (0x5BB570); the duplicate compare 0x5671B0 tests it. The Recruit executor 0x4CF0A0
// never reads it.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

// A lieutenant row and a hood on his team; the gang page up on the lieutenant in planning.
struct Stage {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hood = SIZE_MAX, rival = SIZE_MAX;
    std::size_t hg = 0;
    bool ok() const { return rival != SIZE_MAX; }
};
Stage stage(BookRig& r) {
    Stage s;
    s.row = r.roster_row_with_tag(28);
    if (s.row == SIZE_MAX) return s;
    s.lead = r.st.roster[s.row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (s.hood == SIZE_MAX && e.gang == h && e.raw_tag == 29 && i != s.lead) s.hood = i;
        if (s.rival == SIZE_MAX && e.gang >= 0 && e.gang != h && e.raw_tag == 29) s.rival = i;
    }
    if (s.hood == SIZE_MAX || s.rival == SIZE_MAX) {
        s.rival = SIZE_MAX;
        return s;
    }
    r.ent(s.hood).crew_leader_index1 = static_cast<std::uint32_t>(s.lead) + 1;
    r.st.roster_sel = static_cast<int>(s.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = true;
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    s.hg = goc::game::human_gang_slot(r.world);
    return s;
}

// The Recruit card up on class `cls` with a one-cell area at the lieutenant's cell (no
// person: the area form), options off, crew 1.
void stage_area_recruit(BookRig& r, const Stage& s, int cls) {
    const int k = static_cast<int>(OrderKind::Recruit);
    book::arm_job_card(r.st, k);
    r.st.recruit_class = cls;
    const auto& lead = r.world.entities().all()[s.lead];
    const int fw = static_cast<int>(r.world.grid()->fine_width());
    const int fh = static_cast<int>(r.world.grid()->fine_height());
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh), 0);
    sel[static_cast<std::size_t>(lead.fine_row) * static_cast<std::size_t>(fw) + lead.fine_col] = 1;
    r.st.target_staged = true;
    r.st.target_fc = lead.fine_col;
    r.st.target_fr = lead.fine_row;
    r.st.target_victim = SIZE_MAX;
    r.st.area_sel = sel;
    r.st.area_sel_kind = k;
    r.st.opt_priority = r.st.opt_private = r.st.opt_repeat = r.st.opt_wait = false;
    r.st.opt_crew = 1;
    r.st.order_pref = SIZE_MAX;
}

std::size_t plan_size(const BookRig& r, std::size_t hg) {
    return r.world.week_plan(hg).entries.size();
}

}  // namespace

// The record's default: 0x566900 `+32 = 16`, a class 0x5BB570 has no caption for, so the
// browse prints "Recruit" (and "Select type", 0x5B3440 case 0xF's else arm).
GOC_TEST(pt11_order_record_class_defaults_to_16) {
    const Order o;
    EXPECT_EQ(static_cast<int>(o.recruit_class), 16);
    EXPECT_EQ(std::string(book::recruit_class_caption(16)), std::string("Recruit"));
    EXPECT_EQ(std::string(book::recruit_class_caption(26)), std::string("Recruit an accountant"));
    EXPECT_EQ(std::string(book::recruit_class_caption(27)), std::string("Recruit a lawyer"));
    EXPECT_EQ(std::string(book::recruit_class_caption(29)), std::string("Recruit a hood"));
}

// The area Recruit card books its class on the record (0x5B8DC0 case 0xB: +32 = +12649),
// and the booked card's second line reads it (0x5B3440 case 0xF -> 0x5BB570). Before
// PT11 an area Recruit (no man to read the class off) read plain "Recruit". Another kind
// keeps the ctor's 16 whatever the strip holds (only case 0xB writes +32).
GOC_TEST(pt11_area_recruit_card_books_and_reads_its_class) {
    BookRig r("pt11_area");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok() || !r.world.grid()) return;
    const PageSpace ps = ui::page_space(640, 480);
    const struct { int cls; const char* line; } rows[] = {
        {26, "Recruit an accountant"}, {27, "Recruit a lawyer"}, {29, "Recruit a hood"}};
    for (const auto& row : rows) {
        r.world.plan_clear_unit(static_cast<std::uint32_t>(s.hg),
                                static_cast<std::uint32_t>(s.lead));
        const std::size_t n0 = plan_size(r, s.hg);
        stage_area_recruit(r, s, row.cls);
        EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
        EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
        EXPECT_EQ(r.st.order_pending, -1);
        if (plan_size(r, s.hg) != n0 + 1) continue;
        const Order& b = r.world.week_plan(s.hg).entries.back().order;
        EXPECT(b.kind == OrderKind::Recruit);
        EXPECT_EQ(b.target_index1, 0u);
        EXPECT(b.area.count() > 0);
        EXPECT_EQ(static_cast<int>(b.recruit_class), row.cls);
        EXPECT_EQ(book::booked_card_order_line(r.world, b), std::string(row.line));
        EXPECT_EQ(book::booked_card_target_line(*r.wq, b), std::string("Territory selected"));
    }
    // A Kill booked with the strip on 26 keeps the record's 16.
    r.world.plan_clear_unit(static_cast<std::uint32_t>(s.hg), static_cast<std::uint32_t>(s.lead));
    r.ent(s.lead).lt_armory[1] = 1;
    book::arm_job_card(r.st, static_cast<int>(OrderKind::KillPerson));
    r.st.recruit_class = 26;
    const auto& v = r.world.entities().all()[s.rival];
    r.st.target_staged = true;
    r.st.target_fc = v.fine_col;
    r.st.target_fr = v.fine_row;
    r.st.target_victim = s.rival;
    r.st.opt_crew = 1;
    r.st.order_pref = SIZE_MAX;
    const std::size_t n1 = plan_size(r, s.hg);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n1 + 1);
    if (plan_size(r, s.hg) == n1 + 1)
        EXPECT_EQ(static_cast<int>(r.world.week_plan(s.hg).entries.back().order.recruit_class),
                  16);
}

// Edit brings the record's class back onto the card (0x5B3440 case 0xF: +12649 = record
// +32; 0x5B5340 case 0xB re-masks the map and the Clipboard with it).
GOC_TEST(pt11_edit_restores_the_card_class_from_the_record) {
    BookRig r("pt11_edit");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok() || !r.world.grid()) return;
    const PageSpace ps = ui::page_space(640, 480);
    stage_area_recruit(r, s, 27);
    const std::size_t n0 = plan_size(r, s.hg);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    r.st.recruit_class = 29;   // as a fresh card leaves it (0x5B1D70 L371)
    r.st.card_idx = 0;
    EXPECT(press(r.screen->gang, ps, book::kJcEditId));
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::Recruit));
    EXPECT_EQ(r.st.recruit_class, 27);
}

// 0x5671B0 compares the +32 byte (`mov al, [esi+20h]`, @0x5671DC): two Recruits that differ
// only in their class are two orders, so the second asks nothing.
GOC_TEST(pt11_duplicate_compare_reads_the_class) {
    Order a;
    a.kind = OrderKind::Recruit;
    a.dest_col = 10;
    a.dest_row = 12;
    a.recruit_class = 29;
    Order b = a;
    EXPECT(book::same_booked_order(a, b));
    b.recruit_class = 27;
    EXPECT(!book::same_booked_order(a, b));
    b.recruit_class = 16;
    EXPECT(!book::same_booked_order(a, b));
}

// GOCS v107: the class rides the week plans, the order book (current and pending) and the
// meetings' captured orders. A pre-v107 save: a Recruit with a man reads his class (PT9's
// reading, the only classes the card's Clipboard lists); any other order keeps the ctor's 16.
GOC_TEST(pt11_v107_recruit_class_round_trip) {
    BookRig r("pt11_save");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    goc::core::World& w = r.world;
    const auto& lead = w.entities().all()[s.lead];
    Order area;
    area.kind = OrderKind::Recruit;
    area.dest_col = lead.fine_col;
    area.dest_row = lead.fine_row;
    area.recruit_class = 26;
    Order man = area;
    man.target_index1 = static_cast<std::uint32_t>(s.rival) + 1;
    man.target_id = w.entities().all()[s.rival].id;
    man.recruit_class = 29;
    w.plan_clear_unit(static_cast<std::uint32_t>(s.hg), static_cast<std::uint32_t>(s.lead));
    w.plan_append(s.hg, s.lead, area);
    w.plan_append(s.hg, s.lead, man);
    Order cur = area;
    cur.recruit_class = 27;
    w.orders().assign(s.hood, cur);
    w.orders().assign(s.hood, area);
    const auto plan_classes = [&](const goc::core::World& ww) {
        std::vector<int> out;
        for (const auto& c : ww.week_plan(s.hg).entries)
            if (c.unit_index1 == static_cast<std::uint32_t>(s.lead) + 1)
                out.push_back(c.order.recruit_class);
        return out;
    };
    const std::vector<int> want_plan{26, 29};
    EXPECT(plan_classes(w) == want_plan);
    const std::string path = goctest::temp_fixture("goc_savestate_v107_pt11");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    {
        BookRig r2("pt11_save2");
        EXPECT(r2.load());
        EXPECT(goc::core::load_world_state(r2.world, "Scene1", path));
        EXPECT(plan_classes(r2.world) == want_plan);
        const auto* q = r2.world.orders().queue(s.hood);
        EXPECT(q != nullptr && q->current() != nullptr && q->pending_count() == 1);
        if (q && q->current() && q->pending_count() == 1) {
            EXPECT_EQ(static_cast<int>(q->current()->recruit_class), 27);
            EXPECT_EQ(static_cast<int>(q->pending().front().recruit_class), 26);
        }
    }
    // Pre-v107: the v107 tail cut off and the stamp lowered.
    std::size_t img = 0, e106 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(w, &img))
        if (name == "v106") e106 = end;
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(e106 > 0 && img > e106 && b.size() >= img - e106);
    if (e106 == 0 || img <= e106 || b.size() < img - e106) return;
    b.resize(b.size() - (img - e106));
    EXPECT(goctest::downgrade_gocs_image(b, 106));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    {
        BookRig r3("pt11_save3");
        EXPECT(r3.load());
        EXPECT(goc::core::load_world_state(r3.world, "Scene1", path));
        const std::vector<int> old_plan{16, 29};   // the area one has no man to read
        EXPECT(plan_classes(r3.world) == old_plan);
        const auto* q = r3.world.orders().queue(s.hood);
        EXPECT(q != nullptr && q->current() != nullptr && q->pending_count() == 1);
        if (q && q->current() && q->pending_count() == 1) {
            EXPECT_EQ(static_cast<int>(q->current()->recruit_class), 16);
            EXPECT_EQ(static_cast<int>(q->pending().front().recruit_class), 16);
        }
    }
    std::filesystem::remove(path);
}
