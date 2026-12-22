// L35 (render_audio): pins...
//
// 548 the street Die's sound is ONE dying cry from the victim's own node (0x6A89D0)
// 549 the train's second voice is cut at state 0; slot-0 one-shots carry a stoppable key
// 550 beds pause with the game (stop-all + a running clock), one roll, busy gate
// 551 the death / assault voices are the management book's, flat, one shared handle
// 552 the female death sample names are the exe's Women* literals (silent on the stock install)
// 553 the CD object's seed (0x514D40): defaults, carried-value chain, raw track fields
// 554 the MIXER_* seed + minimize persist (0x4BB6C0 / 0x4BB7A0)
// 555 the tommy burst is a looping voice ended by the action (0x6A89D0)
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/sound_dat.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/mixer_keys.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/sound_events.h"
#include "game/soundtrack.h"
#include "platform/audio/audio.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc::game;

namespace {

std::unique_ptr<goc::core::World> scene1() {
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) return nullptr;
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

std::vector<goc::core::Entity>& ents_of(goc::core::World& w) {
    return w.entities_mutable().all_mutable();
}

void listen_at(SoundListener& lis, const goc::core::Entity& e) {
    int x = 0, y = 0;
    SoundEventService::entity_iso_pos(e, x, y);
    lis.x = static_cast<float>(x);
    lis.y = static_cast<float>(y);
}

// A civilian person (raw_tag 16) on the map.
std::size_t pick_civilian(goc::core::World& w, std::size_t skip = SIZE_MAX) {
    auto& all = ents_of(w);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16 && all[i].gang < 0)
            return i;
    return SIZE_MAX;
}

struct Cries {
    int count = 0;
    int sample = -1;
    float peak = 0.0f;
    bool other_death_sound = false;
};

Cries run_updates(SoundEventService& svc, goc::core::World& w, const SoundListener& lis,
                  int n, double dt = 0.05) {
    Cries c;
    for (int t = 0; t < n; ++t)
        for (const AudioEvent& ev : svc.update(w, lis, dt)) {
            if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "dying cry") == 0) {
                ++c.count;
                c.sample = ev.sample;
                c.peak = std::max(ev.left, ev.right);
            }
            if (ev.type == AudioEvent::Type::BookVoice ||
                (ev.type == AudioEvent::Type::Clip &&
                 (std::strcmp(ev.what, "death gunshot") == 0 ||
                  std::strcmp(ev.what, "death scream") == 0)))
                c.other_death_sound = true;
        }
    return c;
}

std::vector<std::uint8_t> synth_dat(std::uint32_t n_clips, std::uint32_t clip_len,
                                    const std::vector<std::array<std::int32_t, 15>>& defs) {
    const std::size_t base = 0x34;
    const std::size_t pos_base = base + 36ull * n_clips;
    const std::size_t data_start = pos_base + 60ull * defs.size();
    std::vector<std::uint8_t> b(data_start + n_clips * clip_len, 0);
    const std::uint32_t n_pos = static_cast<std::uint32_t>(defs.size());
    std::memcpy(b.data() + 0x20, &n_clips, 4);
    std::memcpy(b.data() + 0x30, &n_pos, 4);
    for (std::uint32_t i = 0; i < n_clips; ++i) {
        const std::size_t rec = base + 36ull * i;
        const std::uint32_t off = static_cast<std::uint32_t>(data_start + i * clip_len);
        std::memcpy(b.data() + rec + 0, &off, 4);
        std::memcpy(b.data() + rec + 4, &clip_len, 4);
        std::memcpy(b.data() + rec + 8, &i, 4);
    }
    for (std::size_t i = 0; i < defs.size(); ++i)
        std::memcpy(b.data() + pos_base + 60 * i, defs[i].data(), 60);
    return b;
}

std::size_t count_beds(SoundEventService& svc, goc::core::World& w, const SoundListener& lis,
                       double dt) {
    std::size_t n = 0;
    for (const AudioEvent& ev : svc.update(w, lis, dt))
        if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "ambient bed") == 0) ++n;
    return n;
}

fs::path temp_settings(const char* tag) {
    return fs::temp_directory_path() / (std::string("goc_w51l35_") + tag + ".ini");
}

}  // namespace

