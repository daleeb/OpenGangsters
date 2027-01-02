// The New Custom Game page and the list of what "Fix original bugs" corrects. First the page's
// model (ui::CustomSetup), then both pages in the menu, their controls and the room their texts have.
#include "util/parse_number.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "core/rules/custom_rules.h"
#include "game/ui/bug_fixes.h"
#include "game/ui/custom_setup.h"
#include "menu_rig.h"
#include "test_framework.h"

using goc::core::CustomGame;
using goc::core::CustomRules;
using goc::core::Rule;
using goc::core::RulePage;
using goc::game::MenuPage;
using goc::game::ui::CustomSetup;
using goc::game::ui::MenuScreen;
using goc::game::ui::MenuWidget;
using goc::game::ui::SetupRow;
using namespace goc::game::ui::menu_id;

namespace {

CustomSetup page() {
    CustomSetup s;
    s.maps = {{"Scene1", "Little Italy"}, {"Scene2", "The Docks"}};
    s.shops = {"Bakery", "Boxing gym", "Pool hall"};
    return s;
}

// The goal that makes a target's row live.
void aim(CustomSetup& s, const SetupRow& r) {
    if (r.kind != SetupRow::Kind::Rule) return;
    if (r.rule == Rule::GoalBlocks) s.rules.set(Rule::Goal, 1);
    if (r.rule == Rule::GoalWealth) s.rules.set(Rule::Goal, 2);
    if (r.rule == Rule::GoalWeeks) s.rules.set(Rule::Goal, 3);
}

}  // namespace

GOC_TEST(cg16_setup_shows_every_setting_once) {
    const CustomSetup s = page();
    std::set<Rule> seen;
    std::set<std::string> tabs;
    for (int t = 0; t < CustomSetup::kTabs; ++t) {
        EXPECT(tabs.insert(CustomSetup::tab_name(t)).second);
        EXPECT_EQ(s.changes(t), 0);
        const auto rows = s.rows(t);
        // Opponents has a gang list and a per-gang editor, tested via its widgets below.
        if (t == CustomSetup::kOpponents) EXPECT(rows.empty() && s.rival_count() == 3);
        else EXPECT(!rows.empty());
        for (const SetupRow& r : rows) {
            EXPECT(!r.label.empty() && !r.help.empty() && !r.changed);
            EXPECT(r.at >= 0 && r.at <= r.steps);
            if (r.kind == SetupRow::Kind::Rule) EXPECT(seen.insert(r.rule).second);
        }
    }
    EXPECT_EQ(seen.size(), goc::core::kRuleCount);
    EXPECT_EQ(s.rows(CustomSetup::kShops).size(), s.shops.size());
    EXPECT_EQ(s.rows(0)[0].label, std::string("City"));
    EXPECT_EQ(s.pick(), std::string(goc::game::kGeneratedCityPick));
}

GOC_TEST(cg16_setup_every_control_turns) {
    for (int t = 0; t < CustomSetup::kTabs; ++t) {
        const std::size_t n = page().rows(t).size();
        for (std::size_t i = 0; i < n; ++i) {
            CustomSetup s = page();
            s.history_found = true;   // A row is locked before that
            aim(s, s.rows(t)[i]);
            const int others = s.changes(t);   // the goal itself, when it was needed
            const SetupRow was = s.rows(t)[i];
            if (was.kind == SetupRow::Kind::Number) continue;   // typed on the page
            if (was.kind == SetupRow::Kind::Mod) continue;      // one of a list: cg16_page_mods
            EXPECT(was.live && !was.changed);
            for (const int at : {0, was.steps}) {
                s.turn(s.rows(t)[i], at);
                const SetupRow is = s.rows(t)[i];
                EXPECT_EQ(is.at, at);
                EXPECT_EQ(is.changed, at != was.at);
                EXPECT_EQ(s.changes(t), others + (at != was.at ? 1 : 0));
                if (at != was.at) EXPECT(is.value != was.value);
            }
            // Past the end: a name goes round, a slider stays.
            s.turn(s.rows(t)[i], was.steps + 1);
            EXPECT_EQ(s.rows(t)[i].at, was.named ? 0 : was.steps);
            s.turn(s.rows(t)[i], was.at);
            EXPECT(!s.rows(t)[i].changed);
            s.turn(s.rows(t)[i], was.at == 0 ? 1 : 0);
            EXPECT(s.changes(t) > others);
            s.reset(t);
            EXPECT_EQ(s.changes(t), 0);
            EXPECT(!s.rules.changed());
        }
    }
}

GOC_TEST(cg16_setup_a_ready_made_map_keeps_its_own) {
    CustomSetup s = page();
    s.number = "77";
    EXPECT_EQ(s.pick(), std::string("new:77"));
    s.rules.set(Rule::Hoods, 20);
    s.rules.set(Rule::Police, 100);
    s.turn(s.rows(0)[0], 2);
    EXPECT_EQ(s.pick(), std::string("Scene2"));
    EXPECT_EQ(s.rows(0)[0].value, std::string("The Docks"));
    for (int t = 0; t < CustomSetup::kTabs; ++t)
        for (const SetupRow& r : s.rows(t)) {
            const bool own = r.kind == SetupRow::Kind::Amount || r.kind == SetupRow::Kind::Number ||
                             (r.kind == SetupRow::Kind::Rule && goc::core::rule_needs_new_city(r.rule));
            if (!own) continue;
            EXPECT(!r.live && !r.changed);
            const CustomRules before = s.rules;
            s.turn(r, r.at == 0 ? 1 : 0);
            EXPECT(s.rules == before);   // a dead row does nothing
        }
    EXPECT_EQ(s.changes(static_cast<int>(RulePage::Law)), 1);
    // Its money, goal and so on are its own until the player picks another number.
    int its_own = 0;
    for (int t = 0; t < CustomSetup::kShops; ++t)
        for (const SetupRow& r : s.rows(t)) {
            if (r.kind != SetupRow::Kind::Rule || !r.live || r.value != "Set by this city") continue;
            ++its_own;
            EXPECT(!r.changed);
            CustomSetup one = s;
            one.turn(r, r.at + 1);
            EXPECT(one.rules.changed());
            for (const SetupRow& n : one.rows(t))
                if (n.kind == SetupRow::Kind::Rule && n.rule == r.rule) EXPECT(n.changed && n.value != r.value);
        }
    EXPECT_EQ(its_own, 4);
    s.turn(s.rows(0)[0], 0);
    EXPECT_EQ(s.pick(), std::string("new:77"));
    EXPECT_EQ(s.rules.get(Rule::Hoods), 20);   // still there for a new city
}

