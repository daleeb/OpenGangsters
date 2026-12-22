// Authentic audio event tests: the Speech_BarkNameTable (0x6AC060) id 2..75
// vocabulary resolving to shipped wavs, the order->bark call-site table, the
// refusal map (0x5BBEE0), the combat/entity Sound.dat def indices against the
// real archive's bounds and def fields, and the Log.dat pan curve +
// linear attenuation + doppler math (0x6AABD0/0x6A99B0).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "assets/sound_dat.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/sound_events.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc::game;

namespace {
// Case-insensitive filename set of a directory (the shipped Samples use
// mixed case: "books.wav", "OKkidnap.wav", "NotenoughGuns.wav"...).
std::set<std::string> dir_names_lower(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        for (char& ch : n)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        out.insert(n);
    }
    return out;
}
std::string lower(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
}  // namespace

GOC_TEST(audio_bark_name_table_complete) {
    // Every id in 2..75 resolves; out-of-range ids are null (ids 0/1 unused).
    for (int id = kBarkFirst; id <= kBarkLast; ++id) {
        const char* n = bark_name(id);
        EXPECT(n != nullptr);
        if (n) EXPECT(n[0] != '\0');
    }
    EXPECT(bark_name(0) == nullptr);
    EXPECT(bark_name(1) == nullptr);
    EXPECT(bark_name(76) == nullptr);
    EXPECT(bark_name(-1) == nullptr);
    EXPECT(bark_name(255) == nullptr);
    // Spot checks straight from the 0x6AC060 jump table.
    EXPECT(std::strcmp(bark_name(2), "Enemyspotted1") == 0);
    EXPECT(std::strcmp(bark_name(8), "Uh-Huh!") == 0);
    EXPECT(std::strcmp(bark_name(9), "Ah-Ah!") == 0);
    EXPECT(std::strcmp(bark_name(10), "Freeze") == 0);
    EXPECT(std::strcmp(bark_name(16), "HereForTheMoney1") == 0);
    EXPECT(std::strcmp(bark_name(25), "Extort1") == 0);
    EXPECT(std::strcmp(bark_name(41), "Kill1") == 0);
    EXPECT(std::strcmp(bark_name(48), "GotMe") == 0);
    EXPECT(std::strcmp(bark_name(62), "OkKidnap") == 0);
    EXPECT(std::strcmp(bark_name(69), "NoKidnap") == 0);
    EXPECT(std::strcmp(bark_name(74), "Targetdead1") == 0);
    EXPECT(std::strcmp(bark_name(75), "Targetdead2") == 0);
    // Path builder.
    EXPECT(bark_rel_path(10, false) == "Samples/Male/Freeze.wav");
    EXPECT(bark_rel_path(25, true) == "Samples/Female/Extort1.wav");
    EXPECT(bark_rel_path(1, false).empty());
}

GOC_TEST(audio_refusal_table) {
    // PlayOrderRefusedSpeech 0x5BBEE0: -12..-1 with -9/-4 unhandled.
    EXPECT(std::strcmp(refusal_name(-12), "NotEnoughGuns") == 0);
    EXPECT(std::strcmp(refusal_name(-11), "CrimesPending") == 0);
    EXPECT(std::strcmp(refusal_name(-10), "OnlyThisMuch") == 0);
    EXPECT(std::strcmp(refusal_name(-8), "NotEnoughLand") == 0);
    EXPECT(std::strcmp(refusal_name(-7), "NotEnoughMoney") == 0);
    EXPECT(std::strcmp(refusal_name(-6), "NotEnoughBombs") == 0);
    EXPECT(std::strcmp(refusal_name(-5), "NotEnoughCars") == 0);
    EXPECT(std::strcmp(refusal_name(-3), "NotEnoughCars") == 0);
    EXPECT(std::strcmp(refusal_name(-2), "NotEnoughPeople") == 0);
    EXPECT(std::strcmp(refusal_name(-1), "NotEnoughTime") == 0);
    EXPECT(refusal_name(-9) == nullptr);
    EXPECT(refusal_name(-4) == nullptr);
    EXPECT(refusal_name(0) == nullptr);
    EXPECT(refusal_name(1) == nullptr);
    EXPECT(refusal_rel_path(-9, false).empty());
    EXPECT(refusal_rel_path(-7, true) == "Samples/Female/NotEnoughMoney.wav");
    // Death voices. GU2 re-pin (the user's ruling 2026-12-03): the exe's literals @0x7BA98C / @0x7BA9A0
    // ("Samples\WomenDie.wav"); the install ships WomanDie.wav, so the female voice stays silent as in retail.
    EXPECT(death_rel_path(false) == "Samples/ManDie.wav");
    EXPECT(death_rel_path(true) == "Samples/WomenDie.wav");
    EXPECT(assault_rel_path(true, false) == "Samples/WomenAssault.wav");
    EXPECT(assault_rel_path(true, true) == "Samples/WomenKillAssault.wav");
}

GOC_TEST(audio_order_bark_table_resolves) {
    // Every order kind's picks land inside the bark vocabulary, for every
    // variant of the abs(rand()) % count + base idiom.
    int rows = 0;
    for (int kind = 0; kind < 0x2C; ++kind) {
        const OrderBarks* ob = order_barks(static_cast<std::uint8_t>(kind));
        if (ob == nullptr) continue;
        ++rows;
        EXPECT_EQ(static_cast<int>(ob->kind), kind);
        for (const BarkPick* p : {&ob->issue, &ob->complete, &ob->fail}) {
            if (!p->valid()) continue;
            for (std::uint32_t r = 0; r < p->count; ++r) {
                const int id = p->pick(r);
                EXPECT(id >= kBarkFirst && id <= kBarkLast);
                EXPECT(bark_name(id) != nullptr);
            }
        }
    }
    EXPECT(rows >= 25);   // the wired executor set
    // Spot-check the RE'd call sites: KillPerson barks Kill1..4 then
    // Targetdead1/2; ExtortBusiness opens with Extort1..4; ArrestEscort
    // shouts Freeze; ExportGoods calls GetLoaded.
    const OrderBarks* kill = order_barks(0x1A);
    EXPECT(kill != nullptr);
    if (kill) {
        EXPECT_EQ(static_cast<int>(kill->issue.base), 41);
        EXPECT_EQ(static_cast<int>(kill->issue.count), 4);
        EXPECT_EQ(static_cast<int>(kill->complete.base), 74);
        EXPECT_EQ(static_cast<int>(kill->complete.count), 2);
    }
    const OrderBarks* extort = order_barks(0x12);
    EXPECT(extort != nullptr);
    if (extort) EXPECT_EQ(static_cast<int>(extort->issue.base), 25);
    const OrderBarks* arrest = order_barks(0x20);
    EXPECT(arrest != nullptr);
    if (arrest) EXPECT_EQ(static_cast<int>(arrest->issue.base), 10);
    const OrderBarks* exportg = order_barks(0x1F);
    EXPECT(exportg != nullptr);
    if (exportg) {
        EXPECT_EQ(static_cast<int>(exportg->issue.base), 20);
        EXPECT_EQ(static_cast<int>(exportg->complete.base), 21);  // Unload
    }
    // Recruit (0x0F — the / adjudication): the 0x4CF0A0 trio is
    // Offer (13) + OkNormal 49..51 accepted + NoRecruit 67/68 refused.
    const OrderBarks* recruit = order_barks(0x0F);
    EXPECT(recruit != nullptr);
    if (recruit) {
        EXPECT_EQ(static_cast<int>(recruit->issue.base), 13);
        EXPECT_EQ(static_cast<int>(recruit->complete.base), 49);
        EXPECT_EQ(static_cast<int>(recruit->complete.count), 3);
        EXPECT_EQ(static_cast<int>(recruit->fail.base), 67);
        EXPECT_EQ(static_cast<int>(recruit->fail.count), 2);
    }
    // Fail column (the refusal branches): NotPaying
    // 56..59 for the collect/extort exchanges (0x4CD730/0x4D0B10), NoBribe
    // 65 (0x4D0060), HuhNoWay 70..73 for intimidate + the assault grab
    // (0x4D1200/0x4DFCB0), NoKidnap 69 (0x4D45B0), PubFail 39 for bomb and
    // torch (0x4D2950/0x4D3AB0). Kinds with no RE'd fail bark stay silent.
    struct FailRow { int kind, base, count; };
    const FailRow fails[] = {{0x07, 56, 4}, {0x11, 65, 1}, {0x12, 56, 4},
                             {0x13, 70, 4}, {0x14, 69, 1}, {0x18, 70, 4},
                             {0x19, 39, 1}, {0x1C, 39, 1}};
    for (const FailRow& fr : fails) {
        const OrderBarks* ob = order_barks(static_cast<std::uint8_t>(fr.kind));
        EXPECT(ob != nullptr);
        if (!ob) continue;
        EXPECT_EQ(static_cast<int>(ob->fail.base), fr.base);
        EXPECT_EQ(static_cast<int>(ob->fail.count), fr.count);
    }
    for (int kind : {0x00, 0x01, 0x02, 0x03, 0x06, 0x08, 0x09, 0x15, 0x1A,
                     0x1B, 0x1F, 0x20})
        if (const OrderBarks* ob = order_barks(static_cast<std::uint8_t>(kind)))
            EXPECT(!ob->fail.valid());
    // The collect exchange moved to the per-serve surface (0x4CD730 barks
    // at each counter): issue HereForTheMoney stays, `complete` is empty.
    const OrderBarks* collect = order_barks(0x07);
    EXPECT(collect != nullptr);
    if (collect) {
        EXPECT_EQ(static_cast<int>(collect->issue.base), 16);
        EXPECT(!collect->complete.valid());
    }
    // Silent kinds have no row (Stand 0x04, desk orders 0x24+).
    EXPECT(order_barks(0x04) == nullptr);
    EXPECT(order_barks(0x24) == nullptr);
}

GOC_TEST(audio_person_gender_model) {
    // Identity bit (+0x28 bit 0): police (17-20) and gang units are male; a clear bit is a
    // man (step 6 dropped the id ^ group hash stand-in).
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    // Police tags: always male (the rip ships the police lines male-only).
    for (int tag : {17, 18, 19, 20}) {
        e.raw_tag = static_cast<std::uint8_t>(tag);
        e.gang = -1;
        for (std::uint32_t id = 0; id < 8; ++id) {
            e.id = id;
            EXPECT(!person_female(e));
        }
    }
    // Gang members: male (stock gang walks).
    e.raw_tag = 28;
    e.gang = 0;
    e.id = 3;
    EXPECT(!person_female(e));
    // Civilians (step 6): retail reads the identity bit and a clear bit is a man; the old
    // id ^ appearance-group hash stand-in is gone, so an unrolled (gender 0) civilian is male
    // whatever his id or row.
    e.raw_tag = 16;
    e.gang = -1;
    for (std::uint32_t id = 0; id < 64; ++id) {
        e.id = 0xFFE00000u + id;
        e.sprite_row = static_cast<std::uint16_t>((id * 7u) % 400u * 4u);
        EXPECT(!person_female(e));
    }
    // The ADDITIVE Entity::gender identity bit wins over every derivation
    // (1 = male, 2 = female) - even on police/gang tags.
    e.gender = 2;
    EXPECT(person_female(e));
    e.gender = 1;
    EXPECT(!person_female(e));
    e.raw_tag = 17;   // authored female police would use the female set
    e.gender = 2;
    EXPECT(person_female(e));
    e.gender = 0;
    EXPECT(!person_female(e));   // an unrolled constable is male (clear bit)
    e.raw_tag = 16;
    // Non-persons are never female-voiced.
    e.kind = goc::core::EntityKind::Vehicle;
    e.gender = 2;
    EXPECT(!person_female(e));
    e.gender = 0;
}

