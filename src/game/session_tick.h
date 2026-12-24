// The frame driver's fixed sim step and its post-step
// feeds, moved out of run()'s PLAYING branch verbatim — the one owner-side
// advance, the weekly rollover chain, the authentic sound-event
// feed and the telegram feed. The frame driver calls them in this order
// each street / book frame, between the click routing and the timers.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace goc::core {
class World;
struct FrameClock;
}
namespace goc::present {
class Camera;
struct Framebuffer;
}  // namespace goc::present

namespace goc::game {

// Presentation state only, never serialized. Uses the same clock as the
// simulation so presenting and input processing count against the window.
class FastWindow {
public:
    void step(core::World& world, double dt, core::FrameClock& clock);

private:
    double end_ = -1.0;
    double next_ = -1.0;
    bool idle_ = false;
};

namespace mp {
class Match;
}
// One frame of a multiplayer game: the shared stream's entries at their ticks, and between
// them the same window as in single player, stopped where the host has not cleared the next tick.
void match_step(mp::Match& match, core::World& world, FastWindow& window, double dt,
                core::FrameClock& clock);

struct AppContext;
struct SoundDirector;

namespace ui {
class MsgReader;
class UiCues;
struct WeekEnd;
namespace book {
struct BookState;
}
}  // namespace ui

class SessionTick {
public:
    SessionTick(const AppContext& app, SoundDirector& snd,
                ui::book::BookState& clip,
                ui::MsgReader& msg_reader, ui::UiCues& ui_cues,
                ui::WeekEnd& week_end, const std::string& scene_name,
                bool auto_present_news, std::function<void()> hof_score_write,
                std::function<void()> clip_rebuild_roster)
        : app_(app), snd_(snd), clip_(clip),
          msg_reader_(msg_reader), ui_cues_(ui_cues), week_end_(week_end),
          scene_name_(scene_name), auto_present_news_(auto_present_news),
          hof_score_write_(std::move(hof_score_write)),
          clip_rebuild_roster_(std::move(clip_rebuild_roster)) {}

    // The last weekly autosave's result (a log latch: the failure surface is
    // retail's error box, raised by the caller).
    bool autosave_fail_streak = false;
    // The weekly rotating autosave (Autosave_WeeklySave 0x7041E0), written at the
    // management screen's exit - Begin YES, the Ctrl+Q quit - not at the rollover. `cam` /
    // `zoom` = the street view the file records. Returns false on a write failure.
    bool write_weekly_autosave(const present::Camera& cam, float zoom);
    // The session-scoped case trackers (primed by the session-UI reset):

    // The running multiplayer match, or null: set every frame before step().
    void set_match(mp::Match* m) { match_ = m; }

    // The one owner-side sim step: advance the World by `dt`
    // (its fixed-step scheduler), timing it into `perf_sim`. Returns the
    // week before the step. `fast_path`: hand the World the wall
    // clock for retail's speed-10 fast path (0x729DD0) - off under --fixed-dt
    // QA, where every frame must run the same ticks.
    std::uint32_t step(double dt, double& perf_sim, bool fast_path = false,
                       const present::Camera* cam = nullptr,
                       const present::Framebuffer* fb = nullptr,
                       std::function<void()> before_tick = {});
    // The rollover chain when the step crossed a week (stop-all,
    // the HoF re-score, the digest, the ledger bank), the Weekly
    // report + the interstitial / paper. (The weekly autosave moved to Begin.)
    void rollover(std::uint32_t week_before);
    // The authentic sound events (Part A/C): the case
    // chime + the SoundEventService observer at the street camera.
    void sound_feed(const present::Camera& cam, const present::Framebuffer& fb,
                    double dt);
    // While the Rooftop / City Plan is the full-screen view, its frame's listener
    // (a view focus) replaces the street camera and the feed takes the 0x6A6D60 path; the app sets
    // it every frame (`on` false = the street's 0x6A5E40).
    void set_map_listener(bool on, float fx = 0.0f, float fy = 0.0f) {
        map_listener_ = on;
        map_fx_ = fx;
        map_fy_ = fy;
    }
    // The telegram feed (Message_Enqueue 0x481C20 consumers).
    void telegram_feed();

private:
    mp::Match* match_ = nullptr;
    bool map_listener_ = false;
    float map_fx_ = 0.0f, map_fy_ = 0.0f;
    // Wall-clock bookkeeping (never saved).
    bool wall_clock_frame_ = false;
    double last_drain_ = -1.0;       // steady-clock seconds of the last sound drain
    FastWindow fast_window_;
    const AppContext& app_;
    SoundDirector& snd_;
    ui::book::BookState& clip_;
    ui::MsgReader& msg_reader_;
    ui::UiCues& ui_cues_;
    ui::WeekEnd& week_end_;
    const std::string& scene_name_;
    const bool auto_present_news_;
    std::function<void()> hof_score_write_;
    std::function<void()> clip_rebuild_roster_;
};

}  // namespace goc::game
