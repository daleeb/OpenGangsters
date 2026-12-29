#include "game/session_tick.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

#include "core/sim/news_digest.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/mp/match.h"
#include "game/news_seam.h"
#include "game/sim_commands.h"
#include "game/sound_director.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/msg_reader.h"
#include "game/ui/street_overlays.h"
#include "game/ui/ui_cues.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game {

using core::sanitize_save_stem;

// Reverses the presentation choice of 2026-12-04.
// Return to the normal draw / present / input loop between whole ticks.
// The tick schedule is still 0x729DD0: one 400 ms wall window,
// including the idle tail after the week latch, then one Sleep(5).
void FastWindow::step(core::World& world, double dt, core::FrameClock& clock) {
    using core::Scheduler;
    constexpr double slice = 0.031;   // leave ~2 ms for drawing and input
    double now = clock.now();
    if (end_ >= 0.0 && now >= end_) {
        next_ = end_ + Scheduler::kRetailFastSleepSeconds;
        end_ = -1.0;
    }
    clock.resume_burst = end_ >= 0.0;
    if (world.scheduler().paused() ||
        (!clock.resume_burst && !world.scheduler().fast_path_ready())) {
        *this = {};
        world.advance(dt, &clock);
        return;
    }
    if (!clock.resume_burst) {
        if (now < next_) {
            clock.sleep_until(next_);
            now = clock.now();
        }
        end_ = now + Scheduler::kRetailFastWindowSeconds;
        idle_ = false;
    }
    clock.window_seconds = std::min(slice, end_ - now);
    if (idle_) {
        // 0x663EF0 L124: no next-week work during the rest of this window.
        clock.sleep_until(now + clock.window_seconds);
    } else {
        const auto week = world.week();
        world.advance(dt, &clock);
        idle_ = world.week() != week;
    }
    // A long final tick can overrun the window. Count the gap from its end.
    now = clock.now();
    if (now >= end_) {
        next_ = now + Scheduler::kRetailFastSleepSeconds;
        end_ = -1.0;
    }
}

void match_step(mp::Match& match, core::World& world, FastWindow& window, double dt,
                core::FrameClock& clock) {
    // Each round ends at an entry's tick or with the frame's share of ticks; a frame rarely has more
    // than two. The rest waits for the next frame.
    for (int round = 0; round < 16; ++round) {
        match.apply_due();
        match.gate(clock);
        window.step(world, dt, clock);
        if (!match.apply_due()) break;
    }
}

// (the bodies moved verbatim from the frame driver; the locals
// alias the shell's objects under run()'s historical names.)
std::uint32_t SessionTick::step(double dt, double& perf_sim, bool fast_path,
                                const present::Camera* cam,
                                const present::Framebuffer* fb,
                                std::function<void()> before_tick) {
    const core::World& world = app_.world;
    core::World& sim_world = app_.sim_world;
    const std::uint32_t week_before = world.week();
    // A finished game does not run. The outcome block only pauses
    // the scheduler at the end of the street frame, and P, the strip's
    // Pause, the clock and the menu's Continue un-pause it - each then ran a
    // frame's worth of ticks before the next re-pause, and the sim ran on
    // under an open book (that branch never reaches the pause). Retail ends
    // the session at the outcome (0x72C570): no tick follows it.
    if (world.outcome() != core::Outcome::None) return week_before;
    const auto sim_t0 = std::chrono::steady_clock::now();
    // The paced pass and the per-tick speed keys,
    // sound and telegram inserts use the same clock at every speed.
    if (fast_path || match_) {   // a match needs the clock: --fixed-dt has no say in it
        using Clock = std::chrono::steady_clock;
        const auto now_s = [] {
            return std::chrono::duration<double>(Clock::now().time_since_epoch())
                .count();
        };
        wall_clock_frame_ = true;
        core::FrameClock clock;
        clock.now = now_s;
        clock.sleep_until = [now_s](double until) {
            const double d = until - now_s();
            if (d > 0.0)
                std::this_thread::sleep_for(std::chrono::duration<double>(d));
        };
        if (cam != nullptr && fb != nullptr)
            clock.after_tick = [this, cam, fb] {
                sound_feed(*cam, *fb, 0.0);
                telegram_feed();
            };
        else
            clock.after_tick = [this] { telegram_feed(); };
        clock.before_tick = std::move(before_tick);
        if (match_) match_step(*match_, sim_world, fast_window_, dt, clock);
        else fast_window_.step(sim_world, dt, clock);
    } else {
        fast_window_ = {};
        wall_clock_frame_ = false;
        sim_world.advance(dt);
    }
    perf_sim += std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - sim_t0)
                    .count();
    return week_before;
}

