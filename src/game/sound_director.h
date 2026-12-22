// The authentic sound-event playback adapter, moved out
// of app.cpp verbatim (the frame driver's sound feed and the book's
// refusal voice drive it).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "assets/sound_dat.h"
#include "core/sim/world.h"
#include "game/sound_events.h"
#include "platform/audio/audio.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

// ---- authentic sound-event playback adapter ---------------------------------
// game/sound_events.h hosts the SoundMgr port (the RE'd bark/refusal/entity
// tables, Log.dat pan curve, attenuation and the camera-gated speech queue);
// this adapter maps its playback commands onto the platform AudioSystem:
// lazy-decoded buffer caches (Sound.dat clips by INDEX, Samples\*.wav by
// path), the speech channel's real sample length, the looping engine/footstep
// voices, and the order-refused speech (PlayOrderRefusedSpeech 0x5BBEE0).
// Buffers decode lazily and cache; a missing file logs once and stays silent.
struct SoundDirector {
    platform::AudioSystem* audio = nullptr;
    const platform::Vfs* vfs = nullptr;
    const goc::assets::SoundDat* dat = nullptr;
    // DEFAULT_GENDER identity bit: the player-issued order
    // refusals speak in the leader's voice.
    bool leader_female = false;
    SoundEventService service;

    // Observe the world and play everything the service emits this frame.
    // Returns true when a combat one-shot fired (jukebox combat request).
    bool update(core::World& world, const SoundListener& lis, double dt) {
        book_voice_hold_ = std::max(0.0, book_voice_hold_ - dt);
        if (audio == nullptr) return false;
        // s4C: a paused street frame calls the stop-all 0x6ABA70 every frame: the playing
        // event voices (a bed's hum included) stop; streams (book voices, refusals, barks) and
        // the UI buffers are not SoundMgr nodes and play on.
        if (lis.paused) {
            audio->stop_oneshots(platform::AudioSystem::VoiceGroup::Event);
            keyed_.clear();
            drain_.clear();
        }
        // 0x733BB0's status test for the construction handles, the same
        // (def, instance) streams the board's one-shots drain on.
        if (probe_owner_ != this) {
            probe_owner_ = this;
            service.set_instance_probe([this](int sample, int inst) {
                const std::uint32_t dk = (static_cast<std::uint32_t>(sample) << 4) |
                                         static_cast<std::uint32_t>(inst & 15);
                const auto d = drain_.find(dk);
                return d != drain_.end() && audio != nullptr && audio->voice_playing(d->second);
            });
        }
        bool combat = false;
        for (const AudioEvent& ev : service.update(world, lis, dt)) {
            combat = combat || ev.combat;
            switch (ev.type) {
                case AudioEvent::Type::Clip: {
                    if (const platform::SoundBuffer* b = clip_buffer(ev.sample)) {
                        if (ev.voice_key != 0) {   // a board node's one-shot, stoppable by its key
                            // One stream per (def, instance), the DirectSound buffers.
                            // 0x6AA940 re-arms an instance with Play (0x733910), which does not
                            // rewind: a released one-shot still draining keeps its position.
                            const std::uint32_t dk =
                                (static_cast<std::uint32_t>(ev.sample) << 4) |
                                static_cast<std::uint32_t>(ev.inst & 15);
                            auto d = drain_.find(dk);
                            if (d != drain_.end() && audio->voice_playing(d->second)) {
                                keyed_[ev.voice_key] = d->second;
                            } else {
                                const int h = audio->play_panned_voice(*b, ev.left, ev.right);
                                if (h >= 0) {
                                    keyed_[ev.voice_key] = h;
                                    drain_[dk] = h;
                                }
                            }
                        } else {
                            audio->play_panned(*b, ev.left, ev.right);
                        }
                    }
                    break;
                }
                case AudioEvent::Type::StopVoice: {
                    auto it = keyed_.find(ev.voice_key);   // 0x4017AD -> 0x6AAA50
                    if (it != keyed_.end()) {
                        audio->stop_voice(it->second);
                        keyed_.erase(it);
                    }
                    break;
                }
                case AudioEvent::Type::Bark: {
                    const platform::SoundBuffer* b =
                        sample_buffer(bark_rel_path(ev.bark_id, ev.female));
                    if (b != nullptr) {
                        // The speech stream is flat (0x403995 flags 0)
                        // and its own voice, so stop-all leaves it playing; the
                        // pump holds it for the sample's real length (no pad;
                        // SoundMgr +0x2804 handle + 0x730F80 done).
                        audio->bark_start(*b);
                        service.on_bark_started(duration(*b));
                    }
                    break;
                }
                case AudioEvent::Type::BookVoice:
                    play_book_voice(ev.rel_path);
                    break;
                case AudioEvent::Type::Refusal: {
                    // The sim-side reasoned refusals (bomb -6,
                    // bribe/setup -7, intimidate -2...) route through the
                    // same 0x5BBEE0 path as the app's booking denies —
                    // the hold window models the +0x33EC idle gate. The
                    // event carries the executor's voice.
                    play_refusal(ev.reason, ev.female);
                    break;
                }
            }
        }
        // Reconcile the looping voices (engines/footsteps/sirens) with the
        // wants. An entity whose SAMPLE changed (drive->idle, pursuit siren
        // -> precinct siren) restarts its voice on the new clip.
        std::map<std::uint64_t, LoopHandle> next;
        for (const LoopWant& w : service.loops()) {
            const std::uint64_t lk = (static_cast<std::uint64_t>(w.entity) << 2) | (w.slot & 3u);
            auto it = loop_handles_.find(lk);
            if (it != loop_handles_.end() && it->second.sample == w.sample) {
                audio->loop_set(it->second.handle, w.left, w.right,
                                w.freq_ratio);
                next.emplace(lk, it->second);
                loop_handles_.erase(it);
            } else {
                if (it != loop_handles_.end()) {
                    audio->loop_stop(it->second.handle);
                    loop_handles_.erase(it);
                }
                if (const platform::SoundBuffer* b = clip_buffer(w.sample)) {
                    const int h = audio->loop_start(*b, w.left, w.right);
                    if (h >= 0) next.emplace(lk, LoopHandle{w.sample, h});
                }
            }
        }
        for (const auto& [ent, lh] : loop_handles_) audio->loop_stop(lh.handle);
        loop_handles_ = std::move(next);
        audio->loop_tick();
        return combat;
    }