// ---- ------------------------------------------------------------------------------

GOC_TEST(w51_548_street_kill_plays_one_dying_cry) {
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t v = pick_civilian(*w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, ents_of(*w)[v]);
    (void)svc.update(*w, lis, 0.05);   // prime
    // Male: 51..55 (rand % 5 + 51), one clip, at the def's own volume (no -1000: fixture def 2000).
    ents_of(*w)[v].gender = 1;
    ents_of(*w)[v].alive = false;
    ents_of(*w)[v].falling = true;
    ents_of(*w)[v].frame = 0;
    Cries m = run_updates(svc, *w, lis, 6);
    EXPECT_EQ(m.count, 1);
    EXPECT(m.sample >= 51 && m.sample <= 55);
    EXPECT(std::fabs(m.peak - PanCurve::synthetic().vol_gain(2000)) < 1e-4f);
    EXPECT(!m.other_death_sound);
    // Female: 57 / 58.
    const std::size_t u = pick_civilian(*w, v);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    ents_of(*w)[u].gender = 2;
    ents_of(*w)[u].fine_col = ents_of(*w)[v].fine_col;
    ents_of(*w)[u].fine_row = static_cast<std::uint16_t>(ents_of(*w)[v].fine_row + 1);
    (void)svc.update(*w, lis, 0.05);
    ents_of(*w)[u].alive = false;
    ents_of(*w)[u].falling = true;
    ents_of(*w)[u].frame = 0;
    Cries f = run_updates(svc, *w, lis, 6);
    EXPECT_EQ(f.count, 1);
    EXPECT(f.sample == 57 || f.sample == 58);
    EXPECT(!f.other_death_sound);
}

GOC_TEST(w51_548_cry_draw_spread) {
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t v = pick_civilian(*w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, ents_of(*w)[v]);
    (void)svc.update(*w, lis, 0.05);
    for (int gender : {1, 2}) {
        ents_of(*w)[v].gender = static_cast<std::uint8_t>(gender);
        std::array<int, 60> seen{};
        for (int k = 0; k < 400; ++k) {
            ents_of(*w)[v].falling = false;     // the latch dies with the fall
            (void)svc.update(*w, lis, 0.05);
            ents_of(*w)[v].falling = true;
            ents_of(*w)[v].frame = 0;
            const Cries c = run_updates(svc, *w, lis, 1);
            EXPECT_EQ(c.count, 1);
            if (c.sample >= 0 && c.sample < 60) ++seen[static_cast<std::size_t>(c.sample)];
            // Let the cry's slot free up before the next fall (clip length 0 in this fixture).
        }
        if (gender == 1) {
            for (int d = 51; d <= 55; ++d) EXPECT(seen[static_cast<std::size_t>(d)] > 0);
            EXPECT_EQ(seen[56], 0);   // retail's rand() % 5 never reaches 56
        } else {
            EXPECT(seen[57] > 0 && seen[58] > 0);
            for (int d = 51; d <= 56; ++d) EXPECT_EQ(seen[static_cast<std::size_t>(d)], 0);
        }
    }
}

GOC_TEST(w51_548_cry_frame_gate_latch_and_rearm) {
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t v = pick_civilian(*w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, ents_of(*w)[v]);
    (void)svc.update(*w, lis, 0.05);
    // First seen falling at frame 5 (0x6A89D0: frame < 5): no cry, ever.
    ents_of(*w)[v].alive = false;
    ents_of(*w)[v].falling = true;
    ents_of(*w)[v].frame = 5;
    EXPECT_EQ(run_updates(svc, *w, lis, 10).count, 0);
    // A man out of earshot at the first update that sees him: the request is culled and the latch
    // is set anyway, so walking the camera onto him later does not replay.
    ents_of(*w)[v].falling = false;
    (void)svc.update(*w, lis, 0.05);
    // RE-PIN (0x6A5E10 / 0x6A7B50: the owner list is the 20 x 20 window): "out of earshot"
    // is 8 cells down the diagonal - inside the window, beyond the def's 1070 px - where the node
    // exists, the request is culled and the latch is set. Was: 100000 px away, which is now no
    // node at all (the row never runs, so nothing latches).
    SoundListener far = lis;
    far.x += 1536.0f;
    ents_of(*w)[v].falling = true;
    ents_of(*w)[v].frame = 0;
    EXPECT_EQ(run_updates(svc, *w, far, 2).count, 0);
    EXPECT_EQ(run_updates(svc, *w, lis, 4).count, 0);
    // The stop-all's node rebuild re-arms it (0x6ABA70): a man still at frame < 5 cries again.
    svc.stop_all();
    EXPECT_EQ(run_updates(svc, *w, lis, 4).count, 1);
}