// The arrows of a setting go round; `said` is what they show on the way.
GOC_TEST(cg16_setup_opponents_on_a_ready_made_map) {
    CustomSetup s = page();
    const int rivals = static_cast<int>(RulePage::Rivals);
    const auto row = [&] {
        const auto rows = s.rows(rivals);
        return *std::ranges::find_if(rows, [](const SetupRow& r) { return r.kind == SetupRow::Kind::Rule && r.rule == Rule::Attitude; });
    };
    const auto round = [&] {
        std::string said;
        for (int i = 0; i <= row().steps; ++i) {
            said += row().value + (row().changed ? "*" : "") + "|";
            s.turn(row(), row().at + 1);
        }
        return said;
    };
    EXPECT_EQ(round(), std::string("Normal|Aggressive*|Random*|Passive*|"));
    EXPECT(!s.rules.changed());
    s.turn(s.rows(0)[0], 1);
    EXPECT_EQ(round(), std::string("Set by this city|Passive*|Normal*|Aggressive*|Random*|"));
    EXPECT(!s.rules.changed());
    // Normal is the original's in a new city: nothing is changed there.
    s.turn(row(), 2);
    EXPECT_EQ(goc::core::rivals_attitude(s.rules, true), 1);
    EXPECT_EQ(s.changes(rivals), 1);
    s.turn(s.rows(0)[0], 0);
    EXPECT(!s.rules.changed() && row().value == "Normal");
}

GOC_TEST(cg16_setup_presets_go_round) {
    const auto all = goc::game::ui::built_in_presets();
    std::set<std::string> texts;
    for (const auto& p : all) {
        std::string problem;
        const auto r = CustomRules::parse(p.text, &problem);
        EXPECT(r.has_value());
        if (!r) { std::printf("  %s: %s\n", p.name.c_str(), problem.c_str()); continue; }
        EXPECT(texts.insert(r->text()).second);
        EXPECT(!p.name.empty() && !p.help.empty());
    }
    CustomSetup s = page();
    EXPECT_EQ(s.preset(), 0);
    for (std::size_t i = 1; i <= all.size(); ++i) {
        s.turn_preset(1);
        EXPECT_EQ(s.preset(), static_cast<int>(i % all.size()));
        EXPECT_EQ(s.preset_name(), all[i % all.size()].name);
    }
    // The player's own settings are a stop of the round and are not lost.
    s.rules.set(Rule::Police, 25);
    EXPECT_EQ(s.preset(), -1);
    const std::string mine = s.rules.text();
    s.turn_preset(1);
    EXPECT_EQ(s.preset(), 0);
    s.turn_preset(1);
    EXPECT_EQ(s.preset(), 1);
    s.turn_preset(-1);
    s.turn_preset(-1);
    EXPECT_EQ(s.preset(), -1);
    EXPECT_EQ(s.rules.text(), mine);
    s.turn_preset(-1);
    EXPECT_EQ(s.preset(), static_cast<int>(all.size()) - 1);
}

// A preset is about the game's balance: one that does not turn the bug fixes on leaves them as they are.
GOC_TEST(cg16_setup_presets_leave_the_bug_fixes) {
    CustomSetup s = page();
    s.rules.set(Rule::FixOriginalBugs, 1);
    const int all = static_cast<int>(goc::game::ui::built_in_presets().size());
    EXPECT_EQ(s.preset(), 0);
    for (int i = 1; i <= all; ++i) {
        s.turn_preset(1);
        EXPECT_EQ(s.preset(), i % all);
        EXPECT_EQ(s.rules.get(Rule::FixOriginalBugs), 1);
    }
    s.rules.set(Rule::FixOriginalBugs, 0);
    EXPECT(!s.rules.changed() && s.preset() == 0);
}

// The player's own presets: a text file each, which can be edited by hand and given to others.
GOC_TEST(cg16_setup_own_presets) {
    namespace fs = std::filesystem;
    const fs::path dir = goctest::temp_fixture_dir("cg16_presets");
    std::error_code ec;
    fs::remove_all(dir, ec);
    const int built_in = static_cast<int>(goc::game::ui::built_in_presets().size());
    CustomSetup s = page();
    s.folder = dir;
    s.load_presets();   // no such folder yet
    s.turn_preset(-1);
    EXPECT_EQ(s.preset(), built_in - 1);
    s.rules.set(Rule::Police, 25);
    EXPECT_EQ(s.preset(), -1);
    EXPECT(!s.preset_is_own() && !s.delete_preset());
    const CustomRules mine = s.rules;
    EXPECT(s.save_preset("Quiet streets"));
    EXPECT(s.rules == mine);
    EXPECT(s.preset_is_own());
    EXPECT_EQ(s.preset(), built_in);
    EXPECT_EQ(s.preset_name(), std::string("Quiet streets"));
    // Another under the same name takes its place, one more goes in by name.
    s.rules.set_amount("Pool hall", 0);
    EXPECT(s.save_preset("quiet STREETS") || !fs::exists(dir / "Quiet streets.txt"));
    EXPECT(s.preset_is_own());
    EXPECT_EQ(std::distance(fs::directory_iterator(dir), fs::directory_iterator()), 1);   // on Linux too
    s.rules.set(Rule::Fbi, 5);
    const CustomRules other = s.rules;
    EXPECT(s.save_preset("A few men"));
    EXPECT_EQ(s.preset(), built_in);

    // By hand: marks in front, a word that means nothing here, too much. No settings, too big, another kind: left out.
    std::ofstream(dir / "Zz by hand.TXT", std::ios::binary)
        << "\xEF\xBB\xBF# mine\r\npolice = 9000\r\nzeppelins=3\r\nbusiness:Bakery=200\r\n";
    std::ofstream(dir / "nothing.txt", std::ios::binary) << "Dear diary\n";
    std::ofstream(dir / "notes.md", std::ios::binary) << "police=1\n";
    std::ofstream(dir / "huge.txt", std::ios::binary) << std::string(100000, '#') << "\npolice=2\n";
    CustomSetup again = page();
    again.folder = dir;
    again.load_presets();
    again.rules = other;
    EXPECT_EQ(again.preset_name(), std::string("A few men"));
    again.turn_preset(2);
    EXPECT_EQ(again.preset_name(), std::string("Zz by hand"));
    EXPECT_EQ(again.rules.get(Rule::Police), goc::core::rule_def(Rule::Police).hi);
    EXPECT_EQ(again.rules.amount("Bakery"), 200);
    EXPECT(again.preset_help().find("zeppelins") != std::string::npos);
    EXPECT(again.preset_help().find("more") == std::string::npos);
    again.turn_preset(1);
    EXPECT_EQ(again.preset(), 0);
    // Deleted: the file goes, the settings stay.
    again.rules = other;
    EXPECT(again.delete_preset());
    EXPECT(!fs::exists(dir / "A few men.txt"));
    EXPECT(again.rules == other);
    EXPECT_EQ(again.preset(), -1);
    // A name no file can have.
    EXPECT(!again.save_preset("no/such/folder"));
    fs::remove_all(dir, ec);
}

