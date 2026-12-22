// W51L55B pins: window z-order (0x62CC00 create-at-front, 0x62E830 raise, 0x7357E0 raise on
// either button, 0x62D850 L126 modal grab) through WindowStack::sync() and the per-instance watch
// entries.
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/frame_context.h"
#include "game/modal_stack.h"
#include "game/ui/screen.h"
#include "game/ui/watch_windows.h"
#include "game/ui/window_stack.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::game::FrameContext;
using goc::game::Selection;
using goc::game::ui::WindowId;
using goc::game::ui::WindowStack;

namespace {

// A window with an up flag, an open stamp, a grab and a scripted press / hit answer.
struct UpWin final : goc::game::ui::Screen {
    bool up = false;
    std::uint64_t stamp = 0;
    bool grab = false;
    bool consume = false;
    int hit_code = -1;
    int* calls = nullptr;
    bool is_up() const override { return up; }
    std::uint64_t open_stamp() const override { return stamp; }
    bool grabs() const override { return grab; }
    void draw(FrameContext&) override {}
    int hit(const FrameContext&, float, float) const override { return hit_code; }
    bool click(FrameContext&, float, float) override {
        if (calls) ++*calls;
        return consume;
    }
};

struct Rig {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    FrameContext fc{fb, cam, 1, sel};
    UpWin reader, week_end, quit, popup, plaque;
    WindowStack stack;
    Rig() {
        stack.bind(WindowId::Reader, reader);
        stack.bind(WindowId::WeekEnd, week_end);
        stack.bind(WindowId::Quit, quit);
        stack.bind(WindowId::BizPopup, popup);
        stack.bind(WindowId::Plaque, plaque);
    }
    // Index of `id` in the front-to-back order.
    std::size_t at(WindowId id) const {
        const auto z = stack.z_order();
        for (std::size_t i = 0; i < z.size(); ++i)
            if (z[i] == id) return i;
        return z.size();
    }
};

}  // namespace

// 0x62CC00: a window that comes up takes the front of the list; a re-open while it is up (the
// reader's re-point, 0x482770) is no create and changes nothing.
GOC_TEST(w51_361_open_goes_to_front) {
    Rig r;
    r.stack.sync();
    const auto before = r.stack.z_order();
    r.reader.up = true;
    r.stack.sync();
    EXPECT_EQ(r.at(WindowId::Reader), 2u);   // behind the two tooltips only
    r.popup.up = true;
    r.stack.sync();
    EXPECT_EQ(r.at(WindowId::BizPopup), 2u);
    EXPECT_EQ(r.at(WindowId::Reader), 3u);
    r.stack.sync();   // still up: no edge, no change
    EXPECT_EQ(r.at(WindowId::BizPopup), 2u);
    // A press the reader takes raises it (0x7357E0 -> 0x62E830); the next sync sees no new open.
    r.reader.consume = true;
    EXPECT(r.stack.click(r.fc, 1.0f, 1.0f) == WindowId::Reader);
    EXPECT_EQ(r.at(WindowId::Reader), 2u);
    r.stack.sync();
    EXPECT_EQ(r.at(WindowId::Reader), 2u);
    EXPECT_EQ(r.at(WindowId::BizPopup), 3u);
    EXPECT_EQ(r.stack.z_order().size(), before.size());
}

// The popup following another master cell is a new window: a newer open stamp re-links it at the
// front (0x752BD0 dedup), two stamps in one sync keep creation order.
GOC_TEST(w51_361_two_opens_one_frame_keep_creation_order) {
    Rig r;
    r.reader.up = r.popup.up = true;
    r.stack.sync();   // both new in one sync
    r.reader.stamp = goc::game::ui::next_open_stamp();
    r.stack.sync();   // seen: reader's stamp is newer than what the stack saw -> raised
    EXPECT_EQ(r.at(WindowId::Reader), 2u);
    // Both stamped in one frame: ascending stamp order, the later ends front-most.
    r.popup.stamp = goc::game::ui::next_open_stamp();
    r.reader.stamp = goc::game::ui::next_open_stamp();
    r.stack.sync();
    EXPECT_EQ(r.at(WindowId::Reader), 2u);
    EXPECT_EQ(r.at(WindowId::BizPopup), 3u);
}

// 0x62CC00 creates the week-ended window (type 18) and the quit dialog (type 17) at the front like any
// other; nothing pins them (0x62D850 orders the list by create / raise only). The quit dialog's grab
// (+0x3C, 0x62D850 L126) asks only it (and the clock) for a press; the week-ended window holds none.
GOC_TEST(w51_361_weekend_and_quit_not_pinned) {
    Rig r;
    r.week_end.up = true;
    r.stack.sync();
    r.reader.up = true;
    r.stack.sync();
    EXPECT(r.at(WindowId::Reader) < r.at(WindowId::WeekEnd));   // the reader paints over it
    r.quit.up = true;
    r.stack.sync();
    EXPECT(r.at(WindowId::Quit) < r.at(WindowId::Reader));
    r.popup.up = true;
    r.stack.sync();
    EXPECT(r.at(WindowId::BizPopup) < r.at(WindowId::Quit));   // nothing stays above a newer window
    // The grab: only the quit dialog is asked.
    int reader_calls = 0, quit_calls = 0;
    r.reader.calls = &reader_calls;
    r.quit.calls = &quit_calls;
    r.reader.consume = true;
    r.quit.grab = true;
    EXPECT(!r.stack.click(r.fc, 1.0f, 1.0f).has_value());
    EXPECT_EQ(reader_calls, 0);
    EXPECT_EQ(quit_calls, 1);
    r.reader.hit_code = 8;
    EXPECT_EQ(r.stack.cursor(r.fc, 1.0f, 1.0f), goc::game::ui::kClientCursor);   // the reader is not asked
    r.quit.grab = false;   // week-ended window: no grab, the reader answers
    EXPECT(r.stack.click(r.fc, 1.0f, 1.0f) == WindowId::Reader);
}