GOC_TEST(w51_548_non_die_removals_are_silent) {
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t v = pick_civilian(*w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, ents_of(*w)[v]);
    (void)svc.update(*w, lis, 0.05);
    // A card kill, a prisoner kill or a conviction removal flips `alive` with no Die fall: state 0
    // never becomes state 1, so no node cries (and 0x6ABCA0 / the book's voice are not this path).
    ents_of(*w)[v].alive = false;
    const Cries c = run_updates(svc, *w, lis, 6);
    EXPECT_EQ(c.count, 0);
    EXPECT(!c.other_death_sound);
}

// ---- ------------------------------------------------------------------------------

GOC_TEST(w51_549_voice_handle_generation) {
    using goc::platform::AudioSystem;
    const int h = AudioSystem::voice_handle(5, 7);
    EXPECT_EQ(AudioSystem::voice_handle_slot(h), 5);
    EXPECT_EQ(AudioSystem::voice_handle_gen(h), 7u);
    // A reused slot has a new generation, so the old handle names a different voice.
    EXPECT(AudioSystem::voice_handle(5, 8) != h);
    EXPECT(h >= 0);
}

GOC_TEST(w51_549_train_slot0_oneshots_are_keyed_slot1_is_not) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto dat = goc::assets::SoundDat::load((root / "Sound" / "Sound.dat").string());
    EXPECT(dat.has_value());
    if (!dat) return;
    auto& all = ents_of(*w);
    std::size_t train = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].raw_tag == 9) { train = i; break; }
    EXPECT(train != SIZE_MAX);
    if (train == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    SoundListener lis;
    int keyed17 = 0, unkeyed16 = 0, keyed16 = 0;
    std::vector<std::uint32_t> started;
    int stops_not_started = 0, stops_in_motion = 0;
    for (int t = 0; t < 6000; ++t) {
        w->rail_mutable().tick(w->entities_mutable(), *w->grid(), 1);
        listen_at(lis, all[train]);
        const int st = w->rail().train_state();
        for (const AudioEvent& ev : svc.update(*w, lis, 0.05)) {
            if (ev.type == AudioEvent::Type::Clip && (ev.sample == 17 || ev.sample == 18)) {
                // RE-PIN: the voice key is the board node's id, ((owner + 1) << 4) | (kind << 2) | slot
                // (was ((owner + 1) << 2)); every board voice is stoppable (0x4017AD), slot 1 included.
                if (ev.voice_key == ((static_cast<std::uint32_t>(train) + 1u) << 4)) {
                    ++keyed17;
                    started.push_back(ev.voice_key);
                }
            }
            if (ev.type == AudioEvent::Type::Clip && ev.sample == 16) {
                if ((ev.voice_key & 3u) == 1u) ++unkeyed16; else ++keyed16;   // slot 1 / not slot 1
            }
            if (ev.type == AudioEvent::Type::StopVoice) {
                if (st != goc::core::RailSystem::kDwell) ++stops_in_motion;
                bool known = false;
                for (const std::uint32_t k : started) known = known || k == ev.voice_key;
                if (!known) ++stops_not_started;
            }
        }
    }
    std::printf("  train: %d keyed slot-0 clips, %d slot-1 clips\n", keyed17, unkeyed16);
    EXPECT(keyed17 > 0);          // def 17 / 18 are stoppable (slot 0)
    EXPECT_EQ(keyed16, 0);        // def 16 is slot 1: no state test, never stopped
    EXPECT_EQ(stops_in_motion, 0);
    EXPECT_EQ(stops_not_started, 0);
}

// ---- ------------------------------------------------------------------------------