void SessionTick::rollover(std::uint32_t week_before) {
    const core::World& world = app_.world;
    SoundDirector& snd = snd_;
    ui::book::BookState& clip = clip_;
    ui::WeekEnd& week_end = week_end_;
    const bool auto_present_news = auto_present_news_;
    const auto& hof_score_write = hof_score_write_;
    const auto& clip_rebuild_roster = clip_rebuild_roster_;
    if (world.week() != week_before) {
        // Rollover step 2 (0x65FA00 -> 0x6ABA70) stops
        // every sound - the playing events, the pending lists and
        // the speech queue; the entity loops re-arm from the next
        // observed frame.
        snd.stop_all();
        // The retail rollover chain re-scores the human
        // gang's HoF row EVERY week (0x66071F-0x660785: evaluate →
        // score per human gang; the file rewrites, the same-career
        // row updates in place). The final pass — outcome latched,
        // bonus folded — belongs to the game-over block below.
        if (world.outcome() == core::Outcome::None) hof_score_write();
        // R3 (settled statically): 0x703BC0 / 0x7045F0 rerun the
        // management ctor 0x5FC8F0 at every entry, whose 0x594EA0 zeroes the
        // section sub-pages (+0x3B90..): no carry-over between papers.
        clip.news_sub = {};
        clip.pers_tab = 0;   // 0x5FC8F0 L67 on the week's re-created panel
        clip.pers_card_tab = -1;   // GU27: and +14084 := 1 (L75): the rebuild fills
        clip.pers_dirty = true;
        // The same window build: 0x5FC8F0 -> 0x74E8D0 (own tab, no snitch, no offer, no toggles),
        // then 0x5FD8A0 L85 -> 0x751230 fills the tabs with the snitches of this week.
        ui::book::diplomacy_begin(clip, world);
        ui::book::new_map_window(clip);
        // No autosave here. Retail's weekly save is the management screen's exit
        // (0x5E4500 state 4-6: the Begin YES 0x5EE440 and the Ctrl+Q quit, both ahead of the
        // leave), so it is written at Begin / on the quit chord (write_weekly_autosave, called
        // from app.cpp) with the planning window's edits in it; the planning-off flow writes
        // it at the rollover tail's begin instant (World::set_begin_instant_hook).
    }
    if (world.week() != week_before && world.last_week().businesses > 0) {
        const auto& r = world.last_week();
        std::printf("[week %u] %d businesses  income $%ld  costs $%ld  net $%ld\n",
                    r.week, r.businesses, r.gross_income, r.running_costs, r.net);
        // Retail files no week-end telegram (the rollover 0x65FA00 is reached only
        // from 0x5C3BC0; the twelve Message_Enqueue builders never run there).
        // Week flow: the rollover interposes
        // the type-18 "week ended" interstitial — RETURN / OK / the
        // 300-tick auto-advance then opens the book on the paper.
        // With the book already open the paper presents directly.
        // Skipped once the outcome has latched — the game-over
        // reel/banner owns the screen from here.
        if (auto_present_news &&
            world.outcome() == core::Outcome::None) {
            if (clip.open) {
                clip.saveload = false;
                clip.news = true;
                clip.news_tab = 0;
                clip.news_auto = true;
                clip.news_auto_t = 0.0;
                clip.news_week = r.week;
                clip_rebuild_roster();
                clip.map_dirty = true;
                std::printf("[news] week %u paper presented\n", r.week);
            } else {
                week_end.active = true;
                week_end.week = r.week;
                week_end.t = 0.0;
                week_end.ok = false;
                week_end.ret_fired = false;
            }
        }
    }
}

// Autosave_WeeklySave 0x7041E0 (single player): "Week <counter + 1>.011" (even counter) /
// ".012" (odd) is written - the vault's slots 11 / 12 and the slot's listed file goes. The
// original unlinks it first; here it stays until the new one is whole (SAVE-01). Skipped once the outcome has latched (the world+0xB0 saving-gate stand-in;
// city+0x2EC2 set = no autosave of any week, 0x7041E0 L36). Returns the writer's result, as the
// retail function does; the caller owns the failure surface (0x7044B0's error box).
bool SessionTick::write_weekly_autosave(const present::Camera& cam, float zoom) {
    const core::World& world = app_.world;
    if (world.outcome() != core::Outcome::None) return true;
    if (world.multiplayer()) return true;   // a match has no single-player save
    if (world.tutorial()) return true;   // 0x7041EF-@0x704206: `if (city[11970]) return 1;`
    std::error_code aec;
    std::filesystem::create_directories("saves", aec);
    core::SaveView asv{cam.x(), cam.y(), zoom, true};
    const int aslot = ui::book::autosave_slot(world.week());
    const std::string listed = ui::book::listed_slot_file(aslot);
    const std::string apath = ui::book::autosave_file(world.week());
    if (core::save_world_state(world, scene_name_, apath, &asv)) {
        core::drop_replaced_save(listed, apath);
        std::printf("[autosave] week %u -> %s\n", world.week(), apath.c_str());
        autosave_fail_streak = false;
        return true;
    }
    std::printf("[autosave] week %u FAILED -> %s\n", world.week(), apath.c_str());
    autosave_fail_streak = true;
    return false;
}