    // SoundMgr stop-all 0x6ABA70 (the weekly rollover's step 2).
    void stop_all() {
        // The event group only: 0x6ABA70 touches neither the 0x7301E0 streams nor the UI buffers.
        service.stop_all();
        stop_loops();
        keyed_.clear();
        drain_.clear();
        if (audio != nullptr) audio->stop_oneshots(platform::AudioSystem::VoiceGroup::Event);
    }

    // A session build - silence everything and restart the
    // observer on the new world (SoundEventService::reset).
    void reset_session() {
        stop_all();
        if (audio != nullptr) audio->bark_stop();
        service.reset();
        book_voice_hold_ = 0.0;
    }

    // Drop every looping voice (scene change / return to menu).
    void stop_loops() {
        if (audio != nullptr)
            for (const auto& [ent, lh] : loop_handles_)
                audio->loop_stop(lh.handle);
        loop_handles_.clear();
    }

    // The management book's one voice handle (+0x33EC): the refusal 0x5BBEE0 and the death /
    // assault voices (0x680810 / 0x67C7B0 / 0x67CED0 / 0x682290 / 0x682BB0 / 0x682980) all test it
    // for -1 first, so a busy handle DROPS the new call (it is not queued). 0x7301E0 flags 0:
    // flat, centred, full level; a file that does not open (the Women* names on the stock
    // install) leaves the handle -1 and plays nothing. 0x5E4500 frees the handle at the first
    // screen update after the stream ends, so the hold is the clip's length with no pad.
    void play_book_voice(const std::string& rel) {
        if (audio == nullptr || book_voice_hold_ > 0.0) return;
        const platform::SoundBuffer* b = sample_buffer(rel);
        if (b == nullptr) return;
        audio->play(*b, 1.0f, platform::AudioSystem::VoiceGroup::Stream);
        book_voice_hold_ = duration(*b);
    }