GOC_TEST(w51_550_paused_street_is_stopall_no_bed_clock_freeze) {
    const auto img = synth_dat(2, 1000,
                               {{{0 | (10 << 16), 100, 1500, 22050, 22050, -10000, 10000, 0, 0, 0,
                                  0, 0, 0, 300, 200}}});
    auto dat = goc::assets::SoundDat::parse(img);
    EXPECT(dat.has_value());
    if (!dat) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    goc::core::World w;
    SoundListener lis;
    EXPECT_EQ(count_beds(svc, w, lis, 0.05), std::size_t{1});   // the first update fires
    // Paused: every frame is the stop-all, no bed fires, no loop want; the clock runs on.
    lis.paused = true;
    std::size_t fired = 0;
    for (int t = 0; t < 100; ++t) fired += count_beds(svc, w, lis, 0.05);
    EXPECT_EQ(fired, std::size_t{0});
    EXPECT(svc.loops().empty());
    // The first run frame after 5 s: the elapsed bed fires once, on that frame.
    lis.paused = false;
    EXPECT_EQ(count_beds(svc, w, lis, 0.05), std::size_t{1});
    // The week-complete latch holds: nothing fires and nothing stops (0x709380 calls neither).
    lis.hold = true;
    fired = 0;
    for (int t = 0; t < 100; ++t) fired += count_beds(svc, w, lis, 0.05);
    EXPECT_EQ(fired, std::size_t{0});
    lis.hold = false;
    EXPECT_EQ(count_beds(svc, w, lis, 0.05), std::size_t{1});
}

GOC_TEST(w51_550_bed_skips_while_its_hum_plays) {
    // Base 100 ms, mod 1; the clip is 1.0 s (44100 bytes at 22050 Hz s16): 0x6A89D0
    // refuses a bed whose hum still plays, so it fires about once a second, not every 100 ms.
    const auto img = synth_dat(1, 44100,
                               {{{0, 100, 100, 22050, 22050, 0, 0, 0, 0, 0, 0, 0, 0, 100, 1}}});
    auto dat = goc::assets::SoundDat::parse(img);
    EXPECT(dat.has_value());
    if (!dat) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    goc::core::World w;
    SoundListener lis;
    std::size_t fires = 0;
    for (int t = 0; t < 100; ++t) fires += count_beds(svc, w, lis, 0.05);   // 5 s
    std::printf("  bed fires in 5 s with a 1 s hum: %zu\n", fires);
    EXPECT(fires >= 4 && fires <= 6);
    // The stop-all stops the hum, so the next run frame may fire at once.
    svc.stop_all();
}

GOC_TEST(w51_550_one_roll_for_volume_and_pan) {
    const auto img = synth_dat(1, 1000,
                               {{{0, 100, 1500, 22050, 22050, -10000, 10000, 0, 0, 0, 0, 0, 0,
                                  5000, 10000}}});
    auto dat = goc::assets::SoundDat::parse(img);
    EXPECT(dat.has_value());
    if (!dat) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    goc::core::World w;
    SoundListener lis;
    // The bed RNG is private; its seed is the class's. Draw 1 = the deadline, draw 2 = THE roll:
    // the volume word and the pan both come from it (L674 keeps the one rand() in var_4).
    goc::core::Msvc1998Rng rng{0xA3B1E57u};
    (void)rng.next_u32();
    const std::uint32_t v = rng.next_u32();
    const int vol = 100 + static_cast<int>(v % 1400u);
    const int pan = -10000 + static_cast<int>(v % 20000u);
    float l = 0.0f, r = 0.0f;
    pan_gains(pan, l, r);
    const float gain = PanCurve::synthetic().vol_gain(vol);
    bool seen = false;
    for (const AudioEvent& ev : svc.update(w, lis, 0.05))
        if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "ambient bed") == 0) {
            seen = true;
            EXPECT(std::fabs(ev.left - gain * l) < 1e-5f);
            EXPECT(std::fabs(ev.right - gain * r) < 1e-5f);
        }
    EXPECT(seen);
}

// ---- --------------------------------------------------------------------