// The arrows come to every preset, also after one was saved, and when two are alike.
GOC_TEST(cg16_setup_arrows_reach_every_preset) {
    const std::filesystem::path dir = goctest::temp_fixture_dir("cg16_arrows");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    CustomSetup s = page();
    s.folder = dir;
    const auto all_round = [&](int by, std::size_t want) {
        std::set<std::string> seen;
        const std::string from = s.preset_name();
        std::size_t steps = 0;
        do {
            seen.insert(s.preset_name());
            s.turn_preset(by);
        } while (s.preset_name() != from && ++steps < 50);
        EXPECT_EQ(seen.size(), want);
        EXPECT_EQ(s.preset_name(), from);
    };
    const std::size_t built_in = goc::game::ui::built_in_presets().size();
    all_round(1, built_in);
    s.rules.set(Rule::Police, 25);
    s.turn_preset(1);    // away from the player's own settings and back
    s.turn_preset(-1);
    EXPECT_EQ(s.preset_name(), std::string("My Own"));
    all_round(1, built_in + 1);
    EXPECT(s.save_preset("Zz last"));
    all_round(1, built_in + 1);   // now a preset, and no longer "My Own"
    EXPECT(s.save_preset("Zz twin"));
    EXPECT_EQ(s.preset_name(), std::string("Zz twin"));
    all_round(1, built_in + 2);
    all_round(-1, built_in + 2);
    // The one on the page is the one that goes.
    EXPECT(s.delete_preset());
    EXPECT(!std::filesystem::exists(dir / "Zz twin.txt") && std::filesystem::exists(dir / "Zz last.txt"));
    EXPECT_EQ(s.preset_name(), std::string("Zz last"));
    std::filesystem::remove_all(dir, ec);
}

GOC_TEST(cg16_setup_memo_round_trip) {
    CustomSetup s = page();
    s.number = "20260712";
    s.rules.set(Rule::Police, 75);
    s.rules.set_amount("Pool hall", 0);
    CustomSetup back = page();
    back.recall(s.memo());
    EXPECT(back.rules == s.rules);
    EXPECT_EQ(back.number, s.number);
    EXPECT(back.new_city());
    s.city = "Scene2";
    EXPECT_EQ(s.memo().find('\n'), std::string::npos);
    back.recall(s.memo());
    EXPECT_EQ(back.city, std::string("Scene2"));
    // From another version, or edited by hand: what is unknown is left out, what is too much is brought in.
    back.recall("city=Gone|number=12x3456789012|police=25|zeppelins=3|hoods=9999|");
    EXPECT(back.new_city());
    EXPECT_EQ(back.number, std::string("123456789"));
    EXPECT(back.rules == CustomRules::parse_loose("police=25\nhoods=50\n"));
    // No city has the number 0.
    back.recall("number=0");
    EXPECT(back.number.empty());
    back.recall("number=0070");
    EXPECT_EQ(back.number, std::string("70"));
    back.recall({});
    EXPECT(back.new_city() && back.number.empty() && !back.rules.changed());
}

// ---- in the menu ------------------------------------------------------------------------------------------

namespace {

struct PageRig : goctest::menu::PaintRig {
    std::string pick;
    std::shared_ptr<const CustomGame> game;
    int customs = 0;
    explicit PageRig(const std::string& tag) : PaintRig(tag) {
        menu->hooks.start_custom = [this](const std::string& p, std::shared_ptr<const CustomGame> g) {
            ++customs;
            pick = p;
            game = std::move(g);
        };
        step({});
    }
    // A press in the middle of a control; false when it is not there or greyed out.
    bool press(int id) {
        const MenuWidget* w = item(id);
        if (!w || !w->enabled) return false;
        click_win(static_cast<float>(w->rect.x) + static_cast<float>(w->rect.w) / 2.0f,
                  static_cast<float>(w->rect.y) + static_cast<float>(w->rect.h) / 2.0f);
        step({});   // the next frame lays the page out as the press left it
        return true;
    }
    bool open(int id) {
        const bool ok_ = press(id);
        settle();
        return ok_;
    }
    void type(const std::string& t) {
        goc::platform::InputFrame in;
        in.text = t;
        step(in);
    }
};

}  // namespace