GOC_TEST(audio_sound_dat_defs_and_indices) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  (skipped: no install)\n"); return; }
    auto dat = goc::assets::SoundDat::load(p.string());
    EXPECT(dat.has_value());
    if (!dat) return;
    EXPECT_EQ(dat->size(), std::size_t{75});
    EXPECT_EQ(dat->ambients().size(), std::size_t{2});
    // Every def index referenced by the combat one-shot map and the
    // observable entity-state rows (sirens/horn/engine included)...
    const int combat_defs[] = {kDefScreamMale,      kDefScreamFemale,
                               kDefBodyFallA,       kDefBodyFallB,
                               kDefRicochet,        kDefGunshotAltA,
                               kDefGunshotAltB,     kDefExplosion,
                               kDefSample46,        kSampleTramBell,
                               kSampleVehicleDrive, kSampleVehicleIdle,
                               kSampleEngineStart,  kSampleSiren,
                               kSampleHorn,         kSampleSirenPrecinct};
    for (int d : combat_defs) {
        EXPECT(dat->valid_clip(static_cast<std::size_t>(d)));
        if (dat->valid_clip(static_cast<std::size_t>(d)))
            EXPECT(!dat->clip(static_cast<std::size_t>(d)).pcm.empty());
    }
    for (int i = 0; i < kDefGunshotCount; ++i)
        EXPECT(dat->valid_clip(static_cast<std::size_t>(kDefGunshotBase + i)));
    for (int i = 0; i < kDefTommyCount; ++i)
        EXPECT(dat->valid_clip(static_cast<std::size_t>(kDefTommyBase + i)));
    // ...and by the entity-class sound table (0x6A89D0).
    for (std::size_t i = 0; i < kEntitySoundTableSize; ++i) {
        const EntitySoundRow& row = kEntitySoundTable[i];
        EXPECT(dat->valid_clip(static_cast<std::size_t>(row.sample)));
    }
    // 36-byte def fields (byte-exact vs the shipped file):
    // rec0 = {2872, 114406, 0, 66053, 2000, 1070, 535, 40, 0}.
    const goc::assets::SoundClip& c0 = dat->clip(0);
    EXPECT_EQ(c0.base_vol, 2000);
    EXPECT_EQ(c0.max_dist, 1070);
    EXPECT_EQ(c0.min_dist, 535);
    EXPECT_EQ(c0.doppler, 40);
    EXPECT_EQ(c0.period, 0);
    EXPECT_EQ(c0.pcm.size(), std::size_t{114406 / 2});
    // rec1 = {117278, 43020, 1, 262, 2500, 1070, 535, 10, 120} (the tram bell, a one-shot).
    const goc::assets::SoundClip& c1 = dat->clip(1);
    EXPECT_EQ(c1.base_vol, 2500);
    EXPECT_EQ(c1.doppler, 10);
    EXPECT_EQ(c1.period, 120);
    // The long-range pair (Sound_PlayGunshotAt defs 39/40 + explosion 74)
    // carries 10x distances: {4999, 10700, 5350}.
    for (int d : {kDefGunshotAltA, kDefGunshotAltB, kDefExplosion}) {
        const goc::assets::SoundClip& c = dat->clip(static_cast<std::size_t>(d));
        EXPECT_EQ(c.base_vol, 4999);
        EXPECT_EQ(c.max_dist, 10700);
        EXPECT_EQ(c.min_dist, 5350);
    }
    // Def distance fields drive the attenuation ramp: sane ordering. The
    // shipped file has ONE all-zero def tail (clip 38, PubFail's row - vol/
    // max/min all 0, so the positional path always culls it; the original
    // reaches that sample via the speech path instead).
    for (std::size_t i = 0; i < dat->size(); ++i) {
        const goc::assets::SoundClip& c = dat->clip(i);
        const bool zeroed_def =
            c.base_vol == 0 && c.max_dist == 0 && c.min_dist == 0;
        EXPECT(c.base_vol > 0 || zeroed_def);
        EXPECT(c.max_dist >= c.min_dist);
        EXPECT(c.min_dist >= 0);
        if (zeroed_def) EXPECT_EQ(i, std::size_t{38});
    }
}

GOC_TEST(audio_bark_wavs_exist_in_install) {
    // Every bark id resolves to a shipped wav. The male set is complete; the
    // female set ships without Freeze (10), Raid2 (12) and NoPayola (66) -
    // police lines and the payola refusal are male-only in the rip.
    const fs::path samples = fs::path(GOC_GAME_ROOT) / "Samples";
    std::error_code ec;
    if (!fs::exists(samples / "Male", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    const std::set<std::string> male = dir_names_lower(samples / "Male");
    const std::set<std::string> female = dir_names_lower(samples / "Female");
    const std::set<int> female_gaps = {10, 12, 66};
    int missing_male = 0, unexpected_female = 0;
    for (int id = kBarkFirst; id <= kBarkLast; ++id) {
        const std::string want = lower(std::string(bark_name(id)) + ".wav");
        if (male.find(want) == male.end()) {
            ++missing_male;
            std::printf("  missing Samples/Male/%s.wav (bark %d)\n",
                        bark_name(id), id);
        }
        const bool have_f = female.find(want) != female.end();
        const bool expect_f = female_gaps.find(id) == female_gaps.end();
        if (have_f != expect_f) {
            ++unexpected_female;
            std::printf("  female set drift: bark %d (%s) %s\n", id,
                        bark_name(id), have_f ? "present" : "absent");
        }
    }
    EXPECT_EQ(missing_male, 0);
    EXPECT_EQ(unexpected_female, 0);
    // Refusal + death voices ship for both genders.
    for (int reason = -12; reason <= -1; ++reason) {
        const char* n = refusal_name(reason);
        if (n == nullptr) continue;
        const std::string want = lower(std::string(n) + ".wav");
        EXPECT(male.find(want) != male.end());
        EXPECT(female.find(want) != female.end());
    }
    const std::set<std::string> loose = dir_names_lower(samples);
    EXPECT(loose.find("mandie.wav") != loose.end());
    EXPECT(loose.find("womandie.wav") != loose.end());
}

GOC_TEST(audio_log_curve_and_attenuation_math) {
    // Pure math first (no install needed).
    //   dist <= min -> full volume; dist > max -> cull (-1); linear between.
    EXPECT_EQ(attenuate_volume(2000, 0, 535, 1070), 2000);
    EXPECT_EQ(attenuate_volume(2000, 535, 535, 1070), 2000);
    EXPECT_EQ(attenuate_volume(2000, 1071, 535, 1070), -1);
    EXPECT_EQ(attenuate_volume(2000, 5000, 535, 1070), -1);
    // Exact integer ramp: frac = ((dist-min)<<8)/(max-min), vol -= vol*frac>>8.
    {
        const int dist = 802, mn = 535, mx = 1070, base = 2000;
        const int frac = ((dist - mn) << 8) / (mx - mn);
        const int want = base - ((base * frac) >> 8);
        EXPECT_EQ(attenuate_volume(base, dist, mn, mx), want);
        EXPECT(want > 0 && want < base);
    }
    // Degenerate def (max == min) never divides by zero.
    EXPECT_EQ(attenuate_volume(1000, 10, 20, 20), 1000);
    EXPECT_EQ(attenuate_volume(1000, 21, 20, 20), -1);

    // The synthetic curve is exactly the shipped file's formula.
    const LogCurve synth = synth_log_curve();
    EXPECT(synth.valid());
    EXPECT_EQ(static_cast<int>(synth.v[0]), -10000);
    EXPECT_EQ(static_cast<int>(synth.v[8]), -10000);   // still clamped
    EXPECT_EQ(static_cast<int>(synth.v[9]), -9881);
    EXPECT_EQ(static_cast<int>(synth.v[100]), -6116);
    EXPECT_EQ(static_cast<int>(synth.v[500]), -3600);  // 3600*log10(0.1)
    EXPECT_EQ(static_cast<int>(synth.v[1000]), -2516);
    EXPECT_EQ(static_cast<int>(synth.v[2500]), -1083);
    EXPECT_EQ(static_cast<int>(synth.v[4000]), -348);
    EXPECT_EQ(static_cast<int>(synth.v[4999]), 0);

    // Centibel -> gain endpoints + the per-channel pan split.
    EXPECT(centibels_to_gain(0) == 1.0f);
    EXPECT(centibels_to_gain(-10000) == 0.0f);
    const float half = centibels_to_gain(-602);        // ~ -6 dB
    EXPECT(half > 0.45f && half < 0.55f);
    {
        float l = -1.0f, r = -1.0f;
        pan_gains(0, l, r);
        EXPECT(l == 1.0f && r == 1.0f);
        pan_gains(-10000, l, r);   // full LEFT: right channel silent
        EXPECT(l == 1.0f && r == 0.0f);
        pan_gains(10000, l, r);    // full RIGHT: left channel silent
        EXPECT(l == 0.0f && r == 1.0f);
    }

    // PanCurve wrapper: volume units 0..4999 -> gain through the curve.
    const PanCurve pc = PanCurve::synthetic();
    EXPECT(pc.vol_gain(4999) == 1.0f);
    EXPECT(pc.vol_gain(0) == 0.0f);
    EXPECT(pc.vol_gain(2500) > 0.25f && pc.vol_gain(2500) < 0.35f);

    const fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / "Log.dat";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  (skipped: no install)\n"); return; }
    auto curve = load_log_curve(p.string());
    EXPECT(curve.has_value());
    if (!curve) return;
    EXPECT(curve->valid());
    EXPECT_EQ(curve->v.size(), std::size_t{5000});
    // Dynamic answer A3: starts at DSBVOLUME_MIN and rises monotonically.
    EXPECT_EQ(static_cast<int>(curve->v[0]), -10000);
    bool monotonic = true;
    for (std::size_t i = 1; i < curve->v.size(); ++i)
        if (curve->v[i] < curve->v[i - 1]) { monotonic = false; break; }
    EXPECT(monotonic);
    EXPECT_EQ(static_cast<int>(curve->v[4999]), 0);
    // The synthetic formula reproduces the shipped table entry-exact.
    int drift = 0;
    for (std::size_t i = 0; i < curve->v.size(); ++i)
        if (curve->v[i] != synth.v[i]) ++drift;
    EXPECT_EQ(drift, 0);
    // pan(rel) = sign(rel) * curve[4999 - min(20*|rel|, 4999)]:
    EXPECT_EQ(pan_centibels(*curve, 0), 0);            // centred emitter
    EXPECT_EQ(pan_centibels(*curve, 250), -10000);     // hard edge (idx 4999)
    EXPECT_EQ(pan_centibels(*curve, -250), 10000);     // mirrored sign
    EXPECT_EQ(pan_centibels(*curve, 1),
              static_cast<int>(curve->v[4979]));       // idx = 20
    EXPECT_EQ(pan_centibels(*curve, 1000), -10000);    // clamp at 4999
}

// (lane gaps1to1 r3): the vehicle rows read the mover's +0x4F
// (VehicleMoverState::state); a car on the traffic lists gets `st`. False: no mover.
static bool gaps1to1_set_mover79(goc::core::World& w, std::size_t ent, std::uint8_t st) {
    auto& tr = w.traffic_mutable();
    for (std::size_t k = 0; k < tr.vehicle_count(); ++k)
        if (tr.car_entity(k) == ent) {
            tr.car_mover_mutable(k).state = st;
            return true;
        }
    return false;
}

GOC_TEST(audio_service_dispatch_chain) {
    // End-to-end service check against a real scene: order issue bark ->
    // sustained combat shots -> death gunshot/scream/voice, plus the loop
    // wants for a moving vehicle. World state is driven directly (positions/
    // alive flips) so the test is deterministic - no combat-resolver RNG.
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // A gang person of the HUMAN gang (the shooter: every bark is gated on the local
    // gang, 0x4D6E40 L121), any live person (the victim), a vehicle.
    int human_g = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human_g = static_cast<int>(g);
    std::size_t shooter = SIZE_MAX, victim = SIZE_MAX, vehicle = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == human_g && shooter == SIZE_MAX)
            shooter = i;
        else if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                 victim == SIZE_MAX && i != shooter)
            victim = i;
        else if (all[i].kind == goc::core::EntityKind::Vehicle &&
                 vehicle == SIZE_MAX)
            vehicle = i;
    }
    EXPECT(shooter != SIZE_MAX);
    EXPECT(victim != SIZE_MAX);
    EXPECT(vehicle != SIZE_MAX);
    if (shooter == SIZE_MAX || victim == SIZE_MAX || vehicle == SIZE_MAX) return;

    // Park everyone in one spot; camera sits on top (well inside 535 px).
    all[victim].fine_col = all[shooter].fine_col;
    all[victim].fine_row = static_cast<std::uint16_t>(all[shooter].fine_row + 1);
    all[vehicle].fine_col = all[shooter].fine_col;
    all[vehicle].fine_row = all[shooter].fine_row;
    (void)gaps1to1_set_mover79(*w, vehicle, 1);   // Its mover moving (+0x4F 1)
    // Author the victim FEMALE (Entity::gender identity bit) so the
    // female scream (64) + WomanDie dispatch deterministically through the
    // real pipeline (run with GOC_SND_DEBUG=1 for the [snd] evidence lines).
    all[victim].gender = 2;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(all[shooter], ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
    }
    lis.speed_mult = 1;
    lis.paused = false;

    // Prime the service on the loaded state FIRST (the scene's baked orders
    // must not back-bark) with the shooter idle, then issue the kill so the
    // -1 -> KillPerson transition is guaranteed visible.
    w->orders().clear(shooter);
    (void)svc.update(*w, lis, 0.25);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    o.dest_col = all[victim].fine_col;
    o.dest_row = all[victim].fine_row;
    w->orders().assign(shooter, o);

    // The victim's death scream/voice follows their modelled gender.
    const bool victim_fem = person_female(all[victim]);
    bool saw_issue_bark = false, saw_combat_shot = false;
    bool saw_death_gunshot = false, saw_scream = false, saw_death_voice = false;
    bool saw_dying_cry = false;
    bool saw_vehicle_loop = false;
    int frame = 0;
    auto pump = [&](int frames) {
        for (int t = 0; t < frames; ++t, ++frame) {
            // Wiggle the vehicle so the service sees it moving (drive loop).
            all[vehicle].sub_x = static_cast<std::int8_t>((frame & 1) ? 40 : 44);
            for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
                if (ev.type == AudioEvent::Type::Bark) {
                    if (ev.bark_id >= 41 && ev.bark_id <= 44) saw_issue_bark = true;
                    svc.on_bark_started(0.01);   // drain the queue fast
                } else if (ev.type == AudioEvent::Type::Clip) {
                    if (std::strcmp(ev.what, "combat shot") == 0)
                        saw_combat_shot = true;
                    if (std::strcmp(ev.what, "death gunshot") == 0)
                        saw_death_gunshot = true;
                    if (ev.sample ==
                            (victim_fem ? kDefScreamFemale : kDefScreamMale) &&
                        std::strcmp(ev.what, "death scream") == 0)
                        saw_scream = true;
                    if (std::strcmp(ev.what, "dying cry") == 0 &&
                        (victim_fem ? (ev.sample == 57 || ev.sample == 58)
                                    : (ev.sample >= 51 && ev.sample <= 55)))
                        saw_dying_cry = true;
                    EXPECT(ev.left >= 0.0f && ev.right >= 0.0f);
                } else if (ev.type == AudioEvent::Type::BookVoice) {
                    saw_death_voice = true;
                }
            }
            for (const LoopWant& lw : svc.loops())
                if (lw.entity == static_cast<std::uint32_t>(vehicle) &&
                    lw.sample == kSampleVehicleDrive && lw.left > 0.0f)
                    saw_vehicle_loop = true;
        }
    };
    pump(30);   // issue bark + loops
    EXPECT(saw_issue_bark);
    // RE-PIN (the old pin expected the 0.8 s + 0.1*rand%8 cadence
    // timer to fire "combat shot" here): the pump runs NO sim tick, so the
    // resolver releases no shot and no gunfire plays — gunfire follows the
    // OrderSystem's released shots only (audio_aud1_one_gunshot_per_
    // released_shot pins the per-release count).
    EXPECT(!saw_combat_shot);
    EXPECT(saw_vehicle_loop);
    // RE-PIN (0x6A89D0, 0x5DB940): a street death sounds ONE dying cry from the
    // victim's own event node while he is in life state 1 (the Die's fall: `falling`, frame < 5):
    // the female 57 / 58 here, at the def's own volume. There is no death gunshot, no scream 48 /
    // 64 and no ManDie / WomenDie (those are management-book handlers) - was: all three.
    all[victim].alive = false;   // the kill lands
    all[victim].falling = true;
    all[victim].frame = 0;
    pump(3);
    EXPECT(saw_dying_cry);
    EXPECT(!saw_death_gunshot);
    EXPECT(!saw_scream);
    EXPECT(!saw_death_voice);

    // Fast-forward gate (0x6ABEA0): no barks queue at speed > 1, but the
    // combat SFX layer keeps firing.
    goc::core::Order o2;
    o2.kind = goc::core::OrderKind::ExtortBusiness;
    o2.dest_col = all[shooter].fine_col;
    o2.dest_row = all[shooter].fine_row;
    w->orders().clear(shooter);
    w->orders().assign(shooter, o2);
    lis.speed_mult = 10;
    bool saw_ff_bark = false;
    for (int t = 0; t < 10; ++t)
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25))
            if (ev.type == AudioEvent::Type::Bark) saw_ff_bark = true;
    EXPECT(!saw_ff_bark);
}