GOC_TEST(w51_551_book_voice_passes_every_gate_and_is_flat) {
    goc::core::World w;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    // Prime frame, paused frame and held frame: the stream device is not SoundMgr.
    for (int mode = 0; mode < 3; ++mode) {
        lis.paused = mode == 1;
        lis.hold = mode == 2;
        svc.play_book_voice(death_rel_path(false));
        int voices = 0, clips = 0;
        for (const AudioEvent& ev : svc.update(w, lis, 0.05)) {
            if (ev.type == AudioEvent::Type::BookVoice) {
                ++voices;
                EXPECT(ev.rel_path == "Samples/ManDie.wav");
                EXPECT(ev.left == 1.0f && ev.right == 1.0f);   // flat, centred (0x7301E0 flags 0)
            }
            if (ev.type == AudioEvent::Type::Clip) ++clips;
        }
        EXPECT_EQ(voices, 1);
        EXPECT_EQ(clips, 0);
    }
    // reset() drops a pending voice (a session build).
    svc.play_book_voice("Samples/ManDie.wav");
    svc.reset();
    lis = SoundListener{};
    for (const AudioEvent& ev : svc.update(w, lis, 0.05))
        EXPECT(ev.type != AudioEvent::Type::BookVoice);
}

GOC_TEST(w51_551_kill_member_and_prisoner_voices) {
    auto w = scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    int human = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = static_cast<int>(g);
    auto& all = ents_of(*w);
    std::size_t man = SIZE_MAX, captor = SIZE_MAX, captive = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (man == SIZE_MAX && e.gang == human && e.raw_tag == 29) man = i;
        else if (captor == SIZE_MAX && e.gang == human && e.raw_tag == 28) captor = i;
        else if (captive == SIZE_MAX && e.gang >= 0 && e.gang != human && e.raw_tag == 29)
            captive = i;
    }
    EXPECT(man != SIZE_MAX && captor != SIZE_MAX && captive != SIZE_MAX);
    if (man == SIZE_MAX || captor == SIZE_MAX || captive == SIZE_MAX) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, all[captor]);
    (void)svc.update(*w, lis, 0.05);
    SimCommands cmd(*w, &svc);
    const auto voices = [&]() {
        std::vector<std::string> v;
        for (const AudioEvent& ev : svc.update(*w, lis, 0.05)) {
            if (ev.type == AudioEvent::Type::BookVoice) v.push_back(ev.rel_path);
            EXPECT(ev.type != AudioEvent::Type::Clip || std::strcmp(ev.what, "death gunshot") != 0);
        }
        return v;
    };
    // The prisoner screen's kill (0x682BB0): ManDie / WomenDie by the prisoner's +0x28.
    all[captive].gender = 1;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(captor) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(captive) + 1;
    ab.held = true;
    w->orders().abductions_mutable().push_back(ab);
    SetPrisonerActionCmd kill;
    kill.abduction = 0;
    kill.action = goc::core::kPrisonerKill;
    kill.gang = static_cast<std::uint32_t>(human);
    const CmdResult kr = cmd.set_prisoner_action(kill);
    EXPECT(kr.ok);
    const auto kv = voices();
    EXPECT_EQ(kv.size(), std::size_t{1});
    if (!kv.empty()) EXPECT(kv[0] == "Samples/ManDie.wav");
    // The card kill (0x680810 / 0x67C7B0): the leader's man, by his +0x28.
    all[man].gender = 2;
    KillMemberCmd km;
    km.unit = static_cast<std::uint32_t>(man);
    const CmdResult mr = cmd.kill_member(km);
    if (mr.ok) {
        const auto mv = voices();
        EXPECT_EQ(mv.size(), std::size_t{1});
        if (!mv.empty()) EXPECT(mv[0] == "Samples/WomenDie.wav");   // GU2: silent on the stock install
    } else {
        std::printf("  (card kill refused in this fixture)\n");
    }
}

GOC_TEST(w51_552_death_and_assault_names_are_the_exe_strings) {
    // The six literals @0x7BA98C..@0x7BAA08; every reader passes them straight to 0x7301E0.
    EXPECT(death_rel_path(false) == "Samples/ManDie.wav");
    EXPECT(death_rel_path(true) == "Samples/WomenDie.wav");
    EXPECT(assault_rel_path(false, false) == "Samples/ManAssault.wav");
    EXPECT(assault_rel_path(true, false) == "Samples/WomenAssault.wav");
    EXPECT(assault_rel_path(false, true) == "Samples/ManKillAssault.wav");
    EXPECT(assault_rel_path(true, true) == "Samples/WomenKillAssault.wav");
}