GOC_TEST(parity17_numeric_input_is_bounded_and_complete) {
    EXPECT_EQ(goc::util::int_or(" +27 ", -1), 27);
    EXPECT_EQ(goc::util::int_or("-5", -1), -5);
    EXPECT_EQ(goc::util::int_or("99x", -1), -1);
    EXPECT_EQ(goc::util::int_or("9999999999999999", -1), -1);
    float zoom = 1.0f;
    EXPECT(!goc::util::parse_number("inf", zoom));
    EXPECT(!goc::util::parse_number("nan", zoom));
    EXPECT(zoom == 1.0f);
    for (const char* bad : {"", " ", ".", "-", "+-1", "1.25x", "1.2.5", "1,25", "0x10", "1e", "e5", "1 2", "1e99", "1e-99"})
        EXPECT(!goc::util::parse_number(bad, zoom));
    EXPECT(zoom == 1.0f);
    EXPECT(goc::util::parse_number("1.25", zoom) && zoom == 1.25f);
    EXPECT(goc::util::parse_number(" +2.5 ", zoom) && zoom == 2.5f);
    EXPECT(goc::util::parse_number("-3", zoom) && zoom == -3.0f);
    EXPECT(goc::util::parse_number(".5", zoom) && zoom == 0.5f);
    EXPECT(goc::util::parse_number("2.", zoom) && zoom == 2.0f);
    EXPECT(goc::util::parse_number("1.5e2", zoom) && zoom == 150.0f);
    EXPECT(goc::util::parse_number("0e-99", zoom) && zoom == 0.0f);
}

GOC_TEST(parity17_opponents_menu_and_presets) {
    PageRig r("custom_rivals");
    if (!r.ok) { goctest::skip("no install"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.press(kIdSetupTab0 + CustomSetup::kOpponents));
    EXPECT(r.item(kIdRivalRow + 3) && !r.item(kIdRivalRow + 4));
    EXPECT(r.press(kIdRivalField + 1));   // a boss
    EXPECT(r.press(kIdRivalField + 3));   // a personality
    EXPECT(r.press(kIdRivalField + 5));   // first cash override
    EXPECT(r.press(kIdRivalField + 8));   // wrap back from default to war
    EXPECT(r.press(kIdRivalField + 11));
    EXPECT(r.press(kIdRivalField + 13));
    EXPECT(r.press(kIdRivalField + 15));
    EXPECT(r.press(kIdRivalField + 17));   // refuse all
    EXPECT(r.press(kIdRivalField + 18));   // wrap to maximum anger
    EXPECT(r.press(kIdRivalRow + 2));
    EXPECT(r.press(kIdRivalField + 1));   // the first boss is already taken
    EXPECT(r.press(kIdRivalField + 7));   // partner is gang 2
    EXPECT(r.press(kIdRivalField + 9));   // alliance
    EXPECT(r.open(kIdPagePrimary));
    EXPECT(r.game != nullptr);
    if (!r.game) return;
    const auto& rules = r.game->rules;
    EXPECT_EQ(rules.rivals[1].leader, 1);
    EXPECT_EQ(rules.rivals[1].profile, 1);
    EXPECT_EQ(rules.rivals[1].cash, 1000);
    EXPECT_EQ(rules.rivals[1].hoods, 3);
    EXPECT_EQ(rules.rivals[1].businesses, 1);
    EXPECT_EQ(rules.rivals[1].cars, 0);
    EXPECT_EQ(rules.rivals[1].acceptance, 0);
    EXPECT_EQ(rules.rivals[1].betrayal, 100);
    EXPECT(!goc::core::CustomRules::parse("rival.1.acceptance=110\n"));
    EXPECT(!goc::core::CustomRules::parse("rival.1.betrayal=11\n"));
    EXPECT(!goc::core::CustomRules::parse("elite_hoods=4\n"));
    EXPECT_EQ(rules.rivals[1].stance[0], 5);
    EXPECT_EQ(rules.rivals[2].leader, 2);
    EXPECT_EQ(rules.rivals[2].stance[1], 1);
    EXPECT(goc::core::CustomRules::parse(rules.text()) == rules);
    CustomSetup copy;
    copy.recall(r.menu->setup().memo());
    EXPECT(copy.rules == rules);
    copy.reset(CustomSetup::kOpponents);
    EXPECT_EQ(copy.rules.rival_changes(), 0u);
    EXPECT(!goc::core::CustomRules::parse("rival.0.leader=3\n"));
    EXPECT(!goc::core::CustomRules::parse("rival.1.profile=25\n"));
    EXPECT(!goc::core::CustomRules::parse("rival.1.stance.1=3\n"));
    EXPECT(!goc::core::CustomRules::parse("rival.8.cash=4000\n"));
}

GOC_TEST(cg16_page_scroll_and_click_use_the_visible_row) {
    PageRig r("custom_scroll_click");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    goc::platform::InputFrame in;
    in.zoom_mul = 1.2f;
    r.step(in);
    EXPECT_EQ(r.menu->state.scroll, 0);
    const MenuWidget* arrow = r.item(kIdSetupPrev0);
    EXPECT(arrow && arrow->enabled);
    if (!arrow) return;
    in.clicked = true;
    in.mouse_x = in.click_x = static_cast<float>(arrow->rect.x + arrow->rect.w / 2);
    in.mouse_y = in.click_y = static_cast<float>(arrow->rect.y + arrow->rect.h / 2);
    in.keys.push_back(goc::platform::Key::End);
    r.step(in);
    const auto& police = goc::core::rule_def(Rule::Police);
    EXPECT_EQ(r.menu->setup().rules.get(Rule::Police), police.stock - police.step);
    EXPECT_EQ(r.menu->setup().rules.changed_count(), 1u);
    EXPECT_EQ(r.menu->state.scroll, 0);
}

GOC_TEST(cg16_page_starts_the_game_it_shows) {
    PageRig r("custom_page");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.menu->state.page == MenuPage::CustomGame);
    // Nothing touched: a custom game all the same, with the original's values.
    EXPECT(r.open(kIdPagePrimary));
    EXPECT_EQ(r.customs, 1);
    EXPECT_EQ(r.starts, 0);
    EXPECT_EQ(r.pick, std::string(goc::game::kGeneratedCityPick));
    EXPECT(r.game && !r.game->changed());

    // A number typed, letters left out.
    EXPECT(r.press(kIdEditCityNumber));
    r.type("0");   // no city has it
    EXPECT(r.menu->setup().number.empty());
    r.type("012ab34");
    EXPECT_EQ(r.menu->setup().number, std::string("1234"));
    // A tab, an arrow, a slider's far end.
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    const auto& law = goc::core::rule_def(Rule::Police);
    EXPECT(r.press(kIdSetupPrev0));
    EXPECT_EQ(r.menu->setup().rules.get(Rule::Police), law.stock - law.step);
    const MenuWidget* bar = r.item(kIdSetupSlide0 + 1);
    EXPECT(bar != nullptr);
    if (bar) {
        const auto rect = bar->rect;
        r.click_win(static_cast<float>(rect.x + rect.w - 1), static_cast<float>(rect.y + rect.h / 2), true);
        r.step({});
        EXPECT_EQ(r.menu->setup().rules.get(Rule::Patrols), goc::core::rule_def(Rule::Patrols).hi);
    }
    EXPECT(r.open(kIdPagePrimary));
    EXPECT_EQ(r.customs, 2);
    EXPECT_EQ(r.pick, std::string("new:1234"));
    EXPECT(r.game && r.game->rules == r.menu->setup().rules && r.game->rules.changed_count() == 2);

    // Back, and in again after a restart: as it was left.
    EXPECT(r.open(kIdPageCancel));
    EXPECT(r.menu->state.page == MenuPage::Main);
    const CustomRules left = r.menu->setup().rules;
    r.build_menu();
    r.step({});
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.menu->setup().rules == left);
    EXPECT_EQ(r.menu->setup().number, std::string("1234"));
    // Reset This Page: this tab only.
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(r.press(kIdRestoreDefaults));
    EXPECT(!r.menu->setup().rules.changed());
    EXPECT_EQ(r.menu->setup().number, std::string("1234"));
    EXPECT(!r.item(kIdRestoreDefaults)->enabled);
    // The leader's name and face are the New Game page's, and come back here.
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::You)));
    EXPECT(r.open(kIdChangeDetails));
    EXPECT(r.menu->state.page == MenuPage::ChangeDetails);
    EXPECT(r.open(kIdPagePrimary));
    EXPECT(r.menu->state.page == MenuPage::CustomGame);
}