GOC_TEST(audio_card_kill_execution_voice_only) {
    // RE-findings C1 (adjudicated CHANGE on a live-IDA confirming
    // decompile): retail's
    // player-ordered card-kill execution — 0x680730's LOCAL branch — plays
    // no combat one-shot: ReportScreen_RemoveEntityFromArrays 0x50F510 →
    // Gang_HandleMemberDeath 0x6D8360 → SoundStream_open(Man/WomanDie by
    // person+0x28 bit0) → done flag. The recode's generic death-flip
    // gunshot+scream approximation must therefore SKIP a marked card-kill
    // (the voice stays), while an unmarked death keeps the full soundscape
    // (the suppression is cause-scoped and the mark is consumed).
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // Two live persons: the card-kill victim (a) and the control death (b).
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
            continue;
        if (a == SIZE_MAX) {
            a = i;
        } else {
            b = i;
            break;
        }
    }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    // Both under the camera (inside the 535 px speech/one-shot reach).
    all[b].fine_col = all[a].fine_col;
    all[b].fine_row = static_cast<std::uint16_t>(all[a].fine_row + 1);

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(all[a], ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
    }
    (void)svc.update(*w, lis, 0.25);   // prime: adopt state, no back-barks

    bool gunshot = false, scream = false, voice = false, cry = false;
    auto pump = [&](int frames) {
        for (int t = 0; t < frames; ++t)
            for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
                if (ev.type == AudioEvent::Type::Clip) {
                    if (std::strcmp(ev.what, "death gunshot") == 0)
                        gunshot = true;
                    if (std::strcmp(ev.what, "death scream") == 0)
                        scream = true;
                    if (std::strcmp(ev.what, "dying cry") == 0) cry = true;
                } else if (ev.type == AudioEvent::Type::BookVoice) {
                    voice = true;
                }
            }
    };

    // / RE-PIN (0x680810 -> 0x50F510 + 0x6D8360 -> the book's voice; 0x6A89D0 L295):
    // the card kill's voice is the management book's, queued by the command (flat, no camera), and
    // the removal itself - `alive` false with no Die fall - sounds nothing from the street observer:
    // no gunshot, no scream, no cry, no positional voice (was: a mark suppressed a gunshot+scream
    // pair that every other death played).
    all[a].alive = false;
    pump(3);
    EXPECT(!gunshot && !scream && !voice && !cry);
    svc.play_book_voice(death_rel_path(false));
    pump(1);
    EXPECT(voice);                 // one BookVoice, at the top of the next update
    EXPECT(!gunshot && !scream && !cry);

    // Control: a street Die (the fall) cries once from the victim's own node.
    voice = false;
    all[b].alive = false;
    all[b].falling = true;
    all[b].frame = 0;
    pump(3);
    EXPECT(cry);
    EXPECT(!gunshot && !scream && !voice);
}

GOC_TEST(audio_police_siren_and_vehicle_states) {
    // The previously dormant 0x6A89D0 rows dispatch from observable
    // state - pursuit siren (14) on an ArrestEscort responder, the precinct
    // siren (69) on the custody march, engine idle (3) for a driven car
    // standing still, engine start (5) on the stop->move edge, and the
    // blocked-traffic horn (21).
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    std::size_t officer = SIZE_MAX, perp = SIZE_MAX, car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.raw_tag >= 17 && e.raw_tag <= 20 && officer == SIZE_MAX)
            officer = i;
        else if (e.kind == goc::core::EntityKind::Person && e.alive &&
                 e.gang >= 0 && perp == SIZE_MAX)
            perp = i;
        else if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 13 &&
                 goc::core::DrivingSystem::ambient_traffic(e, *w->grid()) &&
                 car == SIZE_MAX)
            car = i;   // An ambient car runs its own engine (0x53B0A0)
    }
    EXPECT(officer != SIZE_MAX);
    EXPECT(perp != SIZE_MAX);
    EXPECT(car != SIZE_MAX);
    if (officer == SIZE_MAX || perp == SIZE_MAX || car == SIZE_MAX) return;

    // Park the cast in one spot under the camera.
    all[perp].fine_col = all[officer].fine_col;
    all[perp].fine_row = static_cast<std::uint16_t>(all[officer].fine_row + 1);
    all[car].fine_col = all[officer].fine_col;
    all[car].fine_row = static_cast<std::uint16_t>(all[officer].fine_row + 2);
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(all[officer], ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
    }
    w->orders().clear(officer);
    (void)svc.update(*w, lis, 0.25);   // prime

    // Pursuit: the responder converges on an un-cuffed perp -> def 14.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ArrestEscort;
    o.target_index1 = static_cast<std::uint32_t>(perp) + 1;
    w->orders().assign(officer, o);
    bool saw_siren = false;
    for (int t = 0; t < 4 && !saw_siren; ++t) {
        (void)svc.update(*w, lis, 0.25);
        for (const LoopWant& lw : svc.loops())
            if (lw.entity == static_cast<std::uint32_t>(officer) &&
                lw.sample == kSampleSiren)
                saw_siren = true;
    }
    EXPECT(saw_siren);

    // Custody march: perp cuffed + escorted -> the precinct siren (69).
    // The arrest flip itself plays no NoArrest/GotMe (64/48): 0x4D9FB0 / 0x49A530
    // bark them only for the local gang, at the reaction (World::surrenders_to).
    all[perp].gender = 2;
    all[perp].arrested = true;
    all[perp].escort_officer = static_cast<std::uint32_t>(officer) + 1;
    bool saw_precinct = false, saw_female_react = false;
    for (int t = 0; t < 6 && !(saw_precinct && saw_female_react); ++t) {
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
            if (ev.type == AudioEvent::Type::Bark &&
                (ev.bark_id == 64 || ev.bark_id == 48) && ev.female)
                saw_female_react = true;
            if (ev.type == AudioEvent::Type::Bark)
                svc.on_bark_started(0.01);
        }
        for (const LoopWant& lw : svc.loops())
            if (lw.entity == static_cast<std::uint32_t>(officer) &&
                lw.sample == kSampleSirenPrecinct)
                saw_precinct = true;
    }
    EXPECT(saw_precinct);
    EXPECT(!saw_female_react);   // No coin-flip react bark at the arrest flip

    // A running car standing still keeps its drive voice (def 2): 0x6A89D0 case 0xD asks
    // for def 2 whenever +79 is set, moving or held; def 3 is the van's row (case 0xC,).
    // Drive it one step first: a car that NEVER moved during observation
    // counts as eternal scenery (the horn window keys off time-since-last-move).
    all[car].sub_x = static_cast<std::int8_t>(all[car].sub_x + 4);
    (void)svc.update(*w, lis, 0.25);
    (void)gaps1to1_set_mover79(*w, car, 4);   // Held (+0x4F 4)
    bool saw_held_drive = false, saw_idle = false;
    for (int t = 0; t < 8; ++t) {
        (void)svc.update(*w, lis, 0.25);
        for (const LoopWant& lw : svc.loops()) {
            if (lw.entity != static_cast<std::uint32_t>(car)) continue;
            if (lw.sample == kSampleVehicleDrive && t >= 2) saw_held_drive = true;
            if (lw.sample == kSampleVehicleIdle) saw_idle = true;
        }
    }
    EXPECT(saw_held_drive);
    EXPECT(!saw_idle);

    // ...honks once another vehicle blocks it in (def 21, cadence-gated)...
    std::size_t car2 = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != car && all[i].kind == goc::core::EntityKind::Vehicle &&
            car2 == SIZE_MAX)
            car2 = i;
    EXPECT(car2 != SIZE_MAX);
    if (car2 == SIZE_MAX) return;
    all[car2].fine_col = static_cast<std::uint16_t>(all[car].fine_col + 1);
    all[car2].fine_row = all[car].fine_row;
    bool saw_horn = false;
    for (int t = 0; t < 40 && !saw_horn; ++t)
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25))
            if (ev.type == AudioEvent::Type::Clip &&
                std::strcmp(ev.what, "horn") == 0)
                saw_horn = true;
    EXPECT(saw_horn);

    // ...and fires no engine-start one-shot when it pulls away: def 5 is the van's moving
    // voice (0x6A89D0 case 0xC, +79 == 1); case 0xD never asks for it.
    bool saw_start = false;
    all[car].sub_x = static_cast<std::int8_t>(all[car].sub_x + 4);
    for (int t = 0; t < 2 && !saw_start; ++t)
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25))
            if (ev.type == AudioEvent::Type::Clip &&
                (std::strcmp(ev.what, "engine start") == 0 || ev.sample == kSampleEngineStart))
                saw_start = true;
    EXPECT(!saw_start);
}