// 0x7357E0 L18: a right press raises the front-most floating window that answers, as a left press does.
GOC_TEST(w51_361_right_press_raises) {
    Rig r;
    r.plaque.hit_code = 8;
    r.stack.sync();
    EXPECT(r.at(WindowId::Reader) < r.at(WindowId::Plaque));
    EXPECT(r.stack.press_right(r.fc, 1.0f, 1.0f) == WindowId::Plaque);
    EXPECT_EQ(r.at(WindowId::Plaque), 2u);
    // Nobody answers: nothing moves.
    r.plaque.hit_code = -1;
    EXPECT(!r.stack.press_right(r.fc, 1.0f, 1.0f).has_value());
    EXPECT_EQ(r.at(WindowId::Plaque), 2u);
}

namespace {
struct WatchRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::core::World world;
    goc::game::WorldQueries wq{world, nullptr, nullptr};
    std::unique_ptr<goc::present::IsoView> no_view;
    goc::game::ui::WatchWindows ww{world, assets, wq, no_view};
    UpWin popup;
    WindowStack stack;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    FrameContext fc{fb, cam, 1, sel};
    WatchRig() {
        stack.bind(WindowId::Watch, ww);
        stack.bind(WindowId::BizPopup, popup);
    }
    // Watch window keys in front-to-back order, with 0 standing for a non-watch entry.
    std::vector<std::uint32_t> watch_order() const {
        std::vector<std::uint32_t> out;
        for (const auto& e : stack.entries())
            if (e.id == WindowId::Watch) out.push_back(e.key);
        return out;
    }
};
}  // namespace

// A type-6 window is its own z node: watch A, then a popup, then watch B paints B > popup > A, and a
// press on A takes it to the front.
GOC_TEST(w51_361_watch_instances_interleave) {
    WatchRig r;
    EXPECT(r.ww.open(1, 2000, 2000, 1));
    r.stack.sync();
    r.popup.up = true;
    r.stack.sync();
    EXPECT(r.ww.open(2, 2000, 2000, 1));
    r.stack.sync();
    const std::uint32_t ka = r.ww.wins[0].key, kb = r.ww.wins[1].key;
    EXPECT(ka != 0 && kb != 0 && ka != kb);
    const auto& es = r.stack.entries();
    std::vector<std::pair<WindowId, std::uint32_t>> got;
    for (const auto& e : es)
        if (e.id == WindowId::Watch || e.id == WindowId::BizPopup) got.push_back({e.id, e.key});
    EXPECT_EQ(got.size(), 3u);
    EXPECT(got[0].first == WindowId::Watch && got[0].second == kb);
    EXPECT(got[1].first == WindowId::BizPopup);
    EXPECT(got[2].first == WindowId::Watch && got[2].second == ka);
    // A press inside A (its title, clear of B at x >= 136) raises A over the popup and B.
    EXPECT(r.stack.click(r.fc, 40.0f, 57.0f) == WindowId::Watch);
    const auto order = r.watch_order();
    EXPECT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], ka);
    EXPECT(r.stack.entries()[2].id == WindowId::Watch && r.stack.entries()[2].key == ka);
    // The tracked array keeps creation order (a press does not reorder it).
    EXPECT(r.ww.wins[0].key == ka && r.ww.wins[1].key == kb);
}

// 0x752820: at 10 windows the OLDEST entry of the tracked array (creation / recycle order,
// not the z-back-most) takes the new person and is raised to the front.
GOC_TEST(w51_361_watch_recycle_takes_oldest_created) {
    WatchRig r;
    for (std::uint32_t id = 1; id <= 10; ++id) EXPECT(r.ww.open(id, 3000, 3000, 1));
    r.stack.sync();
    const std::uint32_t first_key = r.ww.wins.front().key;
    // A press raises window #1 (the first created) to the front of the z order...
    r.stack.raise(WindowId::Watch, first_key);
    EXPECT_EQ(r.watch_order().front(), first_key);
    // ...but the recycle still takes it ("oldest created"), retargets it and raises it.
    r.stack.raise(WindowId::Watch, r.ww.wins[3].key);   // another one is now front-most
    EXPECT(!r.ww.open(42, 3000, 3000, 1));
    EXPECT_EQ(r.ww.wins.back().ent_index1, 42u);
    EXPECT_EQ(r.ww.wins.back().key, first_key);
    r.stack.sync();
    EXPECT_EQ(r.watch_order().front(), first_key);
    EXPECT_EQ(r.watch_order().size(), 10u);
}