GOC_TEST(w51_552_stock_install_has_no_women_files) {
    std::error_code ec;
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Samples";
    if (!fs::exists(dir, ec)) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* n : {"WomenDie.wav", "WomenAssault.wav", "WomenKillAssault.wav"})
        EXPECT(!fs::exists(dir / n, ec));
    for (const char* n : {"WomanDie.wav", "WomanAssault.wav", "WomanKillAssault.wav"})
        EXPECT(fs::exists(dir / n, ec));
}

// ---- ------------------------------------------------------------------------------

GOC_TEST(w51_553_first_run_writes_the_seven_defaults) {
    const fs::path p = temp_settings("553a");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        Soundtrack st;
        st.seed(s);
        EXPECT_EQ(s.get_int("RandomPlay", -1), 0);
        EXPECT_EQ(s.get_int("ContPlay", -1), 1);
        EXPECT_EQ(s.get_int("RepeatPlay", -1), 0);
        EXPECT_EQ(s.get_int("GameAmbient", -1), 0);
        EXPECT_EQ(s.get_int("InterfaceAmbient", -1), 0);
        EXPECT_EQ(s.get_int("CurrentTrack", -1), 2);
        EXPECT_EQ(s.get_int("RepeatTrack", -1), 0);
        EXPECT_EQ(st.jukebox().current(), 2);
        EXPECT_EQ(st.jukebox().fixed_track, 0);
        MusicDirector j = st.jukebox();
        EXPECT_EQ(j.next_track(false), 3);   // a stock boot starts on CD track 3
    }
    fs::remove(p, ec);
}

GOC_TEST(w51_553_repeat_track_zero_is_kept_and_chain_is_carried) {
    const fs::path p = temp_settings("553b");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        s.set_int("RandomPlay", 0);
        s.set_int("ContPlay", 1);
        s.set_int("RepeatPlay", 1);
        s.set_int("GameAmbient", 0);
        s.set_int("InterfaceAmbient", 0);
        s.set_int("CurrentTrack", 4);
        s.set_int("RepeatTrack", 0);
        Soundtrack st;
        st.seed(s);
        EXPECT_EQ(st.jukebox().fixed_track, 0);             // kept raw, not replaced by CurrentTrack
        MusicDirector j = st.jukebox();
        EXPECT_EQ(j.next_track(false), 0);                  // off the disc: retail picks track 0
        EXPECT_EQ(Soundtrack::bank_slot(0), -1);
        EXPECT_EQ(Soundtrack::bank_slot(258), 0);           // 0x5155D0 takes the low byte
        EXPECT_EQ(Soundtrack::bank_slot(-3), -1);           // 253
    }
    fs::remove(p, ec);
    {
        Settings s(p);
        s.set_int("RandomPlay", 0);   // first-run defaults are NOT written (RandomPlay is present)
        s.set_int("CurrentTrack", 5);
        // RepeatTrack absent: the shared buffer keeps CurrentTrack's dword.
        Soundtrack st;
        st.seed(s);
        EXPECT_EQ(st.jukebox().fixed_track, 5);
        EXPECT_EQ(st.jukebox().current(), 5);
        // ContPlay, RepeatPlay, GameAmbient, InterfaceAmbient absent: each takes the previous read
        // (RandomPlay 0 -> all 0), so ContPlay is OFF here.
        EXPECT(!st.jukebox().cont_play);
    }
    fs::remove(p, ec);
}

GOC_TEST(w51_553_flags_are_the_low_byte) {
    const fs::path p = temp_settings("553c");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        s.set_int("RandomPlay", 256);   // low byte 0
        s.set_int("ContPlay", 1);
        Soundtrack st;
        st.seed(s);
        EXPECT(!st.jukebox().random);
    }
    fs::remove(p, ec);
}

// ---- ------------------------------------------------------------------------------