// The first time, the bug fixes are as Game Options has them; after that as the player left them here.
GOC_TEST(cg16_page_knows_the_bug_fix_option) {
    PageRig r("custom_fixes");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    r.menu->state.opt_fix_bugs = true;
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT_EQ(r.menu->setup().rules.get(Rule::FixOriginalBugs), 1);
    EXPECT_EQ(r.menu->setup().rules.changed_count(), std::size_t{1});
    const auto rows = r.menu->setup().rows(static_cast<int>(RulePage::Goals));
    int row = 0;
    while (row < static_cast<int>(rows.size()) && rows[static_cast<std::size_t>(row)].rule != Rule::FixOriginalBugs) ++row;
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Goals)) && r.press(kIdSetupNext0 + row));
    EXPECT_EQ(r.menu->setup().rules.get(Rule::FixOriginalBugs), 0);
    EXPECT(r.open(kIdPageCancel));
    r.build_menu();
    r.menu->state.opt_fix_bugs = true;
    r.step({});
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT_EQ(r.menu->setup().rules.get(Rule::FixOriginalBugs), 0);
}

GOC_TEST(cg16_page_keeps_own_presets) {
    namespace fs = std::filesystem;
    PageRig r("custom_presets");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const fs::path dir = goctest::temp_fixture_dir("cg16_page_presets");
    std::error_code ec;
    fs::remove_all(dir, ec);
    r.menu->preset_folder = dir.string();
    EXPECT(r.open(kIdNewCustomGame));
    // The original's game is a preset already, and nobody's own.
    EXPECT(r.item(kIdPresetSave) && !r.item(kIdPresetSave)->enabled);
    EXPECT(r.item(kIdPresetDelete) && !r.item(kIdPresetDelete)->enabled);
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(r.press(kIdSetupPrev0));
    const CustomRules mine = r.menu->setup().rules;
    EXPECT(r.press(kIdPresetSave));
    EXPECT(r.item(kIdEditPresetName) != nullptr);
    EXPECT(!r.item(kIdPresetSave)->enabled);        // no name yet
    EXPECT(r.item(kIdSetupPresetNext) == nullptr);
    r.type(" My: \\/*town? 2 ");                    // what no file name may have is not taken
    r.step({});
    EXPECT(r.press(kIdPresetSave));
    EXPECT_EQ(r.menu->setup().preset_name(), std::string("My town 2"));
    EXPECT(fs::exists(dir / "My town 2.txt"));
    // Away from it and back, then deleted: asked first, and any other press is a no.
    EXPECT(r.press(kIdSetupPresetNext));
    EXPECT(!r.menu->setup().rules.changed());
    EXPECT(r.press(kIdSetupPresetPrev));
    EXPECT(r.menu->setup().rules == mine);
    EXPECT(r.press(kIdPresetDelete));
    EXPECT_EQ(r.item(kIdPresetDelete)->label, std::string("Sure?"));
    EXPECT(r.press(kIdSetupTab0));
    EXPECT_EQ(r.item(kIdPresetDelete)->label, std::string("Delete"));
    EXPECT(r.press(kIdPresetDelete));
    EXPECT(fs::exists(dir / "My town 2.txt"));
    EXPECT(r.press(kIdPresetDelete));
    EXPECT(!fs::exists(dir / "My town 2.txt"));
    EXPECT(r.menu->setup().rules == mine);
    // Enter saves as well, Cancel does not.
    EXPECT(r.press(kIdPresetSave));
    r.type("Again");
    goc::platform::InputFrame enter;
    enter.enter = true;
    r.step(enter);
    r.step({});
    EXPECT_EQ(r.menu->setup().preset_name(), std::string("Again"));
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(r.press(kIdSetupPrev0));
    EXPECT(r.press(kIdPresetSave));
    r.type("Never");
    r.step({});
    EXPECT(r.press(kIdPresetDelete));   // Cancel, in its place
    EXPECT(!fs::exists(dir / "Never.txt"));
    EXPECT(r.item(kIdEditPresetName) == nullptr);
    fs::remove_all(dir, ec);
}

