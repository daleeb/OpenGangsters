// pins: the business info popup moved out of app.cpp's run()
// into game/ui/biz_popup (a Screen for the window stack). The chrome routing
// (cursor slots, the close-box teardown, the 4-px title drag), the caption
// arm and the spinner release run on a bare world; the strip routing (the
// Commence / Cease Trading toggle through SimCommands::set_trading, the collect deny,
// the cursor's live / dead slots) on Scene1 with a pinned human racket — the
// --dump-frame --popup-racket recipe. Pixels: the golden popup frames.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FrameContext;
using goc::game::Selection;
using goc::game::ui::BizPopupWindow;
using goc::game::ui::UiCue;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    std::vector<std::pair<UiCue, float>> rows;
    void play(UiCue c) override { rows.emplace_back(c, 0.0f); }
};

struct PopRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    CueLog cues;
    std::vector<std::size_t> roster;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;

    explicit PopRig(bool load_assets) {
        if (load_assets) assets_ok = assets.load(vfs);
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_bizpop_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    BizPopupWindow make() {
        return BizPopupWindow(*ctx, *wq, cues,
                              [](const goc::core::Entity&) {
                                  return static_cast<const goc::assets::Sprite*>(
                                      nullptr);
                              },
                              roster);
    }
};

bool load_scene1(goc::core::World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

}  // namespace

// No selection / an unplaced popup route nothing; the first draw seeds the
// (12,58) berth; the movable title shows the move arrows (402 -> 11), the
// close box the arrow, the client the crosshair; the title arms the 4-px
// quantised drag; the close box tears the page down and drops the
// selection (a staged wage page would commit first — §8.2).
template <class T>
constexpr bool biz_popup_has_status = requires(T t) { t.status; };

GOC_TEST(biz_popup_chrome_routing) {
    PopRig r(false);
    BizPopupWindow pop = r.make();
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), -1);
    EXPECT(!pop.click(fc, 60.0f, 65.0f));
    r.sel.active = true;   // plain ground: no strip, no photo
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), -1);   // unplaced
    pop.draw(fc);
    EXPECT(pop.state.x == 12.0f && pop.state.y == 58.0f);
    const goc::game::ui::BizLayout L = pop.layout_for(r.sel, nullptr);
    EXPECT(!L.strip && !L.photo && L.content_y == 0 && L.header_x == 4);
    EXPECT_EQ(L.ch, goc::game::ui::kBizH);
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), 11);    // title
    EXPECT_EQ(pop.hit(fc, 20.0f, 65.0f), 8);     // close box
    EXPECT_EQ(pop.hit(fc, 60.0f, 120.0f), 10);   // client
    EXPECT_EQ(pop.hit(fc, 5.0f, 65.0f), -1);     // outside
    EXPECT(pop.click(fc, 60.0f, 120.0f));        // the body swallows
    EXPECT(r.cues.rows.empty());
    EXPECT(pop.click(fc, 60.0f, 65.0f) && pop.state.dragging);
    goc::platform::InputFrame in;
    in.lmb_down = true;
    in.mouse_x = 103.0f;
    in.mouse_y = 90.0f;
    pop.follow_drag(in);
    EXPECT(pop.state.x ==
           static_cast<float>(static_cast<int>(103.0f - 48.0f) & ~3));
    EXPECT(pop.state.y == 90.0f - 7.0f);
    in.mouse_x = 2.0f;
    pop.follow_drag(in);
    pop.draw(fc);
    EXPECT(pop.state.x == 0.0f && pop.state.y == 83.0f);
    in.lmb_down = false;
    pop.follow_drag(in);
    EXPECT(!pop.state.dragging);
    // The close box: the confirm page dies unanswered, the selection drops.
    pop.state.mode = 3;
    pop.state.confirm_text = "q";
    EXPECT(pop.click(fc, pop.state.x + 8.0f, pop.state.y + 5.0f));
    EXPECT(!r.sel.active && pop.state.mode == 1);
    EXPECT(pop.state.confirm_text.empty());
    EXPECT(r.cues.rows.size() == 1 &&
           // Cues carry no per-call gain any more (the
           // old 0.6f pin); the level is the retail buffer volume.
           r.cues.rows[0].first == UiCue::Click);
}

