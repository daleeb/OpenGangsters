#include "game/session_tick.h"

#include <chrono>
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
#include "game/news_seam.h"
#include "game/sim_commands.h"
#include "game/sound_director.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/msg_reader.h"
#include "game/ui/street_overlays.h"
#include "game/ui/ui_cues.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game {

using core::sanitize_save_stem;

// (the bodies moved verbatim from the frame driver; the locals
// alias the shell's objects under run()'s historical names.)
std::uint32_t SessionTick::step(double dt, double& perf_sim, bool fast_path) {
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
    // Frame driver: the one owner-side sim step. At speed 10
    // the World bursts ticks for Scheduler::kFastPathWindowSeconds of this
    // frame (retail's 400 ms busy window of 0x729DD0, mapped onto the
    // single-threaded frame: the sim takes the window, then the frame draws
    // and presents); the clock is read only on that path.
    if (fast_path) {
        core::FastPathClock clock;
        clock.now = [] {
            return std::chrono::duration<double>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        };
        clock.window_seconds = core::Scheduler::kFastPathWindowSeconds;
        sim_world.advance(dt, &clock);
    } else {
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
            }
        }
    }
}

// Autosave_WeeklySave 0x7041E0 (single player): the slot's listed file is unlinked,
// then "Week <counter + 1>.011" (even counter) / ".012" (odd) is written - the vault's slots
// 11 / 12. Skipped once the outcome has latched (the world+0xB0 saving-gate stand-in;
// city+0x2EC2 set = no autosave of any week, 0x7041E0 L36). Returns the writer's result, as the
// retail function does; the caller owns the failure surface (0x7044B0's error box).
bool SessionTick::write_weekly_autosave(const present::Camera& cam, float zoom) {
    const core::World& world = app_.world;
    if (world.outcome() != core::Outcome::None) return true;
    if (world.tutorial()) return true;   // 0x7041EF-@0x704206: `if (city[11970]) return 1;`
    std::error_code aec;
    std::filesystem::create_directories("saves", aec);
    core::SaveView asv{cam.x(), cam.y(), zoom, true};
    const int aslot = ui::book::autosave_slot(world.week());
    const std::string listed = ui::book::listed_slot_file(aslot);
    if (!listed.empty()) std::filesystem::remove(listed, aec);
    const std::string apath = ui::book::autosave_file(world.week());
    if (core::save_world_state(world, scene_name_, apath, &asv)) {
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
    for (const core::Telegram& t : cmd.take_telegrams())
        msg_reader.enqueue(t.type, t.message,
                      "From: " + t.from + "\nLocation: " +
                          t.location + "\nMessage: " +
                          t.message,
                      t.cell_c, t.cell_r, false, t.id);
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
