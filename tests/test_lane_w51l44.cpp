// L44 (book UI): Squealers lists, size class, City Plan press.
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "core/map/city_grid.h"
#include "game/setup_cover.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/lawyer_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using rev3::BookRig;

// 0x528500: the size class is the economics row's Size column, not a cell count.
GOC_TEST(w51_277_size_class_reads_the_economics_row) {
    BookRig r("w51l44a");
    if (!r.load() || !r.world.grid() || !r.world.econ_state()) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::data::EconState& es = *r.world.econ_state();
    int seen1 = 0, seen6 = 0, seen7 = 0;
    for (const goc::core::Cell& c : g.cells()) {
        const int x = static_cast<int>(c.fine_col), y = static_cast<int>(c.fine_row);
        const int got = goc::game::size_class(g, es, x, y);
        if (c.type == 1) {
            EXPECT_EQ(got, 1);
            ++seen1;
        } else if (c.type == 6) {
            EXPECT_EQ(got, es.records[static_cast<std::size_t>(es.group_starts[4])].size);
            ++seen6;
        } else if (c.type == 7) {
            const int sub = g.charity_subkind(c.fine_col, c.fine_row);
            EXPECT_EQ(got, es.records[static_cast<std::size_t>(es.group_starts[5] + sub)].size);
            ++seen7;
        } else if (c.type == 0 || c.type == 11 || c.type == 12) {
            EXPECT_EQ(got, 0);
        }
    }
    EXPECT(seen1 > 0);
    std::printf("  type 1 x%d, 6 x%d, 7 x%d\n", seen1, seen6, seen7);
}

// 0x501970 / 0x5A4720: list 29 = the civilians carrying the viewer's tip mark.
GOC_TEST(w51_273_clip_list29_marked_civilian) {
    BookRig r("w51l44b");
    if (!r.load()) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const auto& bx = r.screen->context();
    int h = -1;
    for (std::size_t g = 0; g < r.world.gangs().size(); ++g)
        if (r.world.gangs()[g].human) h = static_cast<int>(g);
    EXPECT(h >= 0);
    if (h < 0) return;
    EXPECT(book::clipboard_people(bx, 29).empty());
    std::size_t civ = SIZE_MAX;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].raw_tag == 16)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    // Another gang's bit lists nothing; the viewer's lists him.
    r.world.entities_mutable().all_mutable()[civ].tip_marks =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>((h + 1) % 4));
    EXPECT(book::clipboard_people(bx, 29).empty());
    r.world.entities_mutable().all_mutable()[civ].tip_marks =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(h));
    const auto rows = book::clipboard_people(bx, 29);
    EXPECT_EQ(rows.size(), std::size_t{1});
    // 0x6C97D0: the Squealers report opens People on category 7 sub 2; closing the
    // Clipboard on left page 8 with report 1 open ends the report.
    EXPECT(book::clipboard_open_squealers(bx));
    EXPECT_EQ(r.st.cb.cat, 7);
    EXPECT_EQ(r.st.cb.sub, 2);
    EXPECT_EQ(r.st.cb.rows.size(), std::size_t{1});
    r.st.left_mode = goc::game::ui::BookLeft::Lawyer;
    r.st.law_report = book::kLawRepSquealers;
    book::clipboard_close(bx);
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepNone));
}