// The Mod Files tab. What a mod's tables do to the game is test_custom_mods.cpp's.
GOC_TEST(cg16_page_mods) {
    namespace fs = std::filesystem;
    PageRig r("custom_mods");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const fs::path dir = goctest::temp_fixture_dir("cg16_page_mods");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::path shown;
    const auto open_page = [&] {
        r.menu->mod_folder = dir.string();
        r.menu->hooks.open_folder = [&](const fs::path& p) { shown = p; return true; };
        EXPECT(r.open(kIdNewCustomGame));
        EXPECT(r.press(kIdSetupTab0 + CustomSetup::kMods));
    };
    const auto row = [&](const std::string& name) {
        const auto rows = r.menu->setup().rows(CustomSetup::kMods);
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].key == name) return static_cast<int>(i);
        return -1;
    };
    const auto setting = [&](RulePage page_of, Rule id) {
        for (const SetupRow& p : r.menu->setup().rows(static_cast<int>(page_of)))
            if (p.kind == SetupRow::Kind::Rule && p.rule == id) return p;
        return SetupRow{};
    };
    const auto police = [&] { return setting(RulePage::Law, Rule::Police); };
    open_page();
    EXPECT_EQ(r.menu->setup().rows(CustomSetup::kMods).size(), std::size_t{1});
    EXPECT_EQ(police().value, std::string("400"));
    // A new one to start from is this game's at once; the next gets a name of its own.
    EXPECT(r.press(kIdModNew));
    EXPECT_EQ(r.menu->setup().mod, std::string("My Mod"));
    EXPECT(r.press(kIdModNew));
    EXPECT_EQ(r.menu->setup().mod, std::string("My Mod 2"));
    EXPECT_EQ(r.menu->setup().changes(CustomSetup::kMods), 1);
    EXPECT(row("My Mod") > 0 && row("My Mod 2") > 0);
    EXPECT(r.press(kIdModFolder));
    EXPECT(fs::equivalent(shown, dir, ec));
    // Its numbers are its own, until the player picks others.
    EXPECT_EQ(police().value, std::string("Set by the mod"));
    EXPECT_EQ(setting(RulePage::Law, Rule::Judges).value, std::string("Set by the mod"));
    EXPECT_EQ(setting(RulePage::You, Rule::Cars).value, std::string("Set by the mod"));
    EXPECT_EQ(setting(RulePage::Rivals, Rule::RivalCars).value, std::string("Set by the mod"));
    // On a ready-made map the row says what of it does not count there.
    CustomSetup on_map = r.menu->setup();
    const std::string in_new_city = on_map.rows(CustomSetup::kMods)[1].help;
    if (!on_map.maps.empty()) on_map.city = on_map.maps[0].first;
    const std::string on_a_map = on_map.rows(CustomSetup::kMods)[1].help;
    std::printf("  in a new city: %s\n  on a map: %s\n", in_new_city.c_str(), on_a_map.c_str());
    EXPECT(in_new_city.find("ready-made") == std::string::npos && in_new_city.find("readme") == std::string::npos);
    EXPECT(on_a_map.find("ready-made map") != std::string::npos);
    const auto wide = [&](const std::string& t) { return r.assets.ui_font->text_width(t, 1.0f); };
    for (const std::string& t : {in_new_city, on_a_map}) EXPECT(goc::game::ui::wrap_static_lines(wide, t, 456).size() <= 2);
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(r.press(kIdSetupPrev0));
    EXPECT(police().changed && police().value != "Set by the mod");
    EXPECT(r.press(kIdRestoreDefaults));
    // One that cannot be used says why.
    fs::create_directories(dir / "Broken", ec);
    std::ofstream(dir / "Broken" / "Constants.txt") << "1 2 3\n";
    EXPECT(r.press(kIdSetupTab0 + CustomSetup::kMods));
    const int broken = row("Broken");
    EXPECT(broken > 0);
    if (broken > 0) {
        const SetupRow b = r.menu->setup().rows(CustomSetup::kMods)[static_cast<std::size_t>(broken)];
        std::printf("  %s: %s\n", b.value.c_str(), b.help.c_str());
        EXPECT(!b.live && !b.help.empty());
        EXPECT(!r.press(kIdSetupNext0 + broken));
    }
    EXPECT(r.press(kIdSetupNext0 + row("My Mod")));
    EXPECT_EQ(r.menu->setup().mod, std::string("My Mod"));
    EXPECT(r.open(kIdPagePrimary));
    EXPECT_EQ(r.customs, 1);
    EXPECT(r.game && !r.game->files.empty());
    if (r.game)
        for (const auto& f : r.game->files) EXPECT(!f.name.empty() && !f.text.empty());
    // It is remembered, also after a restart.
    r.menu->return_to_main();
    r.step({});
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.open(kIdPageCancel));
    r.build_menu();
    r.step({});
    open_page();
    EXPECT_EQ(r.menu->setup().mod, std::string("My Mod"));
    // Broken since it was chosen: the game does not start, and the page says why.
    std::ofstream(dir / "My Mod" / "Constants.txt", std::ios::trunc) << "1 2 3\n";
    const int before = r.customs;
    EXPECT(r.open(kIdPagePrimary));
    EXPECT_EQ(r.customs, before);
    EXPECT(r.menu->state.page == MenuPage::CustomGame);
    // Gone: no mod.
    fs::remove_all(dir / "My Mod", ec);
    EXPECT(r.press(kIdSetupTab0 + CustomSetup::kMods));
    EXPECT(r.menu->setup().mod.empty());
    EXPECT_EQ(r.menu->setup().changes(CustomSetup::kMods), 0);
    // Gone while the game was closed: the page says so when it opens.
    EXPECT(r.press(kIdSetupNext0 + row("My Mod 2")));
    EXPECT(r.open(kIdPageCancel));
    fs::remove_all(dir / "My Mod 2", ec);
    r.build_menu();
    r.step({});
    r.menu->mod_folder = dir.string();
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.menu->setup().mod.empty());
    std::printf("  %s\n", r.menu->setup_note().c_str());
    EXPECT(r.menu->setup_note().find("My Mod 2 is gone") != std::string::npos);
    fs::remove_all(dir, ec);
}