// (measured in retail): the tram bell, the train's and the moving
// car's second voices are gated one-shots, and people have no walk voice. The bug was
// def 1 on a loop for every tram and every walking person near the camera.
GOC_TEST(audio_aud3_second_voices_are_gated_one_shots) {
    std::error_code ec;
    const fs::path root = fs::path(GOC_GAME_ROOT);
    const fs::path scene = root / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    auto dat = goc::assets::SoundDat::load((root / "Sound" / "Sound.dat").string());
    EXPECT(dat.has_value());
    if (!dat) return;
    EXPECT_EQ((dat->clip(kSampleTramBell).flags >> 16) & 0xFFu, 0u);   // not a loop clip
    EXPECT_EQ(dat->clip(kSampleTramBell).period, 120);
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    std::size_t tram = SIZE_MAX, walker = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        goc::core::Entity& e = all[i];
        if (e.raw_tag == 8 || e.raw_tag == 9 || e.raw_tag == 13) e.raw_tag = 0;
        if (e.kind == goc::core::EntityKind::Vehicle && e.on_map() && tram == SIZE_MAX)
            tram = i;
        else if (e.kind == goc::core::EntityKind::Person && e.on_map() && walker == SIZE_MAX)
            walker = i;
    }
    EXPECT(tram != SIZE_MAX && walker != SIZE_MAX);
    if (tram == SIZE_MAX || walker == SIZE_MAX) return;
    all[tram].raw_tag = 8;
    all[walker].fine_col = all[tram].fine_col;
    all[walker].fine_row = all[tram].fine_row;
    all[walker].action = static_cast<std::uint8_t>(goc::data::PersonAction::Walk);

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    SoundListener lis;
    int ex = 0, ey = 0;
    SoundEventService::entity_iso_pos(all[tram], ex, ey);
    lis.x = static_cast<float>(ex);
    lis.y = static_cast<float>(ey);

    // Two minutes in range: the bell only ever plays as a one-shot, about one in 12 s,
    // and the walking person next to it never loops anything.
    auto run = [&](int updates) {
        int bells = 0;
        for (int t = 0; t < updates; ++t) {
            all[walker].sub_x = static_cast<std::int8_t>((t % 2) * 4);
            for (const AudioEvent& ev : svc.update(*w, lis, 0.05))
                if (ev.type == AudioEvent::Type::Clip && ev.sample == kSampleTramBell) ++bells;
            for (const LoopWant& lw : svc.loops()) {
                EXPECT(lw.sample != kSampleTramBell);
                EXPECT(lw.entity != static_cast<std::uint32_t>(walker));
            }
        }
        return bells;
    };
    const int near_bells = run(2400);
    std::printf("  bells in 120 s beside a tram: %d (retail's gate: about 10)\n", near_bells);
    EXPECT(near_bells >= 3 && near_bells <= 20);

    // Beyond the clip's max distance (1070): silent.
    lis.x += 1100.0f;
    EXPECT_EQ(run(2400), 0);
    lis.x -= 1100.0f;

    // The train's and the moving car's second voices never loop either.
    all[tram].raw_tag = 13;
    all[walker].raw_tag = 9;
    for (int t = 0; t < 400; ++t) {
        all[tram].sub_x = static_cast<std::int8_t>((t % 2) * 4);
        (void)svc.update(*w, lis, 0.05);
        for (const LoopWant& lw : svc.loops()) {
            EXPECT(lw.sample != 4);
            EXPECT(lw.sample != 16);
        }
    }
}

// Sound.dat's loop byte +14 decides what may loop (0x6AB330: ev+10 |= 8).
// The siren 14 and the train's 17 and 18 have it clear, so they are one-shots that
// 0x6A89D0 asks for again as each ends; 69 and the train's run 6 have it set. A voice
// that's playing refuses any other def, so def 6 runs on through state 4 and a
// one-shot holds def 6 back (0x6AB330 L24: ev+10 & 1).
GOC_TEST(audio_aud4_loop_byte_decides_siren_and_train) {
    std::error_code ec;
    const fs::path root = fs::path(GOC_GAME_ROOT);
    const fs::path scene = root / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    auto dat = goc::assets::SoundDat::load((root / "Sound" / "Sound.dat").string());
    EXPECT(dat.has_value());
    if (!dat) return;
    const auto loop_byte = [&](int def) {
        return (dat->clip(static_cast<std::size_t>(def)).flags >> 16) & 0xFFu;
    };
    EXPECT_EQ(loop_byte(kSampleSiren), 0u);
    EXPECT_EQ(loop_byte(17), 0u);
    EXPECT_EQ(loop_byte(18), 0u);
    EXPECT_EQ(loop_byte(kSampleSirenPrecinct), 1u);
    EXPECT_EQ(loop_byte(6), 1u);
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // ---- the siren: an officer closing on a perp, the listener beside him.
    std::size_t officer = SIZE_MAX, perp = SIZE_MAX, train = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.raw_tag == 9 && train == SIZE_MAX) train = i;
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.raw_tag >= 17 && e.raw_tag <= 20 && officer == SIZE_MAX) officer = i;
        else if (perp == SIZE_MAX) perp = i;
    }
    EXPECT(officer != SIZE_MAX && perp != SIZE_MAX && train != SIZE_MAX);
    if (officer == SIZE_MAX || perp == SIZE_MAX || train == SIZE_MAX) return;
    // Keep the train out of the siren's earshot and the siren out of the train's.
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    SoundListener lis;
    const auto listen_at = [&](const goc::core::Entity& e) {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(e, ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
    };
    listen_at(all[officer]);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ArrestEscort;
    o.target_index1 = static_cast<std::uint32_t>(perp) + 1;
    w->orders().clear(officer);
    w->orders().assign(officer, o);
    int sirens = 0;
    for (int t = 0; t < 240; ++t) {
        for (const AudioEvent& ev : svc.update(*w, lis, 0.05))
            if (ev.type == AudioEvent::Type::Clip && ev.sample == kSampleSiren) ++sirens;
        for (const LoopWant& lw : svc.loops()) EXPECT(lw.sample != kSampleSiren);
    }
    // 12 s of a 2.01 s clip that never overlaps itself.
    std::printf("  siren one-shots in 12 s: %d\n", sirens);
    EXPECT(sirens >= 5 && sirens <= 7);
    // The same officer marching a cuffed perp: 69 does loop.
    all[perp].arrested = true;
    all[perp].escort_officer = static_cast<std::uint32_t>(officer) + 1;
    bool loud = false;
    for (int t = 0; t < 60; ++t) {
        (void)svc.update(*w, lis, 0.05);
        for (const LoopWant& lw : svc.loops())
            if (lw.sample == kSampleSirenPrecinct) loud = true;
    }
    EXPECT(loud);
    all[perp].arrested = false;
    all[perp].escort_officer = 0;
    w->orders().clear(officer);

    // ---- the train, through a whole run of the real rail states.
    SoundEventService tsvc;
    tsvc.set_pan_curve(PanCurve::synthetic());
    tsvc.set_sound_dat(&*dat);
    int accel = 0, crawl = 0, accel_ticks = 0;
    bool brake_held_loop = false, run_loop = false, loop_while_accel = false;
    bool dwell_quiet = true, saw_dwell = false, rerun = false;
    const auto pump = [&](int st) {
        listen_at(all[train]);
        for (const AudioEvent& ev : tsvc.update(*w, lis, 0.05)) {
            if (ev.type != AudioEvent::Type::Clip) continue;
            if (ev.sample == 17) ++accel;
            if (ev.sample == 18) ++crawl;
        }
        bool six = false;
        for (const LoopWant& lw : tsvc.loops()) {
            EXPECT(lw.sample != 17);
            EXPECT(lw.sample != 18);
            if (lw.sample == 6) six = true;
        }
        if (st == goc::core::RailSystem::kRun && six) run_loop = true;
        if (st == goc::core::RailSystem::kBrake && six) brake_held_loop = true;
        if (st == goc::core::RailSystem::kDwell && six) dwell_quiet = false;
        if (st == goc::core::RailSystem::kDwell) saw_dwell = true;
        if (st == goc::core::RailSystem::kAccel) {
            ++accel_ticks;
            if (six) loop_while_accel = true;
        }
        if (st == goc::core::RailSystem::kRun && saw_dwell && six) rerun = true;
    };
    for (int t = 0; t < 12000 && !rerun; ++t) {
        w->rail_mutable().tick(w->entities_mutable(), *w->grid(), 1);
        pump(w->rail().train_state());
    }
    std::printf("  train: accel %d in %d updates, crawl %d, run loop %d, brake held %d\n",
                accel, accel_ticks, crawl, run_loop ? 1 : 0, brake_held_loop ? 1 : 0);
    EXPECT(run_loop);
    EXPECT(saw_dwell);
    EXPECT(dwell_quiet);
    EXPECT(accel > 0);
    // The accel one-shot never restarts inside its own 1.16 s.
    EXPECT(accel <= accel_ticks / 23 + 1);
    EXPECT(!loop_while_accel);
    EXPECT(rerun);
}

