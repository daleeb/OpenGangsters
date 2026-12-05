// pins: the N-gang UI audit — the UI bounds its gang walks
// on the session's gang list and each surface's AUTHORED capacity, never a
// fixed four; the four authored colour rows are reused in slot order.
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/graphs_layout.h"
#include "present/views/gang_text.h"
#include "present/views/poi_icons.h"
#include "test_framework.h"

GOC_TEST(ngang_ui_capacities_are_the_authored_berths) {
    // The graph plate's four legend plaques; the diplomacy page's three
    // rival berths (the retail four-gang session).
    EXPECT_EQ(goc::game::ui::kGraphPlaques, static_cast<std::size_t>(4));
    EXPECT_EQ(goc::game::ui::book::DiplomacyPage::kDiploRivalRows,
              static_cast<std::size_t>(3));
}

GOC_TEST(ngang_ui_colour_rows_wrap_for_extra_gangs) {
    using goc::present::gang_text_colour_row;
    using goc::present::poi::kIdentityRows;
    using goc::present::poi::row_of;
    for (int g = 0; g < 4; ++g) {
        EXPECT_EQ(row_of(kIdentityRows, g + 4), row_of(kIdentityRows, g));
        EXPECT_EQ(row_of(kIdentityRows, g + 8), row_of(kIdentityRows, g));
        const auto a = gang_text_colour_row(row_of(kIdentityRows, g));
        const auto b = gang_text_colour_row(row_of(kIdentityRows, g + 4));
        EXPECT(a.r == b.r && a.g == b.g && a.b == b.b);
    }
}