// Every row of every tab can be reached and turned with the mouse, also below the fold.
GOC_TEST(cg16_page_reaches_every_row) {
    PageRig r("custom_rows");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    int turned = 0;
    for (int t = 0; t < CustomSetup::kTabs; ++t) {
        EXPECT(r.press(kIdSetupTab0 + t));
        if (t == CustomSetup::kEggs) EXPECT(r.press(kIdEggPage0 + 3));   // Its page with settings
        const int n = static_cast<int>(r.menu->setup().rows(t).size());
        for (int i = 0; i < n; ++i) {
            const SetupRow was = r.menu->setup().rows(t)[static_cast<std::size_t>(i)];
            if (!was.live || was.kind == SetupRow::Kind::Number || was.kind == SetupRow::Kind::City ||
                was.kind == SetupRow::Kind::Mod)
                continue;
            while (i >= r.menu->state.scroll + MenuScreen::kSetupRows && r.press(kIdScrollDown)) {}
            const int row = i - r.menu->state.scroll;
            const bool up = was.named || was.at < was.steps;
            EXPECT(r.press((up ? kIdSetupNext0 : kIdSetupPrev0) + row));
            EXPECT(r.menu->setup().rows(t)[static_cast<std::size_t>(i)].at != was.at);
            ++turned;
            EXPECT(r.press((up ? kIdSetupPrev0 : kIdSetupNext0) + row));
        }
        EXPECT_EQ(r.menu->setup().changes(t), 0);
    }
    std::printf("  %d rows turned, %zu kinds of business\n", turned, r.menu->setup().shops.size());
    EXPECT(turned > 100);
    EXPECT(!r.menu->setup().rules.changed());
}

GOC_TEST(cg16_page_texts_fit) {
    PageRig r("custom_fit");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    const auto& font = *r.assets.ui_font;
    const auto wide = [&](const std::string& t) { return font.text_width(t, 1.0f); };
    const auto fits = [&](const std::string& t, int room) {
        const int w = wide(t);
        if (w > room) std::printf("  too long by %d: %s\n", w - room, t.c_str());
        EXPECT(w <= room);
    };
    const auto lines = [&](const std::string& t, int room) {
        return goc::game::ui::wrap_static_lines([&](const std::string& s) { return wide(s); }, t, room).size();
    };
    CustomSetup s = r.menu->setup();
    if (!s.maps.empty()) {   // on a ready-made map some rows have other words
        s.city = s.maps[0].first;
        for (int t = 0; t < CustomSetup::kShops; ++t)
            for (const SetupRow& row : s.rows(t)) {
                fits(row.value, row.kind == SetupRow::Kind::City ? 250 : 102);
                EXPECT(lines(row.help, 456) <= 2);
            }
        s.city.clear();
    }
    for (int t = 0; t < CustomSetup::kTabs; ++t) {
        const auto rows = s.rows(t);
        const bool bar = static_cast<int>(rows.size()) > MenuScreen::kSetupRows;
        fits(std::string(CustomSetup::tab_name(t)) + " (" + std::to_string(rows.size()) + ")", 118);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            fits(rows[i].label, 156);
            EXPECT(lines(rows[i].help, 456) <= 2);
            CustomSetup one = r.menu->setup();
            aim(one, rows[i]);
            const int room = rows[i].kind == SetupRow::Kind::City ? 250 : rows[i].named ? 150 : bar ? 84 : 102;
            for (int at = 0; at <= rows[i].steps; ++at) {
                one.turn(one.rows(t)[i], at);
                fits(one.rows(t)[i].value, room);
            }
        }
    }
    fits("Set by this city", 102);
    fits("Set by the mod", 102);
    fits("In Use", 56);
    fits(goc::game::ui::bug_fixes_button_label(), 92);
    fits("Open Folder", 100);
    fits("Not used", 102);
    for (const auto& p : goc::game::ui::built_in_presets()) {
        fits(p.name, 86);
        EXPECT(lines(p.help, 456) <= 2);
    }
    for (const auto& g : goc::game::ui::bug_groups()) fits(g.title, 540);
    using Egg = MenuScreen::EggPage;   // B37
    for (const Egg page : {Egg::Leaders, Egg::Historical, Egg::Hoods, Egg::Files, Egg::Secrets})
        for (const bool lead : {false, true})
            for (const bool asked : {false, true}) EXPECT(lines(MenuScreen::eggs_help(page, lead, asked), 456) <= 2);
}

GOC_TEST(cg16_bug_list_opens_from_both_places) {
    PageRig r("bug_page");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const auto check_button = [&] {
        const auto* button = r.item(kIdBugFixes);
        EXPECT(button && button->enabled && button->label == "View " + std::to_string(goc::game::ui::bug_fix_count()) + " Fixes");
    };
    r.menu->state.opt_fix_bugs = false;
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Goals)));
    check_button();
    EXPECT_EQ(r.menu->setup().rules.get(Rule::FixOriginalBugs), 0);
    EXPECT(r.open(kIdBugFixes));
    EXPECT(r.menu->state.page == MenuPage::BugFixes);
    // The wheel goes to the end and stops there; so does the End key; Home goes back.
    goc::platform::InputFrame wheel;
    wheel.zoom_mul = 0.9f;
    for (int i = 0; i < 200; ++i) r.step(wheel);
    r.step({});
    const int end = r.menu->state.scroll;
    EXPECT(end > 50);
    goc::platform::InputFrame key;
    key.keys = {goc::platform::Key::Home};
    r.step(key);
    r.step({});
    EXPECT_EQ(r.menu->state.scroll, 0);
    key.keys = {goc::platform::Key::End};
    r.step(key);
    r.step({});
    EXPECT_EQ(r.menu->state.scroll, end);
    EXPECT(r.open(kIdPagePrimary));
    EXPECT(r.menu->state.page == MenuPage::CustomGame);
    EXPECT_EQ(r.menu->setup().rules.get(Rule::FixOriginalBugs), 0);
    EXPECT(r.open(kIdPageCancel));
    // Game Options, Advanced Options, and back there.
    EXPECT(r.open(kIdNewGame));
    EXPECT(r.open(kIdGameOptions));
    EXPECT(r.menu->state.page == MenuPage::GameOptions);
    EXPECT(r.open(kIdGameOptions));   // the same id is this page's Advanced Options
    EXPECT(r.menu->state.page == MenuPage::AdvancedOptions);
    if (!r.menu->state.opt_fix_bugs) EXPECT(r.press(kIdFixOriginalBugs));
    check_button();
    EXPECT(r.open(kIdBugFixes));
    EXPECT(r.menu->state.page == MenuPage::BugFixes);
    EXPECT_EQ(r.menu->state.scroll, 0);
    EXPECT(r.open(kIdPagePrimary));
    EXPECT(r.menu->state.page == MenuPage::AdvancedOptions);
    EXPECT(r.menu->state.opt_fix_bugs);
}