GOC_TEST(audio_order_fail_barks_and_refusal_voice) {
    // Order-bark lane: the executors' refused/
    // failed branches dispatch through the service off the OrderSystem's
    // audio surfaces — the per-till collect exchange (0x4CD730: OkWeak
    // 52..55 paid / NotPaying 56..59 refused, the owner's voice at the
    // counter), the extort refusal's NotPaying (0x4D0B10 rand+56), and the
    // reasoned -7 money refusal (PlayOrderRefusedSpeech 0x5BBEE0, flat,
    // human gang only) with the success completion suppressed.
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    EXPECT(hg >= 0);
    std::size_t actor = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && actor == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == hg && all[i].raw_tag == 29)
            actor = i;
    EXPECT(actor != SIZE_MAX);
    if (hg < 0 || actor == SIZE_MAX) return;

    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    // A block whose inner 3x3 holds >= 2 stageable civilian masters.
    goc::core::Cell* till_a = nullptr;
    goc::core::Cell* till_b = nullptr;
    for (std::uint32_t by = 0; by < grid->height() && till_b == nullptr; ++by)
        for (std::uint32_t bx = 0; bx < grid->width() && till_b == nullptr;
             ++bx) {
            goc::core::Cell* found[2] = {nullptr, nullptr};
            int n = 0;
            for (int sa = 1; sa <= 3; ++sa)
                for (int sb = 1; sb <= 3; ++sb) {
                    goc::core::Cell* c = grid->at_mutable(bx * 5 + sa,
                                                          by * 5 + sb);
                    if (!c || c->type != 3 || c->biz_kind == 0x80) continue;
                    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
                        continue;
                    if (c->runner_gang >= 0 || c->runner_entity != 0 ||
                        c->premises || c->closed_weeks != 0)
                        continue;
                    if (!c->occupied) continue;   // a keeper's counter
                    if (n < 2) found[n++] = c;
                }
            if (n >= 2) { till_a = found[0]; till_b = found[1]; }
        }
    EXPECT(till_a != nullptr && till_b != nullptr);
    if (till_a == nullptr || till_b == nullptr) return;

    // Stage the rackets BEFORE the service primes (the prime pass adopts
    // them without back-barking the racket-flip exchange): a rich till and
    // a till that cannot pay; neutral occupier channels (res 128 < 180).
    for (goc::core::Cell* c : {till_a, till_b}) {
        c->racket_gang = static_cast<std::int8_t>(hg);
        c->racket_level = 2;
        c->occ_hostility[hg] = 0;
        c->occ_fear[hg] = 0;
    }
    till_a->biz_till = 10000;
    till_b->biz_till = 0;
    till_b->biz_backlog = 0;

    // Park the collector on a walkable cell beside the block.
    auto park_near = [&](std::size_t ent, int tc, int tr) {
        for (int r = 1; r <= 5; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (w->movement().walkable(tc + dx, tr + dy)) {
                        all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                        all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                        return true;
                    }
                }
        return false;
    };
    EXPECT(park_near(actor, till_a->fine_col, till_a->fine_row));

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int cx = 0, cy = 0;
        SoundEventService::cell_iso_pos(till_a->fine_col, till_a->fine_row,
                                        cx, cy);
        lis.x = static_cast<float>(cx);
        lis.y = static_cast<float>(cy);
    }
    w->orders().clear(actor);
    (void)svc.update(*w, lis, 0.25);   // prime on the staged state

    // ---- part 1: the collect sweep's exchange line -----------------------
    // RE-PIN (it pinned a paid AND a refused line from one sweep):
    // 0x4CD730 serves the whole inner 3x3 in one pass and voices ONE line
    // after it (@0x4CDD07) - NotPaying when any till came up short, else
    // OkWeak. Sweep 1 (a rich till + a dry till) -> the refused line only;
    // sweep 2 after the dry till is refilled -> the paid line.
    const auto run_sweep = [&](bool& saw_issue, bool& saw_paid,
                               bool& saw_refused) {
        goc::core::Order oc;
        oc.kind = goc::core::OrderKind::CollectProtection;
        oc.dest_col = till_a->fine_col;
        oc.dest_row = till_a->fine_row;
        w->orders().assign(actor, oc);
        for (int t = 0; t < 6000 && w->orders().queue(actor)->has_current();
             ++t) {
            w->debug_run_ticks(1);
            {   // camera tracks the collector (both tills in speech range)
                int ax = 0, ay = 0;
                SoundEventService::entity_iso_pos(all[actor], ax, ay);
                lis.x = static_cast<float>(ax);
                lis.y = static_cast<float>(ay);
            }
            for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
                if (ev.type != AudioEvent::Type::Bark) continue;
                if (ev.bark_id >= 16 && ev.bark_id <= 18) saw_issue = true;
                if (ev.bark_id >= 52 && ev.bark_id <= 55 &&
                    std::strcmp(ev.what, "till paid") == 0)
                    saw_paid = true;
                if (ev.bark_id >= 56 && ev.bark_id <= 59 &&
                    std::strcmp(ev.what, "till refused") == 0)
                    saw_refused = true;
                svc.on_bark_started(0.01);
            }
        }
        EXPECT(!w->orders().queue(actor)->has_current());
    };
    bool saw_collect_issue = false, saw_paid = false, saw_refused = false;
    run_sweep(saw_collect_issue, saw_paid, saw_refused);
    EXPECT(saw_collect_issue);
    EXPECT(!saw_paid);
    EXPECT(saw_refused);
    till_b->biz_till = 10000;
    // Sweep 1 flagged both tills (paid |= 1, refused |= 8); 0x4D8EA0 case 7 takes only a
    // cell with flags & (1|8|2) clear, and with no candidate 0x4CD730 ends unserved. The
    // weekly reset clears the flag word, so the second sweep starts from cleared flags.
    till_a->order_flags = 0;
    till_b->order_flags = 0;
    bool issue2 = false, paid2 = false, refused2 = false;
    run_sweep(issue2, paid2, refused2);
    EXPECT(paid2);
    EXPECT(!refused2);

    // ---- part 2: extort refused -> NotPaying at the business -------------
    goc::core::Cell* biz = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 3 || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises) continue;
        if (c.closed_weeks != 0 || c.racket_gang >= 0) continue;
        biz = &c;
        break;
    }
    EXPECT(biz != nullptr);
    if (biz == nullptr) return;
    biz->occ_hostility[hg] = 255;   // resistance 255 >= intimidation 1 + 108
    biz->occ_fear[hg] = 0;
    all[actor].intimidation = 1;
    EXPECT(park_near(actor, biz->fine_col, biz->fine_row));
    {
        int cx = 0, cy = 0;
        SoundEventService::cell_iso_pos(biz->fine_col, biz->fine_row, cx, cy);
        lis.x = static_cast<float>(cx);
        lis.y = static_cast<float>(cy);
    }
    w->orders().clear(actor);
    goc::core::Order oe;
    oe.kind = goc::core::OrderKind::ExtortBusiness;
    oe.dest_col = biz->fine_col;
    oe.dest_row = biz->fine_row;
    w->orders().assign(actor, oe);
    bool saw_extort_issue = false, saw_extort_fail = false;
    for (int t = 0; t < 3000 && !saw_extort_fail; ++t) {
        w->debug_run_ticks(1);
        {   // camera tracks the perp toward the business
            int ax = 0, ay = 0;
            SoundEventService::entity_iso_pos(all[actor], ax, ay);
            lis.x = static_cast<float>(ax);
            lis.y = static_cast<float>(ay);
        }
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
            if (ev.type != AudioEvent::Type::Bark) continue;
            if (ev.bark_id >= 25 && ev.bark_id <= 28) saw_extort_issue = true;
            if (ev.bark_id >= 56 && ev.bark_id <= 59 &&
                std::strcmp(ev.what, "order fail") == 0)
                saw_extort_fail = true;
            svc.on_bark_started(0.01);
        }
    }
    EXPECT(saw_extort_issue);
    EXPECT(saw_extort_fail);
    EXPECT_EQ(static_cast<int>(biz->racket_gang), -1);   // nothing flipped
    // / 0x6ABEA0 L18: a call is dropped while the speech handle is busy; let the
    // part-2 line finish (the pump frees it) before the next order's opening call.
    for (int t = 0; t < 4; ++t) {
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25))
            if (ev.type == AudioEvent::Type::Bark) svc.on_bark_started(0.01);
    }

    // ---- part 3: (lane ORD7) - the bribe pays its price with no funds test ----
    // 0x4DD6A0 (@0x4DD6FC-@0x4DD71F): on a receptive target +0x514 -= the order's
    // price and +0x500 += it, unconditionally; the -7 belongs to the booking (0x4917D0),
    // not the exec. Was: an exec-time -7 refusal voice for an unaffordable price.
    std::size_t mark = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mark == SIZE_MAX; ++i)
        if (i != actor && all[i].kind == goc::core::EntityKind::Person &&
            all[i].alive && all[i].on_map() && all[i].gang < 0 &&
            !(all[i].raw_tag >= 17 && all[i].raw_tag <= 20))
            mark = i;
    EXPECT(mark != SIZE_MAX);
    if (mark == SIZE_MAX) return;
    all[mark].fine_col = all[actor].fine_col;
    all[mark].fine_row = static_cast<std::uint16_t>(all[actor].fine_row + 1);
    all[mark].stealth = 0;   // receptive: favour 128 + resolve > 0
    {
        int ax = 0, ay = 0;
        SoundEventService::entity_iso_pos(all[actor], ax, ay);
        lis.x = static_cast<float>(ax);
        lis.y = static_cast<float>(ay);
    }
    w->orders().clear(actor);
    goc::core::Order ob;
    ob.kind = goc::core::OrderKind::BribePerson;
    ob.target_index1 = static_cast<std::uint32_t>(mark) + 1;
    ob.money = 10000000;   // unaffordable: retail's exec pays it all the same
    const std::size_t ag = static_cast<std::size_t>(all[actor].gang);
    const std::int64_t paid_before = w->gangs()[ag].ledger.purchases_paid;   // the +0x500 lane
    w->orders().assign(actor, ob);
    bool saw_offer = false, saw_refusal = false, saw_ok_normal = false;
    for (int t = 0; t < 2500 && w->orders().queue(actor)->has_current(); ++t) {
        w->debug_run_ticks(1);
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
            if (ev.type == AudioEvent::Type::Refusal) {
                if (ev.reason == -7) saw_refusal = true;
                EXPECT_EQ(ev.reason, -7);
            } else if (ev.type == AudioEvent::Type::Bark) {
                if (ev.bark_id == 13) saw_offer = true;
                if (ev.bark_id >= 49 && ev.bark_id <= 51 &&
                    std::strcmp(ev.what, "order complete") == 0)
                    saw_ok_normal = true;
                svc.on_bark_started(0.01);
            }
        }
    }
    // A few post-completion frames: the suppressed OkNormal must stay
    // suppressed once the transition lands.
    for (int t = 0; t < 10; ++t) {
        w->debug_run_ticks(1);
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
            if (ev.type == AudioEvent::Type::Bark) {
                if (ev.bark_id >= 49 && ev.bark_id <= 51 &&
                    std::strcmp(ev.what, "order complete") == 0)
                    saw_ok_normal = true;
                svc.on_bark_started(0.01);
            }
        }
    }
    EXPECT(saw_offer);        // the pipe streamed (positive control)
    EXPECT(!saw_refusal);     // no exec-time -7 (0x4DD6A0 has no funds test)
    EXPECT_EQ(w->gangs()[ag].ledger.purchases_paid - paid_before, 10000000);   // paid
    EXPECT(saw_ok_normal);    // the success line (0x4D0060's OkNormal 49..51) plays
}

GOC_TEST(audio_bomb_bark_public_private_split) {
    // (0x4D2950 decompiled — rows 36..38/40 closed):
    // the bomb barks split on the order's bit2 machine. THROW
    // (kOrderAreaSmall): PrivBomb 36..38 at the release (@0x4D2D28
    // rand%3+36), PrivFail 40 on the gate fail (@0x4D2DAC). PLANT: PubBomb
    // 32..35 (@0x4D30C5), PubFail 39 (@0x4D31C0). Drive a THROW bomb to
    // completion and pin the private family (and that the public one
    // stays silent).
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    EXPECT(hg >= 0);
    std::size_t actor = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && actor == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == hg && all[i].raw_tag == 29)
            actor = i;
    EXPECT(actor != SIZE_MAX);
    if (hg < 0 || actor == SIZE_MAX) return;

    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* target = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.works_weeks > 0) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    bool placed = false;
    for (int r = 1; r <= 5 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (w->movement().walkable(target->fine_col + dx,
                                           target->fine_row + dy)) {
                    all[actor].fine_col =
                        static_cast<std::uint16_t>(target->fine_col + dx);
                    all[actor].fine_row =
                        static_cast<std::uint16_t>(target->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690); slot 4 was the recode's, which no retail word fills.
    const_cast<std::int32_t*>(w->armory(static_cast<std::size_t>(hg)))[goc::core::World::kArmoryBomb] = 2;

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int cx = 0, cy = 0;
        SoundEventService::cell_iso_pos(target->fine_col, target->fine_row,
                                        cx, cy);
        lis.x = static_cast<float>(cx);
        lis.y = static_cast<float>(cy);
    }
    w->orders().clear(actor);
    (void)svc.update(*w, lis, 0.25);   // prime

    goc::core::Order o;
    o.kind = goc::core::OrderKind::BombBusiness;
    o.dest_col = target->fine_col;
    o.dest_row = target->fine_row;
    o.flags |= goc::core::kOrderAreaSmall;   // bit2 = the THROW machine
    w->orders().assign(actor, o);
    bool saw_priv = false, saw_pub = false;
    for (int t = 0; t < 6000 && !saw_priv; ++t) {
        w->debug_run_ticks(1);
        {
            int ax = 0, ay = 0;
            SoundEventService::entity_iso_pos(all[actor], ax, ay);
            lis.x = static_cast<float>(ax);
            lis.y = static_cast<float>(ay);
        }
        for (const AudioEvent& ev : svc.update(*w, lis, 0.25)) {
            if (ev.type != AudioEvent::Type::Bark) continue;
            if (std::strcmp(ev.what, "order complete") != 0) continue;
            if (ev.bark_id >= 36 && ev.bark_id <= 38) saw_priv = true;
            if (ev.bark_id >= 32 && ev.bark_id <= 35) saw_pub = true;
            svc.on_bark_started(0.01);
        }
    }
    std::printf("  throw-bomb completion: priv=%d pub=%d\n",
                saw_priv ? 1 : 0, saw_pub ? 1 : 0);
    EXPECT(saw_priv);
    EXPECT(!saw_pub);
}

GOC_TEST(audio_doppler_and_iso_anchor_math) {
    // Doppler (0x6AABD0 step 2): d = (dist - prev) * dopplerByte clamped
    // +-400; freq = 22050 + ((dist * d) >> 12).
    {
        const int dop = 40;                        // def 0/2's doppler byte
        const int prev = 500, dist = 510;          // receding 10 px
        const int d = std::min(400, std::max(-400, (dist - prev) * dop));
        EXPECT_EQ(d, 400);                         // 10*40 clamps at +400
        const int freq = 22050 + ((dist * d) >> 12);
        EXPECT_EQ(freq, 22050 + ((510 * 400) >> 12));
        EXPECT(freq > 22050 && freq < 22150);
    }
    // Entity anchor matches the renderer's person-anchor formula.
    goc::core::Entity e;
    e.fine_col = 10;
    e.fine_row = 14;
    e.sub_x = 5;
    e.sub_y = 7;
    int x = 0, y = 0;
    SoundEventService::entity_iso_pos(e, x, y);
    const int a3 = 3 * (10 + 14);
    const int a4 = (3 * (14 - 10) + 1) / 2;
    EXPECT_EQ(x, 32 * a3 + 5 + 7);
    EXPECT_EQ(y, 32 * (a4 - 2) + ((7 - 5) >> 1) + 53 - 16 * (a3 & 1));
    int cx = 0, cy = 0;
    SoundEventService::cell_iso_pos(10, 14, cx, cy);
    EXPECT_EQ(cx, 32 * a3 + 48);
    EXPECT_EQ(cy, 32 * a4 + 16);
}

// ===========================================================================
// ambient beds - the AmbientDef consumer. Retail model per the corpus
// adjudication (sound_events.cpp note): city-global beds, each re-firing its
// clip as a plain one-shot every base + rand()%mod ms at a freshly rolled
// volume ([min,max) linear units -> Log.dat) and stereo pan (DirectSound
// centibels, applied verbatim); equal bounds hold the initial value; no zone
// keying, no camera coupling, no day cycle; pause holds the bed clock.

