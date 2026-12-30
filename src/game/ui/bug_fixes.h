// What "Fix original bugs" changes, in the player's words: the page the menu opens beside the switch, and
// (tests/test_bug_fix_list.cpp keeps the two the same). `ob` = the row's number in
// Where the code sites are.
#pragma once

#include <span>
#include <string>

namespace goc::game::ui {

struct BugFix {
    int ob;
    const char* was;   // what the original does
    const char* now;   // with the switch on
};

struct BugGroup {
    const char* title = nullptr;
    std::span<const BugFix> fixes;
};

std::span<const BugGroup> bug_groups();
int bug_fix_count();
inline std::string bug_fixes_button_label() {
    return "View " + std::to_string(bug_fix_count()) + " Fixes";
}
// whole.
std::string bug_fixes_markdown();

}  // namespace goc::game::ui