// ---- authentic sound events ----
// (Part A/C, replaces the corpse-count/racket
// heuristics.) A fresh case
// on the player's gang rings the telegram (IncommingMessage.raw,
// the fixed UI id at SoundMgr+0x27E4). Everything else - order
// acks/arrival barks from the sub_401F32 call table, the kill
// gunshot spread + death voice, arrest Freeze/GotMe, racket-flip
// OkWeak, engine/footstep loop voices - is observed and localized
// (Log.dat pan + linear attenuation) by the SoundEventService;
// the director maps its commands onto the SDL device.
void SessionTick::sound_feed(const present::Camera& cam,
                             const present::Framebuffer& fb, double dt) {
    const core::World& world = app_.world;
    core::World& sim_world = app_.sim_world;
    SoundDirector& snd = snd_;
    if (wall_clock_frame_) {
        // The drains run per tick; the sound service's dt is the wall time
        // since the previous drain.
        const double t = std::chrono::duration<double>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
        dt = last_drain_ >= 0.0 ? t - last_drain_ : dt;
        last_drain_ = t;
    }
    SoundListener lis;
    lis.x = cam.x();
    lis.y = cam.y();
    lis.view_w = fb.w;
    lis.view_h = fb.h;
    lis.zoom = cam.zoom();
    lis.speed_mult = core::Scheduler::speed_multiplier(
        world.scheduler().speed_level());
    lis.paused = world.scheduler().paused();
    // The week-complete latch (+0x16E8) holds the street's sound (0x709380).
    lis.hold = week_end_.active;
    // It is up until "Begin the Working Week": the paper and the planning book are silent, too.
    lis.planning = world.planning();
    // The Rooftop / City Plan frame's listener (0x754E30, 0x4EC770
    // -> 0x6A6D60, whose a4 zoom flag is 0).
    if (map_listener_) {
        lis.x = map_fx_;
        lis.y = map_fy_;
        lis.zoom = 1.0f;
        lis.map_view = true;
    }
    // Frame driver: SoundEventService::update drains the order
    // system's audio-feedback + exchange feeds (World&).
    // No music follows combat (jukebox +3 / +4 are
    // the GameAmbient / InterfaceAmbient options, 0x514D40).
    (void)snd.update(sim_world, lis, dt);
}

// ---- telegram feed (Message_Enqueue 0x481C20 consumers): the
// sim events that filed telegrams in the original land in the
// inbox here — police cases, member arrests, gang-war deaths,
// a new mayor. Cues marked quiet where the sound-event sweep
// above already rang for the same beat.
void SessionTick::telegram_feed() {
    SimCommands& cmd = app_.cmd;
    ui::MsgReader& msg_reader = msg_reader_;
    ui::Inbox& inbox = msg_reader.inbox;
    // The v0.13.50 dead/arrested counter stand-ins are retired: the builders drained
    // below deliver the retail sources. The recode's "Police open a case" and "A new
    // mayor" telegrams (and their chimes) are gone - retail files only the twelve builders'
    // records (the sole Message_Enqueue 0x481C20 callers).
    // Drain the sim-side telegram builders — the
    // twelve retail Msg_* records (member reports, raids,
    // sightings, the order-report family), already gate-checked
    // (human inbox / generation mutes / same-week dedup) by
    // World::run_telegram_builders. The retail body template
    // "%s: %s\n%s: %s\n%s: %s" = From / Location / Message;
    // the title slot carries the Message line (toast text).
    // GAPBOOK: the weekly purge 0x482450 (rollover 0x65FA00 step 9) first; a record the
    // purge deleted with its list (id <= the mark) never reaches the reader.
    if (cmd.telegram_purges() != msg_reader.purges_seen) {
        msg_reader.weekly_purge();
        msg_reader.purges_seen = cmd.telegram_purges();
    }
    const std::uint32_t purge_mark = cmd.telegram_purge_mark();
    for (const core::Telegram& t : cmd.take_telegrams()) {
        if (t.id <= purge_mark) continue;
        msg_reader.enqueue(t.type, t.message,
                           "From: " + t.from + "\nLocation: " + t.location +
                               "\nMessage: " + t.message,
                           t.cell_c, t.cell_r, false, t.id, t.pos_c, t.pos_r, t.sub_x,
                           t.sub_y);
    }
    // The records the feed's insert removed
    // (a far duplicate replaced, a 10-per-category eviction) leave
    // the reader too. Drained AFTER the adds: a record inserted
    // and retired within one frame (ids are unique per insert)
    // must not linger.
    for (const std::uint32_t gone : cmd.take_retired_telegrams())
        for (std::size_t i = 0; i < inbox.msgs.size(); ++i)
            if (inbox.msgs[i].feed_id == gone) {
                msg_reader.remove_at(i);
                break;
            }
}

}  // namespace goc::game