namespace {

// Synthetic Sound.dat image via the real parse path: n_clips 36-byte rows
// tiling 1000-byte PCM runs, then the given 60-byte ambient defs.
std::vector<std::uint8_t> synth_sound_dat_with_ambients(
    std::uint32_t n_clips,
    const std::vector<std::array<std::int32_t, 15>>& defs) {
    const std::size_t base = 0x34;
    const std::size_t pos_base = base + 36ull * n_clips;
    const std::size_t data_start = pos_base + 60ull * defs.size();
    const std::uint32_t clip_len = 1000;
    std::vector<std::uint8_t> b(data_start + n_clips * clip_len, 0);
    const std::uint32_t n_pos = static_cast<std::uint32_t>(defs.size());
    std::memcpy(b.data() + 0x20, &n_clips, 4);
    std::memcpy(b.data() + 0x30, &n_pos, 4);
    for (std::uint32_t i = 0; i < n_clips; ++i) {
        const std::size_t rec = base + 36ull * i;
        const std::uint32_t off =
            static_cast<std::uint32_t>(data_start + i * clip_len);
        std::memcpy(b.data() + rec + 0, &off, 4);
        std::memcpy(b.data() + rec + 4, &clip_len, 4);
        std::memcpy(b.data() + rec + 8, &i, 4);
    }
    for (std::size_t i = 0; i < defs.size(); ++i)
        std::memcpy(b.data() + pos_base + 60 * i, defs[i].data(), 60);
    return b;
}

// One update pass; returns the "ambient bed" events only.
std::vector<AudioEvent> pump_ambient(SoundEventService& svc,
                                     goc::core::World& w,
                                     const SoundListener& lis, double dt) {
    std::vector<AudioEvent> beds;
    for (AudioEvent& ev : svc.update(w, lis, dt))
        if (ev.type == AudioEvent::Type::Clip &&
            std::strcmp(ev.what, "ambient bed") == 0)
            beds.push_back(std::move(ev));
    return beds;
}

}  // namespace