// PRESET-01: settings that became a preset's again while the name was typed are not saved over another one.
GOC_TEST(review_a_refused_preset_leaves_the_file) {
    namespace fs = std::filesystem;
    PageRig r("review_preset");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    const fs::path dir = goctest::temp_fixture_dir("review_page_presets");
    std::error_code ec;
    fs::remove_all(dir, ec);
    r.menu->preset_folder = dir.string();
    const auto text = [&] {
        std::ifstream in(dir / "MyChoice.txt", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.press(kIdSetupTab0 + static_cast<int>(RulePage::Law)) && r.press(kIdSetupPrev0));
    EXPECT(r.press(kIdPresetSave));
    r.type("MyChoice");
    r.step({});
    EXPECT(r.press(kIdPresetSave));
    const std::string before = text();
    EXPECT(before.find("police") != std::string::npos);
    for (const bool by_enter : {false, true}) {
        EXPECT(r.press(kIdSetupPrev0));
        EXPECT(r.press(kIdPresetSave));
        r.type("MyChoice");
        r.step({});
        EXPECT(r.press(kIdRestoreDefaults));   // Reset This Page: the original's settings
        if (by_enter) {
            EXPECT(r.press(kIdEditPresetName));
            goc::platform::InputFrame enter;
            enter.enter = true;
            r.step(enter);
            r.step({});
        } else {
            EXPECT(r.press(kIdPresetSave));
        }
        EXPECT(text() == before);
        EXPECT(r.item(kIdEditPresetName) == nullptr);
        EXPECT(r.press(kIdSetupPrev0));
    }
    // The writer refuses them as well, before it touches the file.
    CustomSetup s = page();
    s.folder = dir;
    s.load_presets();
    EXPECT(!s.save_preset("MyChoice") && text() == before);
    // A file that cannot be written keeps the old one.
    s.rules.set(Rule::Police, 25);
    fs::create_directories(dir / "MyChoice.txt.tmp" / "x");
    EXPECT(!s.save_preset("MyChoice") && text() == before);
    fs::remove_all(dir, ec);
}

// MENU-01: the list stands still while a slider is held, so only that setting moves.
GOC_TEST(review_a_held_slider_keeps_its_row) {
    PageRig r("review_slider");
    if (!r.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(r.open(kIdNewCustomGame));
    EXPECT(r.press(kIdSetupTab0 + CustomSetup::kShops));
    const MenuWidget* bar = r.item(kIdSetupSlide0);
    EXPECT(bar && bar->enabled);
    if (!bar) return;
    goc::platform::InputFrame in;
    in.lmb_down = true;
    in.mouse_x = static_cast<float>(bar->rect.x + bar->rect.w - 1);
    in.mouse_y = static_cast<float>(bar->rect.y + bar->rect.h / 2);
    r.click_win(in.mouse_x, in.mouse_y, true);
    for (int i = 0; i < 6; ++i) {
        goc::platform::InputFrame f = in;
        if (i == 0) f.zoom_mul = 0.8f;
        if (i == 1) f.keys.push_back(goc::platform::Key::PageDown);
        if (i == 2) f.keys.push_back(goc::platform::Key::End);
        r.step(f);
        EXPECT_EQ(r.menu->state.scroll, 0);
    }
    r.step({});
    EXPECT_EQ(r.menu->setup().rules.amounts().size(), std::size_t{1});
    in = {};
    in.zoom_mul = 0.8f;   // let go: the list moves again
    r.step(in);
    EXPECT(r.menu->state.scroll > 0);
}

// B110: "Normal" on a ready-made map is a value of its own. Back in a new city it is the ordinary one.
GOC_TEST(b110_reset_this_page_takes_the_maps_attitude_back) {
    CustomSetup s;
    s.maps = {{"Scene1", "Little Italy"}};
    s.shops = {"Bakery"};
    const int rivals = static_cast<int>(RulePage::Rivals);
    s.turn(s.rows(0)[0], 1);
    EXPECT(!s.new_city());
    for (const auto& r : s.rows(rivals))
        if (r.kind == goc::game::ui::SetupRow::Kind::Rule && r.rule == Rule::Attitude) {
            s.turn(r, 2);
            break;
        }
    s.reset(0);
    EXPECT(s.new_city());
    int changes = 0;
    for (int t = 0; t < CustomSetup::kTabs; ++t) changes += s.changes(t);
    EXPECT(changes == 0 && !s.rules.changed());
    EXPECT(s.preset_name() == CustomSetup{}.preset_name());
}

// B32: a business that no new city has (a typing error, another language's name) is named and left out of the game.
GOC_TEST(b32_a_preset_with_an_unknown_business_says_so) {
    namespace fs = std::filesystem;
    const fs::path dir = goctest::temp_fixture_dir("b32_presets");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    CustomRules r;
    r.set_amount("Bakery", 200);
    r.set_amount("Bakrey", 300);
    std::ofstream(dir / "Bread.txt", std::ios::binary) << r.text();
    CustomSetup s;
    s.shops = {"Bakery", "Laundry"};
    s.folder = dir;
    s.load_presets();
    for (int i = 0; i < 40 && s.preset_name() != "Bread"; ++i) s.turn_preset(1);
    EXPECT(s.preset_name() == "Bread");
    EXPECT(s.preset_help().find("Bakrey") != std::string::npos);
    EXPECT_EQ(s.rules.amounts().size(), std::size_t{1});
    EXPECT(s.rules.changed());
    fs::remove_all(dir, ec);
}