// The caption arm (3): the same widget keeps its clock running,
// another restarts it; a released spinner disarms; nothing is captioned
// without a selection or mid-drag.
GOC_TEST(biz_popup_caption_arm_and_spinner_release) {
    PopRig r(false);
    BizPopupWindow pop = r.make();
    pop.arm_hover(0, 0.1);
    EXPECT(pop.hover.id == 0 && pop.hover.t == 0.0);
    pop.arm_hover(101, 0.1);
    EXPECT(pop.hover.id == 101 && pop.hover.t == 0.0);
    pop.arm_hover(101, 0.25);
    pop.arm_hover(101, 0.25);
    EXPECT(pop.hover.t == 0.5);
    pop.arm_hover(408, 0.1);
    EXPECT(pop.hover.id == 408 && pop.hover.t == 0.0);
    EXPECT_EQ(pop.widget_at(r.sel, 30.0f, 90.0f, 1), 0);
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    pop.state.spin_dir = 1;
    pop.state.spin_hold = 0.2;
    goc::platform::InputFrame in;   // LMB up
    pop.spin_repeat(in, 0.5, fc, false);
    EXPECT(pop.state.spin_dir == 0 && pop.state.spin_hold == 0.0);
}

// Scene1 + a business whose racket the human gang holds (the --popup-racket
// pin): the full strip lays out; slot 'd' (Commence / Cease Trading, 0x686300) shows the
// arrow and clears 0x100 / sets 0x40, a second click sets 0x100 back; slot 'e' (collect) then denies with
// its reason; a click off the four slots stays in the dead strip (deny 9).
GOC_TEST(biz_popup_strip_on_a_human_racket) {
    PopRig r(true);
    if (!r.assets_ok || !r.assets.econ || !load_scene1(r.world)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int human = goc::game::human_gang_idx(r.world);
    EXPECT(human >= 0);
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::core::Cell* biz = nullptr;
    for (const goc::core::Cell& c : g.cells())
        if (c.is_business() && c.racket_gang < 0 && c.runner_gang < 0) {
            biz = goc::game::resolve_master(g, c);
            if (biz) break;
        }
    EXPECT(biz != nullptr);
    if (!biz || human < 0) return;
    goc::core::Cell* mut = const_cast<goc::core::CityGrid*>(r.world.grid())
                               ->at_mutable(biz->fine_col, biz->fine_row);
    mut->racket_gang = static_cast<std::int8_t>(human);
    mut->racket_level = 1;
    const int fc0 = biz->fine_col, fr0 = biz->fine_row;
    auto info = goc::game::make_cell_info(g, *r.assets.econ, fc0, fr0,
                                          r.world.economy());
    EXPECT(info.has_value());
    if (!info) return;
    r.sel.active = true;
    r.sel.fc = fc0;
    r.sel.fr = fr0;
    r.sel.info = *info;
    BizPopupWindow pop = r.make();
    // The unstaffed shop uses palette 0 for its header. Verify the
    // rendered text as well as the ink number returned by header_text.
    if (r.assets.ui_font && r.assets.pal) {
        const auto occupied = mut->occupied;
        const auto runner = mut->runner_entity;
        mut->occupied = false;
        mut->runner_entity = 0;
        int index = -1;
        (void)pop.header_text(r.sel, index);
        EXPECT_EQ(index, 0);
        FrameContext frame{r.fb, r.cam, 1, r.sel};
        pop.draw(frame);
        const auto layout = pop.layout_for(r.sel, mut);
        const int x = static_cast<int>(pop.state.x) + 4 + layout.header_x;
        const int y = static_cast<int>(pop.state.y) + 21 + layout.content_y + 4;
        const auto ink = (*r.assets.pal)[0];
        int count = 0;
        for (int row = y; row < y + pop.row_h(); ++row)
            for (int col = x; col < x + 100; ++col) {
                const auto p = r.fb.px[static_cast<std::size_t>(row) * r.fb.w + col];
                if (p.a == 255 && p.r == ink.r && p.g == ink.g && p.b == ink.b) ++count;
            }
        EXPECT(count > 10);
        mut->occupied = occupied;
        mut->runner_entity = runner;
    }
    // Re-pin (GH#1 player report; retail 0x6B4BC0): the header is the occupier's
    // name or one of the two fixed lines. No "Owner:" text and no "(gang)" / "(defiant)" /
    // "(cowed)" suffix exist in the exe (the recode's attach_owner line is retired).
    {
        int ink_index = -1;
        const std::string hdr = pop.header_text(r.sel, ink_index);
        EXPECT(!hdr.empty());
        EXPECT(hdr.find("Owner:") == std::string::npos);
        EXPECT(hdr.find("(cowed)") == std::string::npos && hdr.find("(gang)") == std::string::npos &&
               hdr.find("(defiant)") == std::string::npos);
        EXPECT(ink_index == 0 || ink_index == 21 || ink_index == 176);
        if (ink_index == 0)
            EXPECT(hdr == "You don't have anyone running this business." ||
                   hdr == "Don't know who's running this place, boss.");
    }
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    pop.draw(fc);
    // STRIP-01 (1.6 re-pin; vt+0x5C = 0x61FB40): a shop we only protect has no strip; one we run has.
    EXPECT(!pop.layout_for(r.sel, r.wq->biz_cell(fc0, fr0)).strip);
    mut->runner_gang = static_cast<std::int8_t>(human);
    const goc::game::ui::BizLayout L =
        pop.layout_for(r.sel, r.wq->biz_cell(fc0, fr0));
    EXPECT(L.strip && L.photo && L.content_y == goc::game::ui::kBizStripH);
    const float cx0 = pop.state.x + 4.0f, cy0 = pop.state.y + 21.0f;
    EXPECT_EQ(pop.hit(fc, cx0 + 12.0f, cy0 + 10.0f), 8);    // slot 'd'
    EXPECT_EQ(pop.hit(fc, cx0 + 100.0f, cy0 + 10.0f), 9);   // filler: dead
    EXPECT_EQ(pop.widget_at(r.sel, cx0 + 12.0f, cy0 + 10.0f, 1), 100);
    EXPECT(pop.click(fc, cx0 + 12.0f, cy0 + 10.0f));
    // Retail prints nothing - the panel has no status member at all (0x6B3DE0).
    static_assert(!biz_popup_has_status<decltype(pop.state)>);
    EXPECT_EQ(static_cast<int>(r.wq->biz_cell(fc0, fr0)->order_flags & 0x140), 0x40);  // Cease
    EXPECT_EQ(static_cast<int>(r.wq->biz_cell(fc0, fr0)->racket_gang), human);          // racket kept
    EXPECT(r.cues.rows.back().first == UiCue::Click);
    EXPECT(pop.layout_for(r.sel, r.wq->biz_cell(fc0, fr0)).strip);
    EXPECT_EQ(pop.hit(fc, cx0 + 12.0f, cy0 + 10.0f), 8);   // state 0: still live
    EXPECT(pop.click(fc, cx0 + 12.0f, cy0 + 10.0f));        // Commence
    EXPECT((r.wq->biz_cell(fc0, fr0)->order_flags & 0x100) != 0);
    // REPAIR-01 (BIZ-03): slot 'e' = Repair Business (0x6B10A0's +0x121): dead with nothing to mend, else
    // it switches the payment on and off (0x6864F0). It was a Collect order.
    mut->works_state = 0;
    EXPECT_EQ(pop.widget_at(r.sel, cx0 + 36.0f, cy0 + 10.0f, 1), 0);   // a dead button has no caption
    EXPECT_EQ(pop.hit(fc, cx0 + 36.0f, cy0 + 10.0f), 9);
    EXPECT(pop.click(fc, cx0 + 36.0f, cy0 + 10.0f));
    EXPECT(r.cues.rows.back().first == UiCue::Invalid);
    EXPECT(!mut->works_funded);
    mut->works_state = 2;
    mut->works_weeks = 3;
    mut->works_pool = 600;
    EXPECT_EQ(pop.widget_at(r.sel, cx0 + 36.0f, cy0 + 10.0f, 1), 101);
    EXPECT_EQ(pop.hit(fc, cx0 + 36.0f, cy0 + 10.0f), 8);
    EXPECT(pop.click(fc, cx0 + 36.0f, cy0 + 10.0f));
    EXPECT(r.cues.rows.back().first == UiCue::Click);
    EXPECT(mut->works_funded);
    EXPECT(pop.click(fc, cx0 + 36.0f, cy0 + 10.0f));
    EXPECT(!mut->works_funded);
}

// The Scene1 Tenement Block's coloured wage used to spill into the
// street. Keep each row inside the two 4 px margins, including the
// continuation, and measure the spinner from the last rendered row.
GOC_TEST(biz_popup_manager_pay_wraps_above_rate_controls) {
    PopRig r(true);
    if (!r.assets_ok || !r.assets.econ || !load_scene1(r.world)) {
        std::puts("  (no install - skip)");
        return;
    }
    const auto& grid = *r.world.grid();
    const auto* part = grid.at(98, 82);
    const auto* cell = part ? goc::game::resolve_master(grid, *part) : nullptr;
    auto info = goc::game::make_cell_info(grid, *r.assets.econ, 98, 82, r.world.economy());
    EXPECT(cell && info && r.assets.ui_font);
    if (!cell || !info || !r.assets.ui_font) return;
    // Match --popup-rate, which binds the first live human gangster.
    const int human = goc::game::human_gang_idx(r.world);
    const auto& people = r.world.entities().all();
    std::size_t i = 0;
    for (; i < people.size(); ++i)
        if (people[i].kind == goc::core::EntityKind::Person &&
            people[i].alive && people[i].gang == human) break;
    EXPECT(i < people.size());
    if (i == people.size()) return;
    auto* owner = const_cast<goc::core::Cell*>(cell);
    owner->runner_gang = static_cast<std::int8_t>(human);
    owner->runner_entity = static_cast<std::uint32_t>(i + 1);
    r.world.set_planning_enabled(true);   // 0x6B10A0 @0x6B180B: his wage and Sack are for the planning
    r.world.enter_planning();
    r.sel.active = true;
    r.sel.fc = 98;
    r.sel.fr = 82;
    r.sel.info = *info;
    auto pop = r.make();
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    pop.draw(fc);
    const float cx = pop.state.x + 4.0f;
    const float cy = pop.state.y + 21.0f;
    const float rate_y = cy + goc::game::ui::kBizStripH + goc::game::ui::kBizBtnY + 12.0f;
    const auto original = people[i].wage;
    const int rate = people[i].paid_wage();
    EXPECT(pop.click(fc, cx + 135, rate_y));
    EXPECT_EQ(pop.state.mode, 4);
    EXPECT_EQ(pop.state.wage, rate);
    const auto rows = pop.body_rows_for(r.sel, cell);
    const auto layout = pop.layout_for(r.sel, cell);
    EXPECT(layout.strip);
    EXPECT_EQ(layout.body_y, goc::game::ui::kBizStripH + 75);
    EXPECT_EQ(layout.body_rows, static_cast<int>(rows.size()));
    EXPECT_EQ(layout.cluster_y, layout.body_y + layout.body_rows * pop.row_h() + 4);
    int lines = 0, wages = 0;
    std::string sentence;
    for (const auto& l : rows) {
        std::string text = l.text;
        for (const auto& [run, ink] : l.runs) {
            if (run.starts_with("$")) {
                ++wages;
                EXPECT(ink.r == 49 || ink.r == 158);
            }
            text += run;
        }
        EXPECT(r.assets.ui_font->text_width(text, 1) <= goc::game::ui::kBizW - 8);
        if (lines++) sentence += " ";
        sentence += text;
        if (sentence.ends_with(" a week.")) break;
    }
    EXPECT(lines >= 1);   // 0x6B1840: the surname alone (vt+0x74), so a short name needs no second line
    EXPECT_EQ(wages, 1);
    EXPECT(sentence.starts_with("You're paying "));
    EXPECT(sentence.ends_with(" $" + std::to_string(people[i].paid_wage()) + " a week."));

    pop.close_window(r.sel);
    EXPECT_EQ(people[i].wage, original);
    r.sel.active = true;
    EXPECT(pop.click(fc, cx + 135, rate_y));
    EXPECT_EQ(pop.state.mode, 4);
    EXPECT(pop.click(fc, cx + 82, cy + layout.cluster_y + 26));
    EXPECT_EQ(pop.state.wage, rate + 1);
    pop.close_window(r.sel);
    EXPECT_EQ(people[i].paid_wage(), rate + 1);

    // BIZ-02: the edit is saved when the window goes to another place (0x6B0700) and by the Sack
    // question (0x6B3DE0 case 408). The trading button's own re-populate drops it in the original
    // (0x6B10A0), and keeps it with "Fix original bugs".
    const auto edit = [&](int want) {
        r.sel.active = true;
        pop.state.mode = 1;
        EXPECT(pop.click(fc, cx + 135, rate_y));
        EXPECT_EQ(pop.state.mode, 4);
        EXPECT(pop.click(fc, cx + 82, cy + layout.cluster_y + 26));
        EXPECT_EQ(pop.state.wage, want);
    };
    edit(rate + 2);
    pop.save_wage_page(r.sel);
    EXPECT_EQ(people[i].paid_wage(), rate + 2);
    edit(rate + 3);
    EXPECT(pop.click(fc, cx + 80, rate_y));   // 408, Sack: the question
    EXPECT_EQ(pop.state.mode, 5);
    EXPECT_EQ(people[i].paid_wage(), rate + 3);
    r.world.set_fix_original_bugs(false);
    edit(rate + 4);
    EXPECT(pop.click(fc, cx + 12, cy + 10));   // Commence / Cease Trading
    EXPECT_EQ(pop.state.mode, 1);
    pop.close_window(r.sel);
    EXPECT_EQ(people[i].paid_wage(), rate + 3);
    r.world.set_fix_original_bugs(true);
    edit(rate + 4);
    EXPECT(pop.click(fc, cx + 12, cy + 10));
    pop.close_window(r.sel);
    EXPECT_EQ(people[i].paid_wage(), rate + 4);
}