GOC_TEST(audio_ambient_defs_decode_real_install) {
    // The shipped table pins the decode accessors: two defs binding clip
    // rows 7/8, volume roll [100,1500), pitch pinned 22050, pan roll
    // [-10000,10000) / [-1000,10000), re-fire 5000 + rand%10000 ms; both
    // bound rows are valid non-looping clips (loop byte +0x0E == 0).
    const fs::path dat_path =
        fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat";
    std::error_code ec;
    if (!fs::exists(dat_path, ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto dat = goc::assets::SoundDat::load(dat_path.string());
    EXPECT(dat.has_value());
    if (!dat) return;
    EXPECT_EQ(dat->ambients().size(), static_cast<std::size_t>(2));
    if (dat->ambients().size() != 2) return;
    const int expect_clip[2] = {7, 8};
    const int expect_pan_min[2] = {-10000, -1000};
    for (int i = 0; i < 2; ++i) {
        const goc::assets::AmbientDef& d =
            dat->ambients()[static_cast<std::size_t>(i)];
        EXPECT_EQ(d.clip_index(), expect_clip[i]);
        EXPECT_EQ(d.flag(), 10);
        EXPECT_EQ(d.vol_roll_min(), 100);
        EXPECT_EQ(d.vol_roll_max(), 1500);
        EXPECT_EQ(d.pitch_roll_min(), 22050);
        EXPECT_EQ(d.pitch_roll_max(), 22050);
        EXPECT_EQ(d.pan_roll_min(), expect_pan_min[i]);
        EXPECT_EQ(d.pan_roll_max(), 10000);
        EXPECT_EQ(d.refire_base_ms(), 5000);
        EXPECT_EQ(d.refire_rand_ms(), 10000);
        // The dormant drift block: steps + flip periods all zero.
        for (int f = 7; f <= 12; ++f)
            EXPECT_EQ(d.raw[static_cast<std::size_t>(f)], 0);
        EXPECT(dat->valid_clip(static_cast<std::size_t>(d.clip_index())));
        const goc::assets::SoundClip& c =
            dat->clip(static_cast<std::size_t>(d.clip_index()));
        EXPECT_EQ((c.flags >> 16) & 0xFFu, 0u);   // +0x0E loop byte clear
        EXPECT(!c.pcm.empty());
    }
}

GOC_TEST(audio_ambient_bed_schedule_and_rolls) {
    // Bed A: stock-shaped rolls on a fast cadence (300 + rand%200 ms);
    // bed B: equal vol/pan bounds (hold 700 / centre) every exactly 500 ms.
    const auto img = synth_sound_dat_with_ambients(
        2, {{{0 | (10 << 16), 100, 1500, 22050, 22050, -10000, 10000, 0, 0, 0,
              0, 0, 0, 300, 200}},
            {{1, 700, 700, 22050, 22050, 0, 0, 0, 0, 0, 0, 0, 0, 500, 1}}});
    auto dat = goc::assets::SoundDat::parse(img);
    EXPECT(dat.has_value());
    if (!dat) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    goc::core::World w;
    SoundListener lis;

    // First unpaused update fires both beds (retail: the initial deadline
    // is far in the past at load, so the hum starts immediately).
    auto first = pump_ambient(svc, w, lis, 0.05);
    EXPECT_EQ(first.size(), static_cast<std::size_t>(2));

    const PanCurve curve = PanCurve::synthetic();
    const float gain_lo = curve.vol_gain(100);
    const float gain_hi = curve.vol_gain(1499);
    const float gain_b = curve.vol_gain(700);
    std::vector<double> fires_a, fires_b;
    double clock = 0.05;
    for (int t = 0; t < 200; ++t) {   // 10 s at 50 ms steps
        clock += 0.05;
        for (const AudioEvent& ev : pump_ambient(svc, w, lis, 0.05)) {
            EXPECT(ev.left >= 0.0f && ev.right >= 0.0f);
            const float peak = std::max(ev.left, ev.right);
            if (ev.sample == 0) {
                fires_a.push_back(clock);
                // One channel always carries the full rolled gain
                // (pan_gains keeps the loud side at 1.0), and the roll
                // stays inside the def's volume bounds.
                EXPECT(peak >= gain_lo - 1e-6f && peak <= gain_hi + 1e-6f);
            } else if (ev.sample == 1) {
                fires_b.push_back(clock);
                // Equal bounds: volume held at 700, pan at centre.
                EXPECT(std::fabs(ev.left - gain_b) < 1e-6f);
                EXPECT(std::fabs(ev.right - gain_b) < 1e-6f);
            }
        }
    }
    // Cadences: A ∈ [0.3, 0.5) s -> 20..33 re-fires in 10 s; B every 0.5 s
    // -> ~20. Intervals stay inside the def windows (50 ms step quantum).
    EXPECT(fires_a.size() >= 18 && fires_a.size() <= 34);
    EXPECT(fires_b.size() >= 18 && fires_b.size() <= 21);
    for (std::size_t i = 1; i < fires_a.size(); ++i) {
        const double gap = fires_a[i] - fires_a[i - 1];
        EXPECT(gap >= 0.3 - 1e-9 && gap <= 0.5 + 0.05 + 1e-9);
    }
    for (std::size_t i = 1; i < fires_b.size(); ++i) {
        const double gap = fires_b[i] - fires_b[i - 1];
        EXPECT(gap >= 0.5 - 1e-9 && gap <= 0.5 + 0.05 + 1e-9);
    }

    // RE-PIN (0x709380, 0x6A89D0 class-0x25 arm): the GetTickCount clock
    // runs through the pause, but every paused frame is the stop-all and no master update, so no bed
    // fires; the first unpaused frame rebuilds and each bed whose absolute deadline elapsed fires
    // ONCE on that frame (then re-arms from `now`) - was: the clock froze, no fire for 0.6 s.
    lis.paused = true;
    for (int t = 0; t < 100; ++t)
        EXPECT(pump_ambient(svc, w, lis, 0.05).empty());
    lis.paused = false;
    EXPECT_EQ(pump_ambient(svc, w, lis, 0.05).size(), static_cast<std::size_t>(2));
    std::size_t resumed = 0;
    for (int t = 0; t < 11; ++t)   // the next 0.55 s: the fast cadences re-fire at most once each
        resumed += pump_ambient(svc, w, lis, 0.05).size();
    EXPECT(resumed <= 4);
}

GOC_TEST(audio_ambient_bed_determinism_and_spin_guard) {
    // Presentation-only determinism: two services over the same def table
    // and pump sequence produce identical fire sequences (the dedicated
    // bed RNG; nothing reads or perturbs sim state).
    const auto img = synth_sound_dat_with_ambients(
        3, {{{0 | (10 << 16), 100, 1500, 22050, 22050, -10000, 10000, 0, 0, 0,
              0, 0, 0, 300, 200}},
            {{1, 700, 700, 22050, 22050, -1000, 10000, 0, 0, 0, 0, 0, 0, 400,
              300}},
            // Corrupt cadence (base 0, mod 0): the 100 ms hygiene floor
            // must keep this from re-firing every frame.
            {{2, 100, 100, 22050, 22050, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}});
    auto dat = goc::assets::SoundDat::parse(img);
    EXPECT(dat.has_value());
    if (!dat) return;
    SoundEventService a, b;
    a.set_pan_curve(PanCurve::synthetic());
    b.set_pan_curve(PanCurve::synthetic());
    a.set_sound_dat(&*dat);
    b.set_sound_dat(&*dat);
    goc::core::World wa, wb;
    SoundListener lis;
    std::size_t spin_fires = 0;
    for (int t = 0; t < 100; ++t) {   // 5 s at 50 ms steps
        auto ea = pump_ambient(a, wa, lis, 0.05);
        auto eb = pump_ambient(b, wb, lis, 0.05);
        EXPECT_EQ(ea.size(), eb.size());
        for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
            EXPECT_EQ(ea[i].sample, eb[i].sample);
            EXPECT(ea[i].left == eb[i].left && ea[i].right == eb[i].right);
        }
        for (const AudioEvent& ev : ea)
            if (ev.sample == 2) ++spin_fires;
    }
    // 5 s / 100 ms floor = 50 fires max (+1 for the boot fire).
    EXPECT(spin_fires >= 2 && spin_fires <= 51);
}

GOC_TEST(audio_detonation_blast_clips) {
    // (rows; Cell_OnViolenceEvent
    // 0x524820): bomb (fireKind 1) and molotov (2) blasts play def 46
    // through Sound_PlaySample46At 0x6ABC40(96x, 96y, 10000). RE-PIN
    // (0x6ABC40 -> thunk 0x405402 -> 0x6AB6B0: the 4th arg lands in a6, and
    // 0x6AB6B0 stores GetTickCount() + a6 at +36): 10000 is the command's
    // DURATION in ms, not a radius. Def 46 (a loop in Sound.dat: priority 3,
    // 1070 px) loops for 10 s as a command node and is heard only within its
    // own 1070 px - was: a one-shot heard across town. The torch/incendiary
    // (fireKind 3) plays
    // def 74 through Sound_PlaySample74At 0x6ABBE0 (its own 10700 px def
    // row). The service drains FireSystem's detonation feed — one
    // row per applied violence event (tick's kind map: bomb 3 -> event 1,
    // molotov 0 -> 2, incendiary 1 -> 3; scatter bomblets kind 2 never
    // strike and stay silent).
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    const fs::path sdat = fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat";
    if (!fs::exists(scene, ec) || !fs::exists(sdat, ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto dat = goc::assets::SoundDat::load(sdat.string());
    EXPECT(dat.has_value());
    if (!dat) return;
    // The identified def rows: 46 = 4000/1070/535 (the
    // 0x6ABC40 blast), 74 = 4999/10700/5350 (the 0x6ABBE0 torch).
    EXPECT_EQ(dat->clip(46).base_vol, 4000);
    EXPECT_EQ(dat->clip(46).max_dist, 1070);
    EXPECT_EQ(dat->clip(74).base_vol, 4999);
    EXPECT_EQ(dat->clip(74).max_dist, 10700);

    // Any business master is a bombable venue.
    const goc::core::Cell* venue = nullptr;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF) {
            venue = &c;
            break;
        }
    EXPECT(venue != nullptr);
    if (venue == nullptr) return;

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    svc.set_sound_dat(&*dat);
    // Listener ~500 px from the venue: inside def 46's own 1070 px cull.
    SoundListener lis;
    int vx = 0, vy = 0;
    SoundEventService::cell_iso_pos(venue->fine_col, venue->fine_row, vx, vy);
    lis.x = static_cast<float>(vx + 350);
    lis.y = static_cast<float>(vy + 350);
    const int dist = static_cast<int>(std::sqrt(
        std::pow(lis.x - static_cast<float>(vx), 2.0f) +
        std::pow(lis.y - static_cast<float>(vy), 2.0f)));
    EXPECT(dist > 400 && dist < 1070);

    goc::core::Msvc1998Rng prng{0xBADD1CEu};
    (void)svc.update(*w, lis, 0.25);   // prime (adopts the empty list)

    auto run_until_blast = [&](int expect_sample, const char* expect_what) {
        bool saw = false;
        for (int t = 0; t < 400 && !saw; ++t) {
            w->debug_run_ticks(1);
            const auto evs = svc.update(*w, lis, 0.05);
            if (expect_sample == 46)   // a looping command voice (0x40000000 | serial)
                for (const LoopWant& lw : svc.loops())
                    if (lw.sample == 46 && (lw.entity & 0xE0000000u) == 0x40000000u &&
                        (lw.left > 0.0f || lw.right > 0.0f))
                        saw = true;
            for (const AudioEvent& ev : evs) {
                if (ev.type == AudioEvent::Type::Clip &&
                    ev.sample == expect_sample &&
                    std::strcmp(ev.what, expect_what) == 0) {
                    saw = true;
                    EXPECT(ev.left > 0.0f || ev.right > 0.0f);
                    EXPECT_EQ(ev.ex, vx);
                    EXPECT_EQ(ev.ey, vy);
                }
            }
        }
        return saw;
    };

    // Planted bomb (kind 3 -> fireKind 1): def 46 at the venue.
    w->fire().spawn_projectile(3, venue->fine_col, venue->fine_row, 0, prng);
    EXPECT(run_until_blast(46, "bomb blast"));
    // Molotov (kind 0 -> fireKind 2): def 46 again.
    w->fire().spawn_projectile(0, venue->fine_col, venue->fine_row, 0, prng);
    EXPECT(run_until_blast(46, "molotov blast"));
    // Incendiary (kind 1 -> fireKind 3 torch): def 74.
    w->fire().spawn_projectile(1, venue->fine_col, venue->fine_row, 0, prng);
    EXPECT(run_until_blast(74, "torch fire"));

    // A torch heard from across the city: def 74's own row reaches 10700.
    // Beyond it, the blast is culled (0x6A99B0 returns -1, never played).
    lis.x = static_cast<float>(vx + 11000);
    lis.y = static_cast<float>(vy);
    (void)svc.update(*w, lis, 0.05);
    w->fire().spawn_projectile(1, venue->fine_col, venue->fine_row, 0, prng);
    bool heard_beyond = false;
    for (int t = 0; t < 400; ++t) {
        w->debug_run_ticks(1);
        for (const AudioEvent& ev : svc.update(*w, lis, 0.05))
            if (ev.type == AudioEvent::Type::Clip && ev.sample == 74)
                heard_beyond = true;
    }
    EXPECT(!heard_beyond);
}

namespace {
std::unique_ptr<goc::core::World> scene1_world() {
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) return nullptr;
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}
}  // namespace

GOC_TEST(audio_rnd4_flying_projectile_blasts_once_on_impact) {
    // A THROWN bomb crosses several cells before it strikes. The old
    // observer matched projectiles by their cell, so every cell change read
    // as a detonation; the feed plays exactly one blast, at the struck cell,
    // on the impact tick — and an unarmed throw strikes nothing (silent).
    auto w = scene1_world();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::Cell* venue = nullptr;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.type >= 1 && c.type <= 11 &&
            c.fine_col >= 6) {
            venue = &c;
            break;
        }
    EXPECT(venue != nullptr);
    if (venue == nullptr) return;
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    int vx = 0, vy = 0;
    SoundEventService::cell_iso_pos(venue->fine_col, venue->fine_row, vx, vy);
    lis.x = static_cast<float>(vx);
    lis.y = static_cast<float>(vy);
    (void)svc.update(*w, lis, 0.25);   // prime
    const auto throw_at = [&](bool armed) {
        w->fire().spawn_thrown_projectile(
            3, static_cast<std::uint16_t>(venue->fine_col - 5),
            venue->fine_row, 48, 48, venue->fine_col, venue->fine_row, 48, 48,
            0, armed);
    };
    std::set<std::uint32_t> seen_cmds;
    const auto count_blasts = [&](int ticks, int& cells_seen) {
        int blasts = 0;
        std::uint16_t last_col = 0xFFFF;
        cells_seen = 0;
        for (int t = 0; t < ticks; ++t) {
            w->debug_run_ticks(1);
            if (!w->fire().projectiles().empty() &&
                w->fire().projectiles()[0].col != last_col) {
                last_col = w->fire().projectiles()[0].col;
                ++cells_seen;
            }
            (void)svc.update(*w, lis, 0.05);
            // RE-PIN (0x6ABC40 / 0x6AB6B0): the bomb blast is a looping command voice
            // (def 46), so one blast = one new command key on the loop list, not a Clip.
            for (const LoopWant& lw : svc.loops())
                if (lw.sample == 46 && (lw.entity & 0xE0000000u) == 0x40000000u &&
                    seen_cmds.insert(lw.entity).second)
                    ++blasts;
        }
        return blasts;
    };
    int cells = 0;
    throw_at(true);
    EXPECT_EQ(count_blasts(80, cells), 1);
    std::printf("  armed throw: crossed %d cells, one blast\n", cells);
    EXPECT(cells >= 4);
    EXPECT(w->fire().projectiles().empty());
    throw_at(false);
    EXPECT_EQ(count_blasts(80, cells), 0);
    EXPECT(w->fire().projectiles().empty());
}

GOC_TEST(audio_aud1_one_gunshot_per_released_shot) {
    // (the 0x6A89D0 latch-bit model): gunfire is one
    // one-shot per shot the resolver RELEASES. Two identical worlds run the
    // same armed standoff tick for tick: world B drains the OrderSystem's
    // released-shot feed directly (the count N), world A runs the sound
    // service — which must play exactly N "weapon shot" clips, each at the
    // shooter, each the weapon row of his class (a pistol is def 45).
    auto wa = scene1_world();
    auto wb = scene1_world();
    if (!wa || !wb) { std::printf("  (skipped: no install)\n"); return; }
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    auto combat = goc::data::HitDamageTables::load_from_dir(dd);
    EXPECT(combat.has_value());
    if (!combat) return;
    wa->set_combat_tables(&*combat);
    wb->set_combat_tables(&*combat);
    // Two adjacent open street cells (LOS needs open ground at both ends).
    int sc = -1, sr = -1;
    for (const goc::core::Cell& c : wa->grid()->cells()) {
        if (c.type != 0 || !wa->movement().walkable(c.fine_col, c.fine_row))
            continue;
        const goc::core::Cell* e = wa->grid()->at(c.fine_col + 1u, c.fine_row);
        if (!e || e->type != 0 ||
            !wa->movement().walkable(c.fine_col + 1, c.fine_row))
            continue;
        sc = c.fine_col;
        sr = c.fine_row;
        break;
    }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    std::size_t shooter = SIZE_MAX, victim = SIZE_MAX;
    const auto& ents = wa->entities().all();
    for (std::size_t i = 0; i < ents.size(); ++i) {
        const goc::core::Entity& e = ents[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map())
            continue;
        if (shooter == SIZE_MAX && e.gang >= 0 && e.raw_tag >= 26 &&
            e.raw_tag <= 31)
            shooter = i;
        else if (victim == SIZE_MAX && e.gang < 0 && e.raw_tag == 16)
            victim = i;
    }
    EXPECT(shooter != SIZE_MAX && victim != SIZE_MAX);
    if (shooter == SIZE_MAX || victim == SIZE_MAX) return;
    for (goc::core::World* w : {wa.get(), wb.get()}) {
        EXPECT(goctest::link_test_man(*w, shooter));
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        all[shooter].fine_col = static_cast<std::uint16_t>(sc);
        all[shooter].fine_row = static_cast<std::uint16_t>(sr);
        all[shooter].sub_x = 48;
        all[shooter].sub_y = 48;
        // Re-pin: a Kill without a gun becomes an Assault (0x4D6E40
        // ph0); the shooter carries a pistol (+0xC4 = 9) as a dispatched
        // member would (0x6DBFE0 arming).
        all[shooter].weapon = 9;
        all[victim].fine_col = static_cast<std::uint16_t>(sc + 1);
        all[victim].fine_row = static_cast<std::uint16_t>(sr);
        all[victim].sub_x = 48;
        all[victim].sub_y = 48;
        w->orders().clear(shooter);
        w->orders().clear(victim);
    }
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    int ex = 0, ey = 0;
    SoundEventService::entity_iso_pos(wa->entities().all()[shooter], ex, ey);
    lis.x = static_cast<float>(ex);
    lis.y = static_cast<float>(ey);
    lis.speed_mult = 1;
    (void)svc.update(*wa, lis, 0.25);   // prime
    (void)wb->orders().take_released_shots();
    // "None from the old timer": the order held for many frames with NO
    // sim tick releases nothing and plays nothing.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    o.dest_col = static_cast<std::uint16_t>(sc + 1);
    o.dest_row = static_cast<std::uint16_t>(sr);
    wa->orders().assign(shooter, o);
    wb->orders().assign(shooter, o);
    int idle_shots = 0;
    for (int t = 0; t < 40; ++t)
        for (const AudioEvent& ev : svc.update(*wa, lis, 0.25))
            if (ev.type == AudioEvent::Type::Clip &&
                std::strcmp(ev.what, "weapon shot") == 0)
                ++idle_shots;
    EXPECT_EQ(idle_shots, 0);
    // The standoff: N releases -> N one-shots, frame by frame.
    int released = 0, played = 0, mismatched_frames = 0;
    for (int t = 0; t < 120; ++t) {
        wa->debug_run_ticks(1);
        wb->debug_run_ticks(1);
        int rel_now = 0;
        for (const goc::core::ShotRelease& r : wb->orders().take_released_shots()) {
            EXPECT_EQ(r.shooter_index, static_cast<std::uint32_t>(shooter));
            ++rel_now;
        }
        int play_now = 0;
        for (const AudioEvent& ev : svc.update(*wa, lis, 0.05)) {
            if (ev.type != AudioEvent::Type::Clip ||
                std::strcmp(ev.what, "weapon shot") != 0)
                continue;
            ++play_now;
            // RE-PIN (0x6A89D0; is the dying cry): a released shot plays
            // ONLY its weapon row - a gang pistol (set 9) is def 45 - never a 51..58 base pick (that
            // was the victim's cry, misread as the shooter's gunshot).
            EXPECT_EQ(ev.sample, 45);
            EXPECT(ev.combat);
        }
        // RE-PIN (0x6A89D0): the weapon row takes the
        // person's pending sound-event count down only when its request succeeds, and the slot
        // refuses while its voice plays (0x6AB330) - so a shot released while the
        // previous clip still sounds waits, and no two start together. Was: one clip per release
        // in the same frame.
        if (play_now > 1) ++mismatched_frames;
        released += rel_now;
        played += play_now;
    }
    // The count drains with the slot: run out the last clip with no new tick.
    for (int t = 0; t < 40; ++t)
        for (const AudioEvent& ev : svc.update(*wa, lis, 0.05))
            if (ev.type == AudioEvent::Type::Clip && std::strcmp(ev.what, "weapon shot") == 0)
                ++played;
    std::printf("  standoff: %d released shots, %d one-shots\n", released, played);
    EXPECT(released > 0);
    EXPECT(played <= released);
    EXPECT(played >= released - 1);   // none lost: at most the newest still waits on its action
    EXPECT_EQ(mismatched_frames, 0);
}

GOC_TEST(audio_construction_timer_702470_plays_the_fifteen_handles) {
    // ConstructionSounds_Load 0x702270 loads the five raws
    // (Bulldozer / Saw / Hammering / Excavator / Jackhammer) and two copies of each, 15
    // handles; its 1000 ms timer 0x7023F0 runs 0x702470: per handle, rand() & 7 >= 3 and not
    // playing (0x733BB0) -> volume -(rand() & 0x1FFF), pan (rand() & 0x3FFF) - 0x2000, one
    // Play. No site, no position, no game state (the old positional loops at works_state-4
    // cells were the recode's).
    for (int i = 0; i < kConstructionRawCount; ++i) {
        const std::string rel = construction_raw_rel(i);
        EXPECT(!rel.empty());
    }
    EXPECT(construction_raw_rel(0) == "Sound/Bulldozer.raw");
    EXPECT(construction_raw_rel(1) == "Sound/Saw.raw");
    EXPECT(construction_raw_rel(2) == "Sound/Hammering.raw");
    EXPECT(construction_raw_rel(3) == "Sound/Excavator.raw");
    EXPECT(construction_raw_rel(4) == "Sound/Jackhammer.raw");
    EXPECT(construction_raw_rel(5).empty());
    EXPECT(is_construction_sample(kSampleConstructionBase));
    EXPECT(!is_construction_sample(74));

    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    for (int i = 0; i < kConstructionRawCount; ++i) {
        const fs::path p = fs::path(GOC_GAME_ROOT) / "Sound" /
                           fs::path(construction_raw_rel(i)).filename();
        EXPECT(fs::exists(p, ec));
    }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    std::vector<int> busy(SoundEventService::kConstructionHandles, 0);
    svc.set_instance_probe([&busy](int, int inst) {
        return inst >= 0 && inst < static_cast<int>(busy.size()) && busy[inst] != 0;
    });
    SoundListener lis;
    const auto build_events = [](const std::vector<AudioEvent>& v) {
        std::vector<AudioEvent> out;
        for (const AudioEvent& e : v)
            if (e.type == AudioEvent::Type::Clip && is_construction_sample(e.sample))
                out.push_back(e);
        return out;
    };
    // Before the first second: nothing.
    EXPECT(build_events(svc.update(*w, lis, 0.5)).empty());
    // The first tick: each handle at most once, raw k for k < 5, else (k - 5) / 2; a volume at
    // or under 0 dB; about 5 / 8 of the 15 fire.
    int fired = 0;
    for (int t = 0; t < 40; ++t) {
        const auto ev = build_events(svc.update(*w, lis, 1.0));
        std::vector<int> seen(SoundEventService::kConstructionHandles, 0);
        for (const AudioEvent& e : ev) {
            EXPECT(e.inst >= 0 && e.inst < SoundEventService::kConstructionHandles);
            if (e.inst < 0 || e.inst >= SoundEventService::kConstructionHandles) continue;
            EXPECT_EQ(seen[e.inst]++, 0);
            const int raw_k = e.inst < 5 ? e.inst : (e.inst - 5) / 2;
            EXPECT_EQ(e.sample, kSampleConstructionBase + raw_k);
            EXPECT(e.left <= 1.0f && e.right <= 1.0f);   // attenuation only
        }
        fired += static_cast<int>(ev.size());
    }
    std::printf("  40 ticks: %d plays (5/8 of 600 = 375)\n", fired);
    EXPECT(fired > 300 && fired < 450);
    // A playing handle is skipped (0x733BB0).
    std::fill(busy.begin(), busy.end(), 1);
    for (int t = 0; t < 5; ++t) EXPECT(build_events(svc.update(*w, lis, 1.0)).empty());
    // No looping site voices any more.
    for (const LoopWant& lw : svc.loops()) EXPECT(!is_construction_sample(lw.sample));
}

GOC_TEST(audio_assault_resolution_voices) {
    // (rows): OnAssaultResolved 0x682980 - the
    // victim's line at the end of an assault mission. Survived ->
    // Man/WomanAssault at the victim in the victim's identity-bit voice;
    // killed (retail mask desc[0x24] & 0x38000000 = any death during the
    // mission) -> Man/WomanKillAssault REPLACING the generic death line
    // (the 068xxxx handlers are per-mission-class virtuals). GU2 re-pin (the user's ruling 2026-12-03): the
    // exe's own Women* literals (@0x7BA9D0 / @0x7BAA08), silent on the stock install as in the original.
    EXPECT(assault_rel_path(false, false) == "Samples/ManAssault.wav");
    EXPECT(assault_rel_path(true, false) == "Samples/WomenAssault.wav");
    EXPECT(assault_rel_path(false, true) == "Samples/ManKillAssault.wav");
    EXPECT(assault_rel_path(true, true) == "Samples/WomenKillAssault.wav");

    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    // The shipped rip carries Man* and Woman*; the exe's Women* names are not shipped (GU2: silent).
    for (const char* n : {"ManAssault.wav", "WomanAssault.wav",
                          "ManKillAssault.wav", "WomanKillAssault.wav"})
        EXPECT(fs::exists(fs::path(GOC_GAME_ROOT) / "Samples" / n, ec));
    for (const char* n : {"WomenAssault.wav", "WomenKillAssault.wav", "WomenDie.wav"})
        EXPECT(!fs::exists(fs::path(GOC_GAME_ROOT) / "Samples" / n, ec));
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // The assaulter (gang person) and two civilian victims with authored
    // identity bits (Entity::gender): female survivor, male casualty.
    std::size_t perp = SIZE_MAX, vic_a = SIZE_MAX, vic_b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive ||
            !all[i].on_map())
            continue;
        if (all[i].gang >= 0) {
            if (perp == SIZE_MAX) perp = i;
        } else if (!(all[i].raw_tag >= 17 && all[i].raw_tag <= 20)) {
            if (vic_a == SIZE_MAX) vic_a = i;
            else if (vic_b == SIZE_MAX) vic_b = i;
        }
    }
    EXPECT(perp != SIZE_MAX && vic_a != SIZE_MAX && vic_b != SIZE_MAX);
    if (perp == SIZE_MAX || vic_a == SIZE_MAX || vic_b == SIZE_MAX) return;
    all[vic_a].gender = 2;   // authored female
    all[vic_b].gender = 1;   // authored male
    for (std::size_t v : {vic_a, vic_b}) {
        all[v].fine_col = all[perp].fine_col;
        all[v].fine_row = static_cast<std::uint16_t>(all[perp].fine_row + 1);
    }

    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    SoundListener lis;
    {
        int px = 0, py = 0;
        SoundEventService::entity_iso_pos(all[perp], px, py);
        lis.x = static_cast<float>(px);
        lis.y = static_cast<float>(py);
    }
    w->orders().clear(perp);
    (void)svc.update(*w, lis, 0.25);   // prime

    // RE-PIN (0x682980 is cmd23, the prisoner screen's beating; the street AssaultPerson
    // executor 0x4D6060 plays no voice, and every Man/Women* string user is a management-book
    // handler: 0x680810 / 0x67C7B0 / 0x67CED0 / 0x682290 / 0x682BB0 / 0x682980): a street assault
    // resolving, a victim dying under it and a plain death sound NO loose voice - was: positional
    // Man/Women Assault / KillAssault / Die lines. The book voice itself is pinned in
    // test_lane_w51l35.cpp (kill_member, set_prisoner_action).
    auto frame_events = [&]() { return svc.update(*w, lis, 0.25); };
    auto any_voice = [](const std::vector<AudioEvent>& v) {
        for (const AudioEvent& ev : v)
            if (ev.type == AudioEvent::Type::BookVoice) return true;
        return false;
    };
    goc::core::Order oa;
    oa.kind = goc::core::OrderKind::AssaultPerson;
    oa.target_index1 = static_cast<std::uint32_t>(vic_a) + 1;
    oa.dest_col = all[vic_a].fine_col;
    oa.dest_row = all[vic_a].fine_row;
    w->orders().assign(perp, oa);
    (void)svc.update(*w, lis, 0.25);   // the snap adopts the assault
    w->orders().clear(perp);           // resolution (executor pop analog)
    EXPECT(!any_voice(frame_events()));   // survived branch: silent

    goc::core::Order ob;
    ob.kind = goc::core::OrderKind::AssaultPerson;
    ob.target_index1 = static_cast<std::uint32_t>(vic_b) + 1;
    ob.dest_col = all[vic_b].fine_col;
    ob.dest_row = all[vic_b].fine_row;
    w->orders().assign(perp, ob);
    (void)svc.update(*w, lis, 0.25);
    all[vic_b].alive = false;   // a death during the mission, plus the order pop on the same tick
    all[vic_b].falling = true;
    all[vic_b].frame = 0;
    w->orders().clear(perp);
    bool cry = false;
    const auto killed = frame_events();
    EXPECT(!any_voice(killed));
    for (const AudioEvent& ev : killed) {
        EXPECT(std::strcmp(ev.what, "death scream") != 0);
        EXPECT(std::strcmp(ev.what, "death gunshot") != 0);
        if (std::strcmp(ev.what, "dying cry") == 0) {
            cry = true;
            // Def volume (no -1000, 0x6AB330 L19): the fixture has no Sound.dat, so the fallback
            // def's 2000 through the curve, the victim inside min-dist.
            EXPECT(std::fabs(std::max(ev.left, ev.right) - PanCurve::synthetic().vol_gain(2000)) <
                   1e-4f);
        }
    }
    EXPECT(cry);
}
// The weekly rollover's step 2 (0x65FA00 -> SoundMgr stop-all
// 0x6ABA70) empties the speech queue and every event; the service starts
// the new week with no queued bark and no loop wants.
GOC_TEST(regrade24_stop_all_clears_speech_and_loops) {
    goc::game::SoundEventService s;
    s.on_bark_started(5.0);
    s.stop_all();
    EXPECT_EQ(s.queued_speech(), std::size_t{0});
    EXPECT(s.loops().empty());
}
// (0x6A89D0): the per-weapon sample layered
// over the base gunshot, by shooter class and weapon (= the animSet).
GOC_TEST(aud1b_weapon_layer_table) {
    using goc::game::weapon_layer_def;
    for (int tag : {0x11, 0x13, 0x1C, 0x1D, 0x1E, 0x1F}) {
        EXPECT_EQ(weapon_layer_def(tag, 1, 0), 62);   // rifle
        EXPECT_EQ(weapon_layer_def(tag, 2, 0), 44);   // shotgun
        EXPECT_EQ(weapon_layer_def(tag, 9, 0), 45);   // pistol
        EXPECT_EQ(weapon_layer_def(tag, 10, 0), 41);  // twin pistols
    }
    EXPECT_EQ(weapon_layer_def(0x1C, 3, 1), 42);      // tommy: rand&1 ? 42
    EXPECT_EQ(weapon_layer_def(0x1C, 3, 0), 60);      //                : 60
    EXPECT_EQ(weapon_layer_def(0x11, 3, 1), -1);      // police: no tommy row
    EXPECT_EQ(weapon_layer_def(0x10, 1, 0), -1);      // civilian class
    EXPECT_EQ(weapon_layer_def(0x1A, 9, 0), -1);      // 26/27 not in the table
    EXPECT_EQ(goc::game::tommy_tail_def(42), 43);
    EXPECT_EQ(goc::game::tommy_tail_def(60), 61);
}