    // Order-refused voice (0x5BBEE0): reason -12..-1 -> Samples wav, through the same handle.
    // Defaults to the leader's DEFAULT_GENDER voice (the refusal answers the player's own
    // order click).
    void play_refusal(int reason) { play_refusal(reason, leader_female); }
    void play_refusal(int reason, bool female) {
        const std::string rel = refusal_rel_path(reason, female);
        if (rel.empty()) return;
        play_book_voice(rel);
    }

private:
    static double duration(const platform::SoundBuffer& b) {
        const std::size_t frames =
            b.pcm.size() / 2 / static_cast<std::size_t>(std::max(1, b.channels));
        return static_cast<double>(frames) / std::max(1, b.freq);
    }

    const platform::SoundBuffer* sample_buffer(const std::string& rel) {
        if (rel.empty()) return nullptr;
        auto it = samples_.find(rel);
        if (it == samples_.end()) {
            platform::SoundBuffer b;
            if (vfs != nullptr) {
                if (auto p = vfs->resolve(rel))
                    b = platform::load_wav_sound(p->string());
            }
            if (!b.valid())
                std::fprintf(stderr, "[sound] missing sample %s\n", rel.c_str());
            it = samples_.emplace(rel, std::move(b)).first;
        }
        return it->second.valid() ? &it->second : nullptr;
    }

    const platform::SoundBuffer* clip_buffer(int idx) {
        auto it = clips_.find(idx);
        if (it == clips_.end()) {
            platform::SoundBuffer b;
            if (is_construction_sample(idx)) {
                // Construction beds: the synthetic id range routes
                // at the five Sound\*.raw files (static loader 0x733460 -
                // headerless mono s16 22050; the same load_raw_sound path
                // as Click/NotValid/IncommingMessage).
                const std::string rel =
                    construction_raw_rel(idx - kSampleConstructionBase);
                if (vfs != nullptr) {
                    if (auto p = vfs->resolve(rel))
                        b = platform::load_raw_sound(p->string());
                }
                if (!b.valid())
                    std::fprintf(stderr, "[sound] missing raw %s\n",
                                 rel.c_str());
            } else if (dat != nullptr &&
                       dat->valid_clip(static_cast<std::size_t>(idx))) {
                const goc::assets::SoundClip& c =
                    dat->clip(static_cast<std::size_t>(idx));
                b.freq = dat->sample_rate();
                b.channels = 1;
                b.pcm.resize(c.pcm.size() * 2);
                if (!c.pcm.empty())
                    std::memcpy(b.pcm.data(), c.pcm.data(), c.pcm.size() * 2);
            }
            it = clips_.emplace(idx, std::move(b)).first;
        }
        return it->second.valid() ? &it->second : nullptr;
    }

    double book_voice_hold_ = 0.0;
    const SoundDirector* probe_owner_ = nullptr;
    std::map<std::uint32_t, int> keyed_;   // voice_key -> AudioSystem voice handle
    struct LoopHandle {
        int sample = -1;   // Sound.dat def the voice is playing
        int handle = -1;   // AudioSystem loop-voice handle
    };
    std::map<std::uint64_t, LoopHandle> loop_handles_;   // (entity, slot) -> voice
    std::map<std::uint32_t, int> drain_;               // (def, instance) -> its last stream
    std::map<std::string, platform::SoundBuffer> samples_;
    std::map<int, platform::SoundBuffer> clips_;
};

}  // namespace goc::game