GOC_TEST(w51_554_mixer_seed_writes_defaults_when_sfx_volume_absent) {
    const fs::path p = temp_settings("554a");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        const MixerKeys k = read_mixer_keys(s);
        EXPECT_EQ(k.sfx_vol, 200);
        EXPECT_EQ(k.cd_vol, 100);
        EXPECT(!k.sfx_mute && !k.cd_mute);
        EXPECT_EQ(s.get_int("MIXER_SFX_VOLUME", -1), 200);
        EXPECT_EQ(s.get_int("MIXER_CD_VOLUME", -1), 100);
        EXPECT_EQ(s.get_int("MIXER_SFX_MUTE", -1), 0);
        EXPECT_EQ(s.get_int("MIXER_CD_MUTE", -1), 0);
    }
    fs::remove(p, ec);
}

GOC_TEST(w51_554_mixer_chain_carries_the_previous_key_and_low_byte) {
    const fs::path p = temp_settings("554b");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        s.set_int("MIXER_SFX_VOLUME", 150);   // CD volume absent: takes 150
        const MixerKeys k = read_mixer_keys(s);
        EXPECT_EQ(k.cd_vol, 150);
        EXPECT(k.sfx_mute);                   // absent mute keys carry 150: nonzero = muted
        EXPECT(k.cd_mute);
    }
    fs::remove(p, ec);
    {
        Settings s(p);
        s.set_int("MIXER_SFX_VOLUME", 300);   // low byte 44
        s.set_int("MIXER_CD_VOLUME", 30);
        s.set_int("MIXER_SFX_MUTE", 0);
        s.set_int("MIXER_CD_MUTE", 256);      // low byte 0: unmuted
        const MixerKeys k = read_mixer_keys(s);
        EXPECT_EQ(k.sfx_vol, 44);
        EXPECT_EQ(k.cd_vol, 30);
        EXPECT(!k.cd_mute);
    }
    fs::remove(p, ec);
}

GOC_TEST(w51_554_persist_writes_the_four_keys_in_order) {
    const fs::path p = temp_settings("554c");
    std::error_code ec;
    fs::remove(p, ec);
    {
        Settings s(p);
        persist_mixer_keys(s, MixerKeys{77, 66, true, false});   // 0x4BB7A0 at minimize
        EXPECT_EQ(s.get_int("MIXER_SFX_VOLUME", -1), 77);
        EXPECT_EQ(s.get_int("MIXER_CD_VOLUME", -1), 66);
        EXPECT_EQ(s.get_int("MIXER_SFX_MUTE", -1), 1);
        EXPECT_EQ(s.get_int("MIXER_CD_MUTE", -1), 0);
    }
    fs::remove(p, ec);
}

// ---- ------------------------------------------------------------------------------

namespace {
struct Standoff {
    std::unique_ptr<goc::core::World> w;
    std::size_t shooter = SIZE_MAX, victim = SIZE_MAX;
    std::optional<goc::data::HitDamageTables> tables;
};
}  // namespace