// The 0x6ABCA0 category switch — cat 3 re-dispatches on one draw
// (even -> 2, odd -> 1), then the pick draws again; 4 folds 6/7 to 51; 6 is
// the fixed ricochet 45 with no draw.
GOC_TEST(sweep11_combat_one_shot_categories) {
    goc::core::Msvc1998Rng a{1234u}, b{1234u};
    for (int k = 0; k < 64; ++k) {
        const std::uint32_t r0 = b.next_u32();
        const std::uint32_t r1 = b.next_u32();
        const int want = (r0 & 1u) == 0
                             ? kDefBodyFallA + ((r1 & 1u) == 0 ? 1 : 0)
                             : ((r1 & 1u) == 0 ? kDefScreamFemale : kDefScreamMale);
        EXPECT_EQ(combat_one_shot_def(3, a), want);
    }
    goc::core::Msvc1998Rng c{77u}, d{77u};
    for (int k = 0; k < 64; ++k) {
        std::uint32_t v = d.next_u32() & 7u;
        if (v > 5u) v = 0;
        EXPECT_EQ(combat_one_shot_def(4, c), 51 + static_cast<int>(v));
    }
    goc::core::Msvc1998Rng e{5u};
    EXPECT_EQ(combat_one_shot_def(6, e), kDefRicochet);
    const int c5 = combat_one_shot_def(5, e);
    EXPECT(c5 == 57 || c5 == 58);
    EXPECT_EQ(combat_one_shot_def(0, e), -1);
    EXPECT_EQ(combat_one_shot_def(7, e), -1);
}

// The 0x672540 / 0x6725A0 fight emitter — phase 0 voices cat 3 on
// every 8th tick until the tick passes thresh (8..32), then one gunshot (cat
// 4 / 5) per 8th tick counts the rounds down; the record leaves when done.
GOC_TEST(sweep11_fight_emitter_machine) {
    goc::core::OrderSystem os;
    os.add_fight_emitter(2, 10, 12, 48, 48);
    EXPECT_EQ(os.fight_emitter_count(), std::size_t{1});
    int cat3 = 0, shots = 0, ticks = 0;
    for (; ticks < 400 && os.fight_emitter_count() > 0; ++ticks) {
        os.debug_step_fight_emitters();
        for (const auto& cue : os.take_combat_cues()) {
            EXPECT_EQ(cue.col, 10);
            EXPECT_EQ(cue.row, 12);
            if (cue.category == 3) ++cat3;
            else if (cue.category == 4 || cue.category == 5) ++shots;
        }
    }
    EXPECT_EQ(os.fight_emitter_count(), std::size_t{0});
    EXPECT_EQ(shots, 2);   // count = rounds
    EXPECT(cat3 >= 2);     // ticks 0 and 8 at least (thresh >= 8)
    EXPECT(ticks < 400);
}