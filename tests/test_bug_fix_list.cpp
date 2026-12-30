// The player's list of what "Fix original bugs" changes. The page in the game and
// are the same text, and every row of that the switch corrects is on it once.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

#include "game/ui/bug_fixes.h"
#include "test_framework.h"

using goc::game::ui::BugFix;
using goc::game::ui::BugGroup;

GOC_TEST(bug_fix_list_and_the_guide_are_the_same) {
    const std::string want = goc::game::ui::bug_fixes_markdown();
    std::ifstream in(GOC_TEST_DATA_DIR "/../../docs/bug_fixes.md", std::ios::binary);
    std::string have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::erase(have, '\r');
    EXPECT(have == want);
    if (have != want) {
        const auto out = std::filesystem::temp_directory_path() / "bug_fixes.md";
        std::ofstream(out, std::ios::binary) << want;
        std::printf("  the list has changed: copy %s to docs/bug_fixes.md\n", out.string().c_str());
    }
}

GOC_TEST(bug_fix_list_has_every_correction_once) {
    // No bugs after all (27, 30, 32), or bugs that cannot happen here with the switch off either.
    const std::set<int> left_out = {5, 6, 7, 19, 22, 27, 30, 32, 40, 45, 47};
    std::set<int> seen;
    for (const BugGroup& g : goc::game::ui::bug_groups()) {
        EXPECT(*g.title != 0 && !g.fixes.empty());
        for (const BugFix& f : g.fixes) {
            EXPECT(seen.insert(f.ob).second);
            EXPECT(*f.was != 0 && *f.now != 0);
        }
    }
    EXPECT_EQ(static_cast<int>(seen.size()), goc::game::ui::bug_fix_count());
    EXPECT_EQ(seen.size(), 59u);
    for (int ob = 1; ob <= 70; ++ob) EXPECT_EQ(seen.count(ob) + left_out.count(ob), 1u);
}