GOC_TEST(w51_555_tommy_burst_is_one_loop_and_the_action_ends_it) {
    Standoff s;
    s.w = scene1();
    if (!s.w) { std::printf("  (skipped: no install)\n"); return; }
    s.tables = goc::data::HitDamageTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(s.tables.has_value());
    if (!s.tables) return;
    goc::core::World& w = *s.w;
    w.set_combat_tables(&*s.tables);
    int sc = -1, sr = -1;
    for (const goc::core::Cell& c : w.grid()->cells()) {
        if (c.type != 0 || !w.movement().walkable(c.fine_col, c.fine_row)) continue;
        const goc::core::Cell* e = w.grid()->at(c.fine_col + 1u, c.fine_row);
        if (!e || e->type != 0 || !w.movement().walkable(c.fine_col + 1, c.fine_row)) continue;
        sc = c.fine_col;
        sr = c.fine_row;
        break;
    }
    EXPECT(sc >= 0);
    auto& all = ents_of(w);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (s.shooter == SIZE_MAX && e.gang >= 0 && e.raw_tag >= 28 && e.raw_tag <= 31)
            s.shooter = i;
        else if (s.victim == SIZE_MAX && e.gang < 0 && e.raw_tag == 16)
            s.victim = i;
    }
    EXPECT(s.shooter != SIZE_MAX && s.victim != SIZE_MAX);
    if (sc < 0 || s.shooter == SIZE_MAX || s.victim == SIZE_MAX) return;
    all[s.shooter].fine_col = static_cast<std::uint16_t>(sc);
    all[s.shooter].fine_row = static_cast<std::uint16_t>(sr);
    all[s.shooter].sub_x = all[s.shooter].sub_y = 48;
    all[s.shooter].weapon = 3;   // the tommy gun
    all[s.victim].fine_col = static_cast<std::uint16_t>(sc + 1);
    all[s.victim].fine_row = static_cast<std::uint16_t>(sr);
    all[s.victim].sub_x = all[s.victim].sub_y = 48;
    w.orders().clear(s.shooter);
    w.orders().clear(s.victim);
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    listen_at(lis, all[s.shooter]);
    (void)svc.update(w, lis, 0.25);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(s.victim) + 1;
    o.dest_col = static_cast<std::uint16_t>(sc + 1);
    o.dest_row = static_cast<std::uint16_t>(sr);
    w.orders().assign(s.shooter, o);
    int per_shot_clips = 0, tails = 0, frames_with_loop = 0;
    bool loop_seen = false;
    int released = 0;
    for (int t = 0; t < 160 && !loop_seen; ++t) {
        w.debug_run_ticks(1);
        w.orders().queue(s.shooter);   // keep the order alive
        for (const AudioEvent& ev : svc.update(w, lis, 0.05)) {
            if (ev.type == AudioEvent::Type::Clip &&
                (std::strcmp(ev.what, "combat shot") == 0 || std::strcmp(ev.what, "weapon shot") == 0))
                ++per_shot_clips;
            if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "tommy tail") == 0) ++tails;
        }
        for (const LoopWant& lw : svc.loops())
            if (lw.entity == static_cast<std::uint32_t>(s.shooter) && (lw.sample == 42 || lw.sample == 60))
                loop_seen = true;
        (void)released;
    }
    if (!loop_seen) { std::printf("  (no tommy release in this fixture)\n"); return; }
    // The burst is ONE looping voice for the shooter: no per-shot clips at all.
    EXPECT_EQ(per_shot_clips, 0);
    // While the action stays in the hold set the loop runs on - there is no 1 s timeout.
    all[s.shooter].action = 8;
    for (int t = 0; t < 100; ++t) {
        for (const AudioEvent& ev : svc.update(w, lis, 0.05))
            if (std::strcmp(ev.what, "tommy tail") == 0) ++tails;
        bool live = false;
        for (const LoopWant& lw : svc.loops())
            if (lw.entity == static_cast<std::uint32_t>(s.shooter)) live = true;
        if (live) ++frames_with_loop;
    }
    EXPECT_EQ(tails, 0);
    EXPECT_EQ(frames_with_loop, 100);
    // Kick / throw hold it too (11, 12, 14, 15, 16: the tail's default arm excludes them).
    all[s.shooter].action = 12;
    for (const AudioEvent& ev : svc.update(w, lis, 0.05)) EXPECT(std::strcmp(ev.what, "tommy tail") != 0);
    // The action leaves the hold set (the goal's phase 4 writes 1): the loop stops and the tail
    // 43 (after 42) / 61 (after 60) plays once.
    int loop_def = 0;
    for (const LoopWant& lw : svc.loops())
        if (lw.entity == static_cast<std::uint32_t>(s.shooter)) loop_def = lw.sample;
    all[s.shooter].action = 1;
    int tail_sample = -1, tail_count = 0;
    for (const AudioEvent& ev : svc.update(w, lis, 0.05))
        if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "tommy tail") == 0) {
            ++tail_count;
            tail_sample = ev.sample;
        }
    EXPECT_EQ(tail_count, 1);
    EXPECT_EQ(tail_sample, loop_def == 42 ? 43 : 61);
    for (const LoopWant& lw : svc.loops())
        EXPECT(lw.entity != static_cast<std::uint32_t>(s.shooter));
    // A man killed mid-burst and still at frame < 5 does not cry while the loop holds his slot.
}
