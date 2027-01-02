#include "game/ui/book/court_page.h"
#include "core/sim/person_identity.h"

#include <algorithm>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/playing_tables.h"
#include "game/ui/book/election_report.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {


// Right page 8 = the Most Wanted report (0x475DA0
// psL22-103) - up to six LieutRight1 fr4 cards at (387, 49+69i).
// The six persons are the city's weekly top-6 table
// city+0x1E4 (World::top_six, the 0x5C4C20 rebuild): the 0x6C7390 fill
// copies dword_7C0024[121..126] into the page model (+14756..+14776) and
// prints three widgets per card - forename "%s" (460, 58+69i), nickname
// "`%s'" (460, 73+69i) and surname "%s" (460, 89+69i) - all in the gang
// text colour byte_7AF9FC[row] (+14780+i; 3 for a person of no gang 0..3).
// Every gang's suspects show, not just the player's. The card portrait
// is drawn (the portrait hook, the recode's face compose) and every person
// prints the class getters - a gang command its own triple, the nickname line
// always.
std::vector<std::size_t> CourtPage::most_wanted() const {
    std::vector<std::size_t> rows;
    for (const std::uint32_t i1 : bx_.app.world.top_six())
        rows.push_back(static_cast<std::size_t>(i1) - 1);
    return rows;
}

void CourtPage::draw(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const auto& all = world.entities().all();
    const auto& pal = *bx_.app.assets.pal;
    if (bx_.st.law_report == kLawRepElection) {   // 0x475DA0 from 0x476267
        p.put_hotB(bx_.app.assets.mg_ll, 62, kBMwCorner);
        draw_election_report(bx_, p, false);
        return;
    }
    if (bx_.st.law_report != kLawRepMostWanted) return;   // the report is closed
    const std::vector<std::size_t> rows = most_wanted();
    const data::NamesDat* names = playing_names(world, bx_.app.assets);
    // The Most Wanted's page corner (0x475DA0 L26, drawn with the plate while the report is
    // up; 0x629870 adds the frame's hotspot).
    p.put_hotB(bx_.app.assets.mg_ll, 62, kBMwCorner);
    for (std::size_t i = 0; i < rows.size() && i < 6; ++i) {
        // The card +254 + 84i (bank 3 fr4) through 0x629820, which adds the hotspot (0,0): the
        // authored 640 (387, 49 + 69i) / 800 (480, 59 + 86i) records.
        p.put_hotB(bx_.app.assets.mg_lr1, 4, hp_slot(kBHpPlate, static_cast<int>(i)));
        const auto& e = all[rows[i]];
        const assets::Rgba ink =
            is_gang(e.gang)
                ? goc::present::gang_text_colour_row(gang_colour_row(world, e.gang))
                : pal[3];
        // The portrait 0x53E610 at record +250 / +252 (383, 44+69i) / (484, 56+86i),
        // after the plate (0x475DA0).
        if (portrait_)
            if (const assets::Sprite* pt = portrait_(rows[i])) {
                const int dy = 69 * static_cast<int>(i);
                const B pb{383, static_cast<short>(44 + dy), 484,
                           static_cast<short>(56 + 86 * static_cast<int>(i))};
                draw_sprite_scaled(p.out, *pt, p.ps.BX(pb), p.ps.BY(pb), p.ps.W(64), p.ps.W(64));
            }
        // The person class's own getters (0x6C7390): the forename "%s",
        // "`%s'" - always printed, an empty nickname gives "`'" - and the surname "%s". A gang
        // command (class 30) answers with its three strings (0x6DE960 / 0x6DE970 / 0x6DE980).
        std::string fore, nick, sur;
        bool cmd = false;
        if (is_gang(e.gang) &&
            world.designated_boss_index1(static_cast<std::size_t>(e.gang)) == rows[i] + 1)
            cmd = world.command_name_triple(static_cast<std::size_t>(e.gang),
                                            static_cast<std::uint32_t>(rows[i] + 1), fore, nick, sur);
        if (!cmd && names) {
            core::PersonName pn;   // T1: retail's getters (person_identity.h)
            (void)core::person_name_parts(names, e, pn);
            nick = pn.nick;
            fore = pn.first;
            sur = pn.sur;
        }
        // The retail text widgets (0x6C7390 / 0x6298E0): the per-slot records and widths, wrapped
        // (never truncated) at their own width, drawn at 800 with this rung's records. The
        // nickname widget is always printed (an empty nickname gives "`'").
        const WantedRow(&tr)[3] = kWantedText[i];
        if (!fore.empty()) p.text_box(tr[0].b, tr[0].w6, tr[0].w8, fore, ink);
        p.text_box(tr[1].b, tr[1].w6, tr[1].w8, "`" + nick + "'", ink);
        if (!sur.empty()) p.text_box(tr[2].b, tr[2].w6, tr[2].w8, sur, ink);
    }
}

void CourtPage::layout(const PageSpace& ps, WidgetList& wl) const {
    if (bx_.st.right_mode != BookRight::Court) return;
    // 0x58F100: tested whenever the right page is 8 (the no-lawyer forced page too:
    // hover-only there, the arm is a no-op but id 145 still blocks what is under it).
    mw_corner_piece(bx_.app.assets, ps).add(wl, kMwCornerId, [this] {
        BookState& st = bx_.st;
        const core::World& w = bx_.app.world;
        // 0x5E4500: +14596 (the gang's lawyer) non-null and id 145 / 146: the click-ack
        // (0x602FD0) then 0x6C7A90 closes the report +5324 names (case 0: the Most Wanted, case 3: the
        // Election Campaign; both call setMode(0, 2)).
        if (!lawyer_retained(w)) return;
        bx_.cues.play(UiCue::Click);
        if (st.law_report == kLawRepMostWanted || st.law_report == kLawRepElection) {
            st.law_report = -1;
            set_pages(st, bx_.confirm, BookLeft::Lawyer, BookRight::Map, true);
        }
    });
}

}  // namespace goc::game::ui::book
