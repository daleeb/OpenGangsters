// The HOODS page in a match (player report on 1.8: "When starting a multiplayer match, host is not able to recruit
// hoods"). It listed every player's free hoods. They stand in one order on every PC, so one player finds the
// others' men on top, and giving one of those to a team did nothing at all.
#include "core/sim/command_tabs.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/hire_page.h"
#include "mp_rig.h"

using namespace mprig;

namespace {

// Everybody on the page is the player's own man, none of his is missing, and each goes where he is put.
void hoods_page(const MatchRules& r, int guests) {
    Lan lan;
    Pc& host = lan.add();
    std::vector<Pc*> others;
    for (int i = 0; i < guests; ++i) others.push_back(&lan.add());
    const bool started = open_lobby(lan, host, others, r) && start_playing(lan, host, others);
    EXPECT(started);
    if (!started) return;
    for (const auto& p : lan.pcs) {
        Pc& pc = *p;
        const auto send = [&](CmdResult now) {   // a guest's order comes back from the host
            if (now.pending && lan.run(1000, [&] { return !pc.results.empty(); })) now = pc.results[0].result;
            pc.results.clear();
            return now;
        };
        const int g = pc.game.seat();
        const auto& all = pc.world.entities().all();
        int own = 0;
        for (const auto& e : all)
            own += e.kind == goc::core::EntityKind::Person && e.alive && e.gang == g && e.raw_tag == 29 &&
                   e.crew_leader_index1 == 0;
        goc::game::ui::book::BookState book;
        book.right_mode = goc::game::ui::BookRight::Hoods;
        const auto page = goc::game::ui::book::hire_page_rows(book, pc.world);
        EXPECT(own > 1);
        EXPECT_EQ(static_cast<int>(page.size()), own);
        for (const std::size_t i : page) EXPECT_EQ(all[i].gang, g);
        // On a ready-made map nobody leads a team yet: the first man on the page does.
        if (goc::core::command_tabs(pc.world, g).empty() && !page.empty())
            EXPECT(send(pc.cmd.promote({static_cast<std::uint32_t>(page[0]), 0})).ok);
        const auto tabs = goc::core::command_tabs(pc.world, g);
        EXPECT(!tabs.empty());
        for (const std::size_t i : page) {
            if (tabs.empty() || all[i].raw_tag != 29) continue;
            EXPECT(send(pc.cmd.assign_team({static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(tabs[0])})).ok);
            EXPECT_EQ(all[i].crew_leader_index1, static_cast<std::uint32_t>(tabs[0] + 1));
        }
        EXPECT(goc::game::ui::book::pool_hoods(pc.world).empty());   // his: the others still have theirs
    }
    lan.pass(200);
    for (const Pc* p : others) EXPECT(same_city(host, *p));
}

}  // namespace

GOC_TEST(mp_hoods_page_ready_made_map) {
    if (!assets()) { std::printf("  (skipped: no install)\n"); return; }
    hoods_page(rules(), 1);
}
GOC_TEST(mp_hoods_page_new_city) {
    if (!assets()) { std::printf("  (skipped: no install)\n"); return; }
    hoods_page(rules("new:12345"), 1);
}
GOC_TEST(mp_hoods_page_four_players) {
    if (!assets()) { std::printf("  (skipped: no install)\n"); return; }
    hoods_page(rules("new:12345"), 3);
}
