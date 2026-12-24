#include "game/sound_events.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::game {

// ============================================================== bark table
// Speech_BarkNameTable 0x6AC060 - the full switch(id-2) jump table, 1:1.
// Names are the exe's wsprintf inputs ("Samples\\%s\\%s.wav"); the shipped
// files match case-insensitively (the VFS shim handles e.g. "books.wav").
const char* bark_name(int id) {
    static const char* const kNames[kBarkLast - kBarkFirst + 1] = {
        "Enemyspotted1",     // 2
        "Enemyspotted2",     // 3
        "Targetdestroyed1",  // 4
        "TargetDestroyed2",  // 5
        "TargetNotFound1",   // 6
        "TargetNotFound2",   // 7
        "Uh-Huh!",           // 8
        "Ah-Ah!",            // 9
        "Freeze",            // 10
        "Raid1",             // 11
        "Raid2",             // 12
        "Offer",             // 13
        "Books",             // 14
        "BuyPremises",       // 15
        "HereForTheMoney1",  // 16
        "HereForTheMoney2",  // 17
        "HereForTheMoney3",  // 18
        "Donation",          // 19
        "GetLoaded",         // 20
        "Unload",            // 21
        "RunBusiness",       // 22
        "SetUpBusiness",     // 23
        "GuardBusiness",     // 24
        "Extort1",           // 25
        "Extort2",           // 26
        "Extort3",           // 27
        "Extort4",           // 28
        "WordWanted1",       // 29
        "WordWanted2",       // 30
        "WordWanted3",       // 31
        "PubBomb1",          // 32
        "PubBomb2",          // 33
        "PubBomb3",          // 34
        "PubBomb4",          // 35
        "PrivBomb1",         // 36
        "PrivBomb2",         // 37
        "PrivBomb3",         // 38
        "PubFail",           // 39
        "PrivFail",          // 40
        "Kill1",             // 41
        "Kill2",             // 42
        "Kill3",             // 43
        "Kill4",             // 44
        "NoPlease1",         // 45
        "NoPlease2",         // 46
        "NoPlease3",         // 47
        "GotMe",             // 48
        "OkNormal1",         // 49
        "OkNormal2",         // 50
        "OkNormal3",         // 51
        "OkWeak1",           // 52
        "OkWeak2",           // 53
        "OkWeak3",           // 54
        "OkWeak4",           // 55
        "NotPaying1",        // 56
        "NotPaying2",        // 57
        "NotPaying3",        // 58
        "NotPaying4",        // 59
        "What1",             // 60
        "What2",             // 61
        "OkKidnap",          // 62
        "ThankYou",          // 63
        "NoArrest",          // 64
        "NoBribe",           // 65
        "NoPayola",          // 66
        "NoRecruit1",        // 67
        "NoRecruit2",        // 68
        "NoKidnap",          // 69
        "HuhNoWay1",         // 70
        "HuhNoWay2",         // 71
        "HuhNoWay3",         // 72
        "HuhNoWay4",         // 73
        "Targetdead1",       // 74
        "Targetdead2",       // 75
    };
    if (id < kBarkFirst || id > kBarkLast) return nullptr;
    return kNames[id - kBarkFirst];
}

std::string bark_rel_path(int id, bool female) {
    const char* n = bark_name(id);
    if (n == nullptr) return {};
    return std::string("Samples/") + (female ? "Female/" : "Male/") + n + ".wav";
}

// PlayOrderRefusedSpeech 0x5BBEE0 - switch(reason + 12) in 0..0xB; -9/-4
// are unhandled in the exe (fall through silent).
const char* refusal_name(int reason) {
    switch (reason) {
        case -12: return "NotEnoughGuns";
        case -11: return "CrimesPending";
        case -10: return "OnlyThisMuch";
        case -8: return "NotEnoughLand";
        case -7: return "NotEnoughMoney";
        case -6: return "NotEnoughBombs";
        case -5: return "NotEnoughCars";
        case -3: return "NotEnoughCars";
        case -2: return "NotEnoughPeople";
        case -1: return "NotEnoughTime";
        default: return nullptr;
    }
}

std::string refusal_rel_path(int reason, bool female) {
    const char* n = refusal_name(reason);
    if (n == nullptr) return {};
    return std::string("Samples/") + (female ? "Female/" : "Male/") + n + ".wav";
}

// GU2 (user ruling 2026-12-03: match the original): the exe's own literals "Samples\ManDie.wav" @0x7BA98C /
// "Samples\WomenDie.wav" @0x7BA9A0. The install ships WomanDie.wav, so the female voice never resolves and
// stays silent, as in the original; a mod that adds WomenDie.wav is heard, as it would be there.
std::string death_rel_path(bool female) {
    return female ? "Samples/WomenDie.wav" : "Samples/ManDie.wav";
}

// ConstructionSounds_Load 0x702270's raw set, in its load order (slots
// 0..4; the 2x DuplicateSoundBuffer copies fill retail slots 5..14).
std::string construction_raw_rel(int i) {
    static const char* const kRaws[kConstructionRawCount] = {
        "Bulldozer", "Saw", "Hammering", "Excavator", "Jackhammer"};
    if (i < 0 || i >= kConstructionRawCount) return {};
    return std::string("Sound/") + kRaws[i] + ".raw";
}

// OnAssaultResolved 0x682980: kill mask -> Man/WomenKillAssault, else Man/WomenAssault. GU2: the exe's
// literals "Samples\WomenAssault.wav" @0x7BA9D0 / "Samples\WomenKillAssault.wav" @0x7BAA08 (the install
// ships Woman*, so the female lines stay silent as in the original).
std::string assault_rel_path(bool female, bool killed) {
    if (killed)
        return female ? "Samples/WomenKillAssault.wav"
                      : "Samples/ManKillAssault.wav";
    return female ? "Samples/WomenAssault.wav" : "Samples/ManAssault.wav";
}

// Gender resolution: the identity bit the entity carries (Entity::gender, the person +0x28
// bit 0 model; bark gender = `entity flags & 1`, OnPersonDied `person+0x28 & 1`).
// step 6: retail reads the bit and a clear bit is a man, so 0 (unrolled: the spy, a pre-rolled
// record) is male; the old id ^ appearance-group hash stand-in is gone (an old save's civilians
// keep their voice through World::freeze_legacy_identities).
bool person_female(const core::Entity& e) {
    return e.kind == core::EntityKind::Person && e.gender == 2;
}

// ==================================================== order -> bark table
namespace {
// Order kind -> bark picks, from the 0x401F32 call sites (spec Part C).
// `issue` plays when the order is taken, `complete` at the destination,
// `fail` on the executor's refused/failed branch (driven by the
// OrderSystem failure feedback — the [success-path] rows
// closed). Fail rows carry only picks the corpus pins to the kind's call
// site; kinds whose fail branch has no RE'd bark stay {0,0} (the
// Msg_OrderFailed telegram is their only surface). Still unobservable and
// FILED ( addendum): PrivBomb 36..38 / PrivFail 40 (the
// 0x4D2950 public-vs-private target split is not decompiled). (The 0x75E0E0
// 13 / 66 exchange rides OrderSystem::take_employ_police_barks since V2.2; so
// does the Audit's 14 at the accountant, 0x4C0780 ph2.)
// (Enemyspotted 2/3 — the 0x6F66E0 rival contact —
// rides World::take_street_look_barks.)
const OrderBarks kOrderBarkTable[] = {
    // kind              issue      complete   fail
    {0x00 /*GoTo*/, {0, 0}, {0, 0}, {0, 0}},
    {0x01 /*GuardLocation*/, {0, 0}, {24, 1}, {0, 0}},   // GuardBusiness (0x4CBD00)
    {0x02 /*RunBusiness*/, {0, 0}, {0, 0}, {0, 0}},      // 22 once at the arrival: the core push (0x4CC070 L82, ORD7)
    {0x03 /*Shoot*/, {41, 4}, {74, 2}, {0, 0}},          // Kill1..4 / Targetdead (racket goal 0x4D6E40)
    {0x05 /*AdjustProtection*/, {0, 0}, {0, 0}, {0, 0}},
    {0x06 /*BuyPremises*/, {0, 0}, {15, 1}, {0, 0}},     // BuyPremises (0x4CC470)
    // HereForTheMoney issue (0x4CD730 rand+16); the till exchange is voiced
    // off the ExchangeOutcome surface (rand+52 OkWeak paid / rand+56
    // NotPaying when a till came up short) — ONE line per sweep, after the
    // one-pass serve (@0x4CDD07; review the core pushes a single
    // exchange per sweep), so `complete` is empty; the default/fail arm
    // barks the same NotPaying refusal.
    {0x07 /*CollectProtection*/, {16, 3}, {0, 0}, {56, 4}},
    {0x08 /*DeliverMoney*/, {19, 1}, {63, 1}, {0, 0}},   // Donation / ThankYou (0x4CE040)
    {0x09 /*SetUpBusiness*/, {0, 0}, {0, 0}, {0, 0}},    // 23 once at the arrival: the core push (0x4CCEF0 L96, ORD7)
    {0x0C /*Explore*/, {0, 0}, {0, 0}, {0, 0}},
    {0x0D /*WorkAtBusiness*/, {0, 0}, {0, 0}, {0, 0}},
    {0x0E /*Patrol*/, {0, 0}, {0, 0}, {0, 0}},
    {0x0F /*Recruit*/, {13, 1}, {49, 3}, {67, 2}},       // Offer / OkNormal / NoRecruit1-2 (0x4CF0A0)
    {0x10 /*ReturnToBase*/, {0, 0}, {0, 0}, {0, 0}},
    {0x11 /*BribePerson*/, {13, 1}, {49, 3}, {65, 1}},   // Offer / OkNormal / NoBribe (0x4D0060)
    {0x12 /*ExtortBusiness*/, {25, 4}, {52, 4}, {56, 4}},   // Extort1..4 / OkWeak / NotPaying (0x4D0B10)
    {0x13 /*IntimidatePerson*/, {29, 3}, {52, 4}, {70, 4}}, // WordWanted / OkWeak / HuhNoWay (0x4D1200's 52-or-70 pair)
    {0x14 /*Kidnap*/, {0, 0}, {62, 1}, {69, 1}},         // OkKidnap at the success beat (0x4D45B0 L765) / NoKidnap (L751..L821)
    {0x15 /*Raid*/, {0, 0}, {11, 1}, {0, 0}},            // Raid1 only (0x4D2250 L113: the literal 11)
    {0x16 /*Meeting*/, {0, 0}, {0, 0}, {0, 0}},
    {0x17 /*Ambush*/, {0, 0}, {0, 0}, {0, 0}},
    // NoPlease exchange (0x4DFCB0); the fail arm (target holds out) takes
    // the grab site's OTHER line — rand+70 HuhNoWay, the victim refusing
    // to come along (0x4DFCB0 queues both; the branch split between them
    // is the closest reading, noted in the addendum).
    {0x18 /*AssaultPerson*/, {0, 0}, {45, 3}, {70, 4}},
    {0x19 /*BombBusiness*/, {0, 0}, {32, 4}, {39, 1}},   // bit2-CLEAR (stand-off THROW) arm PubBomb1..4 / PubFail; the bit2-SET (walk-in PLANT) arm overrides to PrivBomb 36..38 / PrivFail 40 (0x4D2950 @0x4D2D28/@0x4D2DAC; arm names)
    {0x1A /*KillPerson*/, {41, 4}, {74, 2}, {0, 0}},     // Kill1..4 / Targetdead (0x4D6E40)
    {0x1B /*SmashUpBusiness*/, {0, 0}, {45, 3}, {0, 0}}, // NoPlease (0x4D3290; no RE'd fail bark)
    {0x1C /*TorchBusiness*/, {0, 0}, {32, 4}, {39, 1}},  // PubBomb / PubFail (0x4D3AB0's 39)
    {0x1D /*TailPerson*/, {0, 0}, {0, 0}, {0, 0}},       // silent: 0x4D4460 has no 0x401F32 site (the 29..31 was 0x4D45B0's, the Kidnap exec)
    // (X5.1): no kind-0x1E executor barks at the
    // end. The gang man's tick 0x4CB0C0 and the police squad's 0x747290
    // never call 0x401F32; sound 12 (Raid2) is played only by the raid
    // ticks 0x7477D0 (the police squad's, phase 3) and 0x584940.
    {0x1E /*GuardPosition*/, {0, 0}, {0, 0}, {0, 0}},
    {0x1F /*ExportGoods*/, {20, 1}, {21, 1}, {0, 0}},    // GetLoaded / Unload (0x4CB340)
    {0x20 /*ArrestEscort*/, {10, 1}, {0, 0}, {0, 0}},    // Freeze (0x5867D0/0x7496F0)
};
}  // namespace

const OrderBarks* order_barks(std::uint8_t kind) {
    for (const OrderBarks& row : kOrderBarkTable)
        if (row.kind == kind) return &row;
    return nullptr;
}

// ================================================ entity-class sound rows
// SoundMgr_UpdateEntitySound 0x6A89D0 - entity class byte -> Sound.dat def
// index per decompiled sub-state. Random spreads are listed per member so
// the whole referenced index set is bounds-testable.
// census: classes 8 and 9 are the TRAM and the TRAIN,
// not people (type byte +10; the Rooftop mobile pass and 0x52B940 agree): the
// "person sub-state +372" is the train's TrainState. DRIVEN = 0x08 0, 0x09 17 /
// 6 / 18, 0x0C 5 / 3, 0x0D
// 14 / 2 / 69 / 21, 0x10 51..58, 0x11 and the 0x1C tommy rows,
// the 0x1C bat / knife / fist rows at the landed beating and 48 at the throw
// release (one per event: retail fires per 0x6AC6D0 anim frame). ev+9 is settled
// 0x6A7B50 makes one event node per slot of 0x6A83D0(owner) (class 8
// and 9: 2, 0xD: 3, the rest 1) and writes the slot index into +9, so the rows on
// ev+9 == 1 are each owner's second voice, which is driven: 0x08 1, 0x09 16, 0x0D 4.
// (live): those three are gated one-shots, not loops, and def 1
// is the tram's bell: retail's person classes have no locomotion voice.
// So are the siren 14 and the train's 17 and 18 (Sound.dat byte +14 = 0).
// 0x19 62 is the press walker's action 7 event frame (0x702B40 L80), driven by
// ReporterPatrol. Goal 13 (order_bout.cpp, behind its switch) drives 0x1C kick 67 / 68
// (move 14 of the picker 0x465330) and the coup 45 (a pistol holder's moves 12 / 15
// against a stamina-1 loser) at their 0x6AC6D0 event frames.
const EntitySoundRow kEntitySoundTable[] = {
    {0x08, 1, "tram: the bell, second voice, ev+9 == 1 [driven, one-shot]"},
    {0x08, 0, "tram: moving (owner+79) [driven]"},
    {0x09, 16, "train: second voice, ev+9 == 1 [driven, one-shot]"},
    {0x09, 17, "train: TrainState 1 accel [driven, one-shot]"},
    {0x09, 6, "train: TrainState 2 run / 3 brake [driven]"},
    {0x09, 18, "train: TrainState 4 crawl [driven, one-shot]"},
    {0x0C, 5, "van: moving (owner+79 == 1) [driven, one-shot asked for again]"},
    {0x0C, 3, "van: held (owner+79 4 / 6) [driven]"},
    {0x0D, 14, "vehicle B: siren (+88 in {3,9}, flags&2, +90<4) [one-shot, latch 0x10]"},
    {0x0D, 2, "vehicle B: drive"},
    {0x0D, 69, "vehicle B: precinct siren (class-18 unit +16 == 3)"},
    {0x0D, 4, "vehicle B: second voice, moving, ev+9 == 1 [driven, one-shot]"},
    {0x0D, 21, "vehicle B: horn (+88 == 6/7)"},
    {0x10, 51, "shooter: pistol spread rand%5 + 51 (51..56)"},
    {0x10, 56, "shooter: pistol spread top"},
    {0x10, 57, "shooter: tommy pair (owner+40 & 1)"},
    {0x10, 58, "shooter: tommy pair"},
    {0x11, 62, "police/FBI (0x11/0x13) use, animSet 1 rifle [AUD-1b driven]"},
    {0x11, 44, "police/FBI use, animSet 2 shotgun [AUD-1b driven]"},
    {0x11, 45, "police/FBI use, animSet 9 pistol [AUD-1b driven]"},
    {0x11, 41, "police/FBI use, animSet 10 twin pistols [AUD-1b driven]"},
    {0x19, 62, "class 0x19 use, animSet 6 camera [driven: ReporterPatrol's action 7]"},
    {0x1C, 42, "gang 28-31 use, animSet 3 tommy (rand&1 ? 42 : 60) [AUD-1b driven]"},
    {0x1C, 60, "gang 28-31 use, animSet 3 tommy [AUD-1b driven]"},
    {0x1C, 49, "gang 28-31 use, animSet 4/5 bat/club (49 + (rand&1==0)) [driven at the beating]"},
    {0x1C, 50, "gang 28-31 use, animSet 4/5 [driven at the beating]"},
    {0x1C, 48, "gang 28-31 throw 0xB; punch 0xF/0x10 unarmed [driven]"},
    {0x1C, 64, "gang 28-31 punch 0xF/0x10 unarmed [driven at the beating]"},
    {0x1C, 65, "gang 28-31 punch 0xF/0x10 knife [driven at the beating]"},
    {0x1C, 66, "gang 28-31 punch 0xF/0x10 knife [driven at the beating]"},
    {0x1C, 45, "gang 28-31 coup 0xE [driven: goal 13 event frame]"},
    {0x1C, 67, "gang 28-31 kick 0xC (67 + (rand&1==0)) [driven: goal 13 event frame]"},
    {0x1C, 68, "gang 28-31 kick 0xC [driven: goal 13 event frame]"},
    {0x1C, 43, "gang 28-31 tommy burst tail after 42 [AUD-1b driven]"},
    {0x1C, 61, "gang 28-31 tommy burst tail after 60 [AUD-1b driven]"},
};
const std::size_t kEntitySoundTableSize =
    sizeof(kEntitySoundTable) / sizeof(kEntitySoundTable[0]);

// ============================================================ Log.dat curve
// Data\Log.dat: 5000 x s16 centibels (10000 bytes exactly).
std::optional<LogCurve> parse_log_curve(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() != 10000) return std::nullopt;
    LogCurve c;
    c.v.resize(5000);
    std::memcpy(c.v.data(), bytes.data(), 10000);
    return c;
}

std::optional<LogCurve> load_log_curve(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                    std::istreambuf_iterator<char>()};
    return parse_log_curve(bytes);
}

LogCurve synth_log_curve() {
    // Empirical fit of the shipped file (verified entry-exact at the probed
    // anchors: [500] = -3600, [1000] = -2516, [4000] = -348, [0..8] = -10000):
    // trunc-toward-zero of 3600*log10(i/5000), floored at -10000.
    LogCurve c;
    c.v.resize(5000);
    c.v[0] = -10000;
    for (int i = 1; i < 5000; ++i) {
        const double v = 3600.0 * std::log10(static_cast<double>(i) / 5000.0);
        c.v[static_cast<std::size_t>(i)] =
            static_cast<std::int16_t>(std::max(-10000.0, std::trunc(v)));
    }
    return c;
}

// SoundEvent_UpdatePitchPan 0x6AABD0 step 1:
//   idx = min(20 * |rel|, 4999); pan = curve[4999 - idx], negated when rel<0.
int pan_centibels(const LogCurve& c, int rel_pan) {
    if (!c.valid()) return 0;
    const int a = rel_pan < 0 ? -rel_pan : rel_pan;
    int idx = 20 * a;
    if (idx > 4999) idx = 4999;
    const int pan = c.v[static_cast<std::size_t>(4999 - idx)];
    return rel_pan < 0 ? -pan : pan;
}

// SoundEvent_ComputePanVolume3D 0x6A99B0 volume ramp (exact integer math).
int attenuate_volume(int base_vol, int dist, int min_dist, int max_dist) {
    if (dist > max_dist) return -1;
    if (dist <= min_dist) return base_vol;
    if (max_dist <= min_dist) return base_vol;
    const int frac = ((dist - min_dist) << 8) / (max_dist - min_dist);
    return base_vol - ((base_vol * frac) >> 8);
}

void pan_gains(int pan_cb, float& left, float& right) {
    if (pan_cb >= 0) {   // pan right: the LEFT channel is attenuated
        left = centibels_to_gain(-pan_cb);
        right = 1.0f;
    } else {             // pan left: the RIGHT channel is attenuated
        left = 1.0f;
        right = centibels_to_gain(pan_cb);
    }
}

PanCurve PanCurve::synthetic() {
    PanCurve p;
    p.c_ = synth_log_curve();
    return p;
}

PanCurve PanCurve::from_file_or_synthetic(const std::string& path) {
    if (!path.empty()) {
        if (auto c = load_log_curve(path)) {
            PanCurve p;
            p.c_ = std::move(*c);
            return p;
        }
    }
    return synthetic();
}

std::int16_t PanCurve::at(int i) const {
    if (!c_.valid()) return 0;
    i = std::clamp(i, 0, 4999);
    return c_.v[static_cast<std::size_t>(i)];
}

float PanCurve::vol_gain(int vol) const {
    return centibels_to_gain(at(std::clamp(vol, 0, 4999)));
}

// ================================================================ service
namespace {
// Shoot-family order kinds whose in-range phase sustains gunfire. (0x0F
// left the set with the Recruit adjudication — 0x4CF0A0 fires no shots.)
bool is_shoot_order(std::uint8_t k) {
    return k == 0x03 /*Shoot*/ || k == 0x1A /*KillPerson*/ ||
           k == 0x17 /*Ambush*/;
}
// Executors whose kill tail barks Targetdead (rand%2 + 74): the shoot
// family plus the 0x4D0060 (bribe) / 0x4D1200 (intimidate) / 0x4D45B0
// (tail-kidnap) / 0x4D6060 (abduct) call sites — rows all carry
// the rand+74 line when the exchange ends with the target dead.
bool has_targetdead_tail(std::uint8_t k) {
    return is_shoot_order(k) || k == 0x11 /*BribePerson*/ ||
           k == 0x13 /*IntimidatePerson*/ || k == 0x14 /*Kidnap*/ ||
           k == 0x18 /*AssaultPerson*/;
}
bool snd_debug_enabled() {
    // getenv_s avoids MSVC's C4996 on getenv; only presence matters.
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_SND_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_SND_DEBUG") != nullptr;
#endif
    }();
    return on;
}
}  // namespace

void SoundEventService::entity_iso_pos(const core::Entity& e, int& x, int& y) {
    // The renderer's person anchor (iso_view draw_person) in iso px space:
    // matches the camera-focus convention the app pans in.
    const int fc = e.fine_col, fr = e.fine_row;
    const int a3 = 3 * (fc + fr);
    const int num = 3 * (fr - fc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    x = 32 * a3 + e.sub_x + e.sub_y;
    y = 32 * (a4 - 2) + ((e.sub_y - e.sub_x) >> 1) + 53 - 16 * (a3 & 1);
}

void SoundEventService::cell_iso_pos(int fine_col, int fine_row, int& x, int& y) {
    const int a3 = 3 * (fine_col + fine_row);
    const int num = 3 * (fine_row - fine_col);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    x = 32 * a3 + 48;            // centre of the 96px ground diamond
    y = 32 * a4 + 16;
}

void SoundEventService::clip_def(int sample, int& base_vol, int& min_d,
                                 int& max_d, int& doppler) const {
    base_vol = 2000;
    min_d = kDefaultMinDist;
    max_d = kDefaultMaxDist;
    doppler = 0;
    if (dat_ != nullptr && sample >= 0 &&
        dat_->valid_clip(static_cast<std::size_t>(sample))) {
        const assets::SoundClip& c = dat_->clip(static_cast<std::size_t>(sample));
        base_vol = c.base_vol;
        min_d = c.min_dist;
        max_d = c.max_dist;
        doppler = c.doppler;
    }
}

bool SoundEventService::clip_loops(int def) const {
    if (dat_ == nullptr || !dat_->valid_clip(static_cast<std::size_t>(def))) return true;
    return dat_->clip(static_cast<std::size_t>(def)).loops();
}

// s1c: the owner window, Sound.dat header +0 x +4 = 20 x 20 fine cells around the camera
// block (0x6A5E10; 0x6A7B50 lists only the cells inside). The camera block is the fine
// cell under the camera focus (the inverse of cell_iso_pos). CHOICE: the retail rebuild is
// staged (4 rows per update, 0x6A5E40) and swapped in when the window is covered; the
// recode lists the whole window each update (the steady state, a few updates of latency less).
void SoundEventService::camera_block(const SoundListener& lis, int& col, int& row) {
    const double u = (static_cast<double>(lis.x) - 48.0) / 96.0;    // col + row
    const double v = (static_cast<double>(lis.y) - 16.0) / 48.0;    // row - col
    col = static_cast<int>(std::floor((u - v) / 2.0));
    row = static_cast<int>(std::floor((u + v) / 2.0));
}

bool SoundEventService::in_window(int fine_col, int fine_row, const SoundListener& lis) const {
    const int cols = board_.window_cols(), rows = board_.window_rows();
    int cc = 0, cr = 0;
    camera_block(lis, cc, cr);
    return fine_col >= cc - cols / 2 && fine_col < cc + (cols - cols / 2) &&
           fine_row >= cr - rows / 2 && fine_row < cr + (rows - rows / 2);
}

// ---- the cell-sound driver ----------------------------------------------------------
// 0x6A8070 (thunk 0x406F5A): the node count of a cell, by the cell type byte (vt+0x20).
int cell_sound_nodes(const core::CityGrid& grid, const core::Cell& c) {
    const int col = c.fine_col, row = c.fine_row;
    switch (c.type) {
        case 0:   // a lane code 41 cell on the 4 x 4 lattice
            return c.shape == 41 && (col & 3) == 0 && (row & 3) == 0 ? 1 : 0;
        case 2: {   // premises: +0x54 in {1, 2, 4, 6, 7, 8, 9, 0xB, 0xC, 0xE}
            if (!c.premises) return 0;
            switch (c.premises->ill_type) {
                case 1: case 2: case 4: case 6: case 7: case 8: case 9: case 0xB: case 0xC:
                case 0xE: return 1;
                default: return 0;
            }
        }
        case 3:   // business: the master (vt+0x11C null) with economics kind {0, 7, 0x11, 0x8B, 0x8E}
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return 0;
            switch (c.biz_kind) {
                case 0: case 7: case 0x11: case 0x8B: case 0x8E: return 1;
                default: return 0;
            }
        case 7:   // a church (0x55EBD0 == 1) on the 5 x 5 lattice
            return grid.charity_subkind(c.fine_col, c.fine_row) == 1 && col % 5 == 2 &&
                           row % 5 == 2
                       ? 1
                       : 0;
        case 8:   // municipal sub-kind {1, 5, 0xB} at col % 5 == 2, row % 5 == 3
            if (col % 5 != 2 || row % 5 != 3) return 0;
            return c.civic_kind == 1 || c.civic_kind == 5 || c.civic_kind == 0xB ? 1 : 0;
        default: return 0;   // types 4, 5, 6 and the rest
    }
}

// 0x6A9BD0 (thunk 0x40360C): the def the node of this cell asks for, requested through 0x6AB3E0.
int cell_sound_def(const core::CityGrid& grid, const core::Cell& c, std::uint32_t roll,
                   core::IRng& rng, bool playing) {
    (void)grid;
    const bool even = (roll & 1u) == 0;
    switch (c.type) {
        case 0: {
            if (playing) return -1;   // the pick is made only when not playing
            switch (rng.next_u32() & 7u) {
                case 0: case 1: case 2: return 7;
                case 3: return 8;
                case 4: return 9;
                case 5: return 10;
                default: return 11;
            }
        }
        case 2:
            if (!c.premises) return -1;
            switch (c.premises->ill_type) {
                case 1: return 22;
                case 2: return 25;
                case 4: case 9: return 72;
                case 6: return 29;
                case 7: return 71;
                case 8: return even ? 31 : 30;
                case 0xB: return 33;
                case 0xC: return 37;
                case 0xE: return 70;
                default: return -1;
            }
        case 3:
            switch (c.biz_kind) {
                case 0: case 0x11: return 12;
                case 7: return 13;
                case 0x8B: return 32;
                case 0x8E: return 34;
                default: return -1;
            }
        case 7: return even ? 24 : 23;
        case 8:
            switch (c.civic_kind) {
                case 1: return 26;
                case 5: return 28;
                case 0xB: return even ? 36 : 35;
                default: return -1;
            }
        default: return -1;
    }
}

// 0x6A99B0 / 0x6AABD0 inputs written into the node (+12 volume, +32 distance, +54 pan, doppler),
// then 0x6AB330's request. `label_combat` only tags the start for the jukebox request.
bool SoundEventService::ask(SoundNode& n, int def, const SoundListener& lis, bool label_combat,
                            const char* what) {
    int base_vol, min_d, max_d, dop;
    clip_def(def, base_vol, min_d, max_d, dop);
    const double dx = static_cast<double>(n.x) - lis.x;
    const double dy = static_cast<double>(n.y) - lis.y;
    const int dist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
    const int vol = attenuate_volume(base_vol, dist, min_d, max_d);
    if (vol >= 0) {
        n.vol = vol;
        n.dist = dist;
        float l, r;
        pan_gains(curve_.pan_cb(static_cast<int>((lis.x - static_cast<double>(n.x)) * lis.zoom)),
                  l, r);
        const float g = curve_.vol_gain(vol);
        n.left = g * l;
        n.right = g * r;
        // Doppler (0x6AABD0 step 2): d = (dist - prevDist) * dopplerByte, clamped +-400.
        n.freq = 1.0f;
        if (dop != 0 && n.prev_dist >= 0) {
            const int d = std::clamp((dist - n.prev_dist) * dop, -400, 400);
            const int freq = 22050 + ((dist * d) >> 12);
            n.freq = std::clamp(static_cast<float>(freq) / 22050.0f, 0.5f, 2.0f);
        }
        n.prev_dist = dist;
    }
    n.combat = label_combat;
    n.what = what;
    return board_.request(n, def, vol >= 0, second_roll_);
}

// 0x6AB6B0 (thunk 0x405402): Sound_PlayCombatOneShot 0x6ABCA0 builds the command with priority 7
// and `volume - 1000`; 0x6ABB70 / 0x6ABBE0 / 0x6ABC40 pass the def's own priority and volume. A
// command out of range is dead at once (0x6A89D0: a culled, not started command sets
// its death flag); one in range waits for a voice (the 5-voice cap) until its voice ends.
// `duration_ms` is 0x6AB6B0's a6: > 0 stamps the deadline (+36) at which the command's voice is
// stopped (0x6ABC40 passes 10000 for the blast def 46, a loop; the others pass 0).
bool SoundEventService::emit_command(int def, int x, int y, const SoundListener& lis, bool combat,
                                     const char* what, int duration_ms) {
    if (!board_.valid_def(def)) return false;
    int base_vol, min_d, max_d, dop;
    clip_def(def, base_vol, min_d, max_d, dop);
    if (combat && base_vol > 0) base_vol = std::max(0, base_vol - 1000);
    const double dx = static_cast<double>(x) - lis.x;
    const double dy = static_cast<double>(y) - lis.y;
    const int dist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
    const int vol = attenuate_volume(base_vol, dist, min_d, max_d);
    if (vol < 0) {
        if (snd_debug_enabled())
            std::printf("[snd] drop clip %d '%s' at (%d,%d) dist %d > max %d\n", def, what, x,
                        y, dist, max_d);
        return false;
    }
    SoundNode& n = board_.add_command(
        ++command_serial_, def,
        combat ? std::uint8_t{7} : static_cast<std::uint8_t>(board_.def_priority(def)), x, y);
    n.vol = vol;
    n.dist = dist;
    n.combat = combat;
    n.what = what;
    n.deadline_s = duration_ms > 0 ? clock_s_ + duration_ms / 1000.0 : 0.0;
    n.base_vol = base_vol;
    float l, r;
    pan_gains(curve_.pan_cb(static_cast<int>((lis.x - static_cast<double>(x)) * lis.zoom)), l, r);
    const float g = curve_.vol_gain(vol);
    n.left = g * l;
    n.right = g * r;
    return true;
}

void SoundEventService::queue_bark(int id, bool female, int x, int y,
                                   const char* what, int id2, bool female2) {
    // SoundMgr_QueueSpeechSamples 0x6ABEA0: nothing unless sound is
    // on, the stream handle is idle (+0x2804 == -1) and game+0x16D8 <= 1;
    // name(id1) must exist. Each slot fills only if empty, independently:
    // slot 0 takes id1 + the position, slot 1 takes id2 if named.
    if (stream_busy_ || !speech_ok_) return;
    if (bark_name(id) == nullptr) return;
    if (!slots_.used[0]) {
        slots_.id[0] = id;
        slots_.female[0] = female;
        slots_.used[0] = true;
        slots_.x = x;
        slots_.y = y;
        slots_.what = what;
    }
    if (!slots_.used[1] && bark_name(id2) != nullptr) {
        slots_.id[1] = id2;
        slots_.female[1] = female2;
        slots_.used[1] = true;
    }
}

// A Sound.dat clip's length in seconds (the slot a clip holds, ev+10 bit 0, until it ends).
double SoundEventService::clip_len_s(int def) const {
    if (dat_ == nullptr || def < 0 || !dat_->valid_clip(static_cast<std::size_t>(def))) return 0.0;
    return static_cast<double>(dat_->clip(static_cast<std::size_t>(def)).pcm.size()) /
           std::max(1, dat_->sample_rate());
}

// The per-weapon sample 0x6A89D0 plays over the base
// gunshot for one released shot (action 7 'use'). Police 17 / FBI 19: rifle
// 62, shotgun 44, pistol 45, twin pistols 41. Gang 28..31: the same plus the
// tommy gun's rand&1 ? 42 : 60 (the loop pair, tail 43 / 61). Other classes
// (and the melee / camera rows, which no recode shot produces) -> -1.
// The 0x6ABCA0 category switch (a4): 1 = (rand&1)==0 ? 64 : 48;
// 2 = ((rand&1)==0) + 67; 3 = re-dispatch as ((rand&1)==0) + 1 (one more
// draw for the pick); 4 = rand&7 (> 5 -> 0) + 51; 5 = ((rand&1)==0) + 57;
// 6 = 45; anything else plays nothing (-1).
int melee_row_def(int anim_set, core::IRng& rng) {
    switch (anim_set) {
        case 4:
        case 5: return 49 + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 11: return 65 + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 0: return (rng.next_u32() & 1u) != 0 ? 48 : 64;
        default: return -1;
    }
}

int person_event_row(int action, int anim_set, bool slot_playing, core::IRng& rng,
                     bool& burst) {
    burst = false;
    const auto bit0 = [&rng] { return (rng.next_u32() & 1u) == 0; };
    switch (action) {
        case 7:
        case 8:
        case 9:
            switch (anim_set) {
                case 1: return 62;
                case 2: return 44;
                case 3: burst = true; return bit0() ? 60 : 42;
                case 4:
                case 5: return slot_playing ? -1 : (bit0() ? 50 : 49);
                case 9: return 45;
                case 10: return 41;
                default: return -1;
            }
        case 11: return 48;
        case 12: return bit0() ? 68 : 67;
        case 14: return 45;
        case 15:
        case 16:
            if (anim_set == 0) return bit0() ? 64 : 48;
            if (anim_set == 11) return bit0() ? 66 : 65;
            return -1;
        default: return -1;
    }
}

int train_state_sample(int state) {
    switch (state) {
        case 1: return 17;
        case 2:
        case 3: return 6;
        case 4: return 18;
        default: return -1;
    }
}

int combat_one_shot_def(int category, core::IRng& rng) {
    if (category == 3) category = ((rng.next_u32() & 1u) == 0) ? 2 : 1;
    switch (category) {
        case 1: return (rng.next_u32() & 1u) == 0 ? kDefScreamFemale : kDefScreamMale;
        case 2: return kDefBodyFallA + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 4: {
            std::uint32_t v = rng.next_u32() & 7u;
            if (v > 5u) v = 0;
            return kDefGunshotBase + static_cast<int>(v);
        }
        case 5: return kDefTommyBase + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 6: return kDefRicochet;
        default: return -1;
    }
}

int weapon_layer_def(int raw_tag, int weapon, std::uint32_t r) {
    const bool police = raw_tag == 0x11 || raw_tag == 0x13;
    const bool gang = raw_tag >= 0x1C && raw_tag <= 0x1F;
    if (!police && !gang) return -1;
    switch (weapon) {
        case 1: return 62;
        case 2: return 44;
        case 9: return 45;
        case 10: return 41;
        case 3:
            if (!gang) return -1;
            return (r & 1u) ? kDefTommyLoopA : kDefTommyLoopB;
        default: return -1;
    }
}

int tommy_tail_def(int loop_def) {
    return loop_def == kDefTommyLoopA ? kDefTommyTailA : kDefTommyTailB;
}

std::vector<AudioEvent> SoundEventService::update(core::World& world,
                                                  const SoundListener& lis,
                                                  double dt) {
    std::vector<AudioEvent> out;
    const std::vector<core::Entity>& ents = world.entities().all();
    // Speech gate (0x6ABEA0/0x6AC400): the game-speed check game+0x16D8 <= 1
    // covers both queueing and streaming; fast-forward suppresses speech
    // wholesale (a paused sim produces no new events, so pause needs no gate).
    speech_ok_ = lis.speed_mult <= 1;
    // Human leader identity (R6 DEFAULT_GENDER override target).
    human_boss_index1_ = 0;
    const int human_gang = world.local_gang();   // This PC's own voices
    if (human_gang >= 0)
        human_boss_index1_ = world.designated_boss_index1(static_cast<std::size_t>(human_gang));

    if (snaps_.size() < ents.size()) snaps_.resize(ents.size());
    const core::CityGrid* grid = world.grid();
    const std::size_t n_cells = grid != nullptr ? grid->cell_count() : 0;
    // A car with its engine running, by its own state.
    // The recode's stand-in for the mover's state byte +79 != 0
    // (0x6121F0: 0 is the parked / pick-next state, 1 moving, 4 / 6 held): a journey's car with
    // its driver, or ambient traffic (DrivingSystem::ambient_traffic: the tag-13 car and the
    // tag-12 van, 0x53B0A0 makes both with no person).
    const auto car_running = [grid](const core::Entity& v) {
        return v.driver_index1 != 0 ||
               (grid != nullptr && core::DrivingSystem::ambient_traffic(v, *grid));
    };
    // (lane gaps1to1 r3): the vehicle rows' +79 is the mover's state byte +0x4F
    // (VehicleMoverState::state, written by the 0x6121F0 port: 0 parked / picking, 1 moving, 4 / 6
    // held). Every car of the traffic lists runs on the mover (the journeys hand it their trips,
    // 0x617010), so its row reads the byte; -1 = an entity with no mover (the stand-ins stay).
    std::vector<int> mover79(ents.size(), -1);
    {
        const core::TrafficSystem& tr = world.traffic();
        for (std::size_t k = 0; k < tr.vehicle_count(); ++k) {
            const std::uint32_t ei = tr.car_entity(k);
            if (ei < mover79.size()) mover79[ei] = tr.car_mover(k).state;
        }
    }
    // Prime pass: first frame (or a scene swap, detected by the cell-count
    // change) adopts the world state without back-barking history.
    const bool prime = !primed_ || prev_racket_.size() != n_cells;

    // ---- the book voice: not SoundMgr, so it passes every gate, prime frames too.
    for (std::string& rel : book_voices_) {
        AudioEvent ev;
        ev.type = AudioEvent::Type::BookVoice;
        ev.rel_path = std::move(rel);
        ev.what = "book voice";
        out.push_back(std::move(ev));
    }
    book_voices_.clear();
    // ---- s4B: the street frame's gate (0x709380). Paused: every frame calls
    // the stop-all 0x6ABA70 and no master update runs; the week-complete latch: neither. The
    // GetTickCount clock under the beds keeps running through both. No observation, no drains
    // (they stay queued until the next run frame), no speech pump, no bed fire.
    // The Rooftop / City Plan frame calls the stop-all 0x40474B (-> 0x6ABA70) under
    // either flag (0x754E30, 0x4EC770).
    // The 0x7023F0 timer runs on its own, every frame, paused or not.
    construction_timer(out, dt);
    if (lis.paused || lis.hold) {
        bed_clock_s_ += dt;
        if (lis.paused || lis.map_view) stop_all();
        return out;
    }

    // ---- order-bark lane: refusal voices + fail-branch barks ------
    // The executors' refusal feedback and the collect
    // sweep's per-till exchanges (§5's 0x4CD730 row), drained from the
    // OrderSystem's accumulating audio surfaces. Entities with a feedback
    // row this frame suppress their success completion bark below (the
    // retail exchange picks ONE branch line, never both). The drain always
    // runs (the surfaces must not build up); prime frames discard.
    std::vector<std::uint32_t> failed_frame;
    {
        const std::vector<core::OrderFeedback> fb =
            world.orders().take_audio_feedback();
        const auto exch = world.orders().take_exchanges();
        // Business-owner voice for counterpart lines at a cell: the same
        // deterministic identity hash the racket-flip sweep uses.
        const auto owner_fem = [](std::uint16_t fc, std::uint16_t fr) {
            return (((static_cast<std::uint32_t>(fc) * 31u) ^ fr) & 1u) != 0;
        };
        for (const core::OrderFeedback& f : fb) {
            if (prime || f.entity_index >= ents.size()) continue;
            failed_frame.push_back(f.entity_index);
            const core::Entity& e = ents[f.entity_index];
            if (!e.alive) continue;   // a dead executor voices nothing
            if (f.reason < 0) {
                // Reasoned refusal -> PlayOrderRefusedSpeech 0x5BBEE0:
                // reason -12..-1 -> NotEnough*/CrimesPending/OnlyThisMuch,
                // streamed FLAT through the object voice handle (no speech
                // queue, no camera gate, no speed gate — the exe's only
                // gate is the +0x33EC idle handle, modelled by the app's
                // refusal hold). HUMAN gang only: the retail voice answers
                // the player through the game object's single handle; an
                // AI gang's internal funds gate never spoke. Voice: the
                // executor's identity bit (the gender arg's retail source
                // is un-RE'd; every other speech path genders by the
                // speaking entity — the adjudicated reading
                // addendum).
                if (human_gang < 0 || e.gang != human_gang) continue;
                if (refusal_name(f.reason) == nullptr) continue;
                AudioEvent ev;
                ev.type = AudioEvent::Type::Refusal;
                ev.reason = f.reason;
                ev.female = female_of(e, f.entity_index);
                ev.what = refusal_name(f.reason);
                if (snd_debug_enabled())
                    std::printf("[snd] refusal %d '%s' [%s] (%s)\n", f.reason,
                                ev.what, ev.female ? "F" : "M",
                                core::order_name(f.kind));
                out.push_back(std::move(ev));
                continue;
            }
            // Plain fail -> the kind's refused-branch bark, when pinned.
            // Local gang only, and before the draw (retail's rand() sits
            // inside the gate).
            if (human_gang < 0 || e.gang != human_gang) continue;
            const OrderBarks* ob =
                order_barks(static_cast<std::uint8_t>(f.kind));
            if (ob == nullptr || !ob->fail.valid()) continue;
            int bx = 0, by = 0;
            bool fem;
            if (f.fc != 0xFFFF) {
                // Business exchange: the counterpart OWNER speaks at the
                // counter (the racket-flip sweep's convention).
                cell_iso_pos(f.fc, f.fr, bx, by);
                fem = owner_fem(f.fc, f.fr);
            } else {
                entity_iso_pos(e, bx, by);
                // Person exchange: the refusing TARGET's line (0x401F32
                // passes the exchange partner); targetless fails fall
                // back to the executor's own voice (PubFail's report).
                const Snap& s = snaps_[f.entity_index];
                if (s.valid && s.order_target1 > 0 &&
                    s.order_target1 <= ents.size())
                    fem = female_of(ents[s.order_target1 - 1],
                                    s.order_target1 - 1);
                else
                    fem = female_of(e, f.entity_index);
            }
            int fail_id = ob->fail.pick(rnd());
            // (row 40 closed): the bomb FAIL splits on
            // bit2 like the success — the bit2-SET (walk-in PLANT) fail voices
            // PrivFail 40 (0x4D2950 @0x4D2DAC); the bit2-CLEAR (stand-off THROW) fail keeps
            // PubFail 39 (@0x4D31C0).
            if (f.kind == core::OrderKind::BombBusiness &&
                f.entity_index < snaps_.size() &&
                snaps_[f.entity_index].valid &&
                snaps_[f.entity_index].order_area_small)
                fail_id = 40;
            // The Torch plant's fail (0x4D3AB0) voices PrivBomb 36 + rand % 3
            // (the occupier's reply 40 in his gender is not queued: no counterpart voice here).
            if (f.kind == core::OrderKind::TorchBusiness &&
                f.entity_index < snaps_.size() &&
                snaps_[f.entity_index].valid &&
                snaps_[f.entity_index].order_area_small)
                fail_id = 36 + static_cast<int>(rnd() % 3u);
            queue_bark(fail_id, fem, bx, by, "order fail");
        }
        for (const auto& x : exch) {
            if (prime || x.entity_index >= ents.size()) continue;
            if (human_gang < 0 || ents[x.entity_index].gang != human_gang) continue;
            // Per-till serve exchange (0x4CD730): OkWeak 52..55 when the
            // till pays, NotPaying 56..59 when it refuses — the owner's
            // line at the counter cell.
            int cx = 0, cy = 0;
            cell_iso_pos(x.fc, x.fr, cx, cy);
            queue_bark((x.refused ? 56 : 52) + static_cast<int>(rnd() % 4u),
                       owner_fem(x.fc, x.fr), cx, cy,
                       x.refused ? "till refused" : "till paid");
        }
    }

    // ---- detonation observer (rows) ----
    // Cell_OnViolenceEvent 0x524820 plays the blast at parameter-pick time:
    // bomb (fireKind 1) and molotov (2) -> def 46 through Sound_PlaySample46At
    // 0x6ABC40(96x, 96y, 10000) with the extra arg read as the RADIUS
    // override (heard across town, the 39/40/74 long-range family); torch/
    // incendiary (fireKind 3) -> def 74 through Sound_PlaySample74At
    // 0x6ABBE0 (the def's own 4999/10700/5350 fields). The recode
    // drains FireSystem's detonation feed — one row per APPLIED violence
    // event, so the sound follows the event exactly (an unarmed projectile
    // or one landing off a building strikes nothing and stays silent). The
    // old diff of the projectile list matched a projectile by its CELL,
    // which a flying projectile leaves every few ticks (each change would
    // have read as a blast). The blast anchors at the struck cell like every
    // other cell emitter (iso-anchor equivalence). The drain
    // always runs; prime frames discard (scene swaps must not blast stale
    // positions - the same convention as every other observer).
    for (const core::Detonation& d : world.fire().take_detonations()) {
        if (prime) continue;
        int cx = 0, cy = 0;
        cell_iso_pos(d.col, d.row, cx, cy);
        if (d.fire_kind == 3) {
            emit_command(kDefExplosion, cx, cy, lis, false, "torch fire");
        } else {
            // fireKind 1 bomb / 2 molotov: def 46 at radius 10000
            // (0x6ABC40's a4).
            emit_command(kDefSample46, cx, cy, lis, false,
                         d.fire_kind == 1 ? "bomb blast" : "molotov blast", kBlastDurationMs);
        }
    }

    // ---- a released shot's weapon layer (0x6A89D0) ----
    // There is no base gunshot. The shooter's own event node plays the weapon row of
    // his class (weapon_layer_def); the 51..58 pick the recode played here was the victim's
    // dying cry (0x6A89D0), now played from the dying person's own node.
    // s3: the anim event cue bumps the person's
    // pending sound-event count (here the def the cue asked for, `Snap::evq`); the row
    // requests the head of it on the person's one slot every update and takes it off only when
    // the request succeeds, so while the slot plays (or the shooter is out of range) the events
    // wait; a change of the action byte zeroes the count (SetPhase). CHOICE: the def is picked
    // at the cue (retail re-rolls the tommy's rand() & 1 on each request).
    // The tommy rows 42 / 60 are a LOOPING voice (def byte +14), started once per burst
    // and ended by the action leaving the hold set (person_slot_rows' tail check).
    for (const core::ShotRelease& r : world.orders().take_released_shots()) {
        if (prime || r.shooter_index >= ents.size()) continue;
        const int layer = weapon_layer_def(ents[r.shooter_index].raw_tag,
                                           r.weapon, rnd());
        if (layer < 0) continue;
        Snap& ss = snaps_[r.shooter_index];
        if (ss.evq.empty() || ss.evq_action != ents[r.shooter_index].action) {
            ss.evq.clear();
            ss.evq_action = ents[r.shooter_index].action;
        }
        ss.evq.push_back(layer);
    }
    // ---- Sound_PlayCombatOneShot 0x6ABCA0 cues ----------------
    // The core feeds one cue per retail call (OrderSystem::CombatSoundCue):
    // cat 3 at the assault grab (0x4DFCB0), cat 6 ricochet at the in-place
    // strike (0x4E0220, after its local-gang NoPlease bark rand%3+45), and
    // the fight emitters' cat 3 / 4 / 5 (0x6725A0). World point = the cue
    // cell + sub through the person anchor. Prime frames discard.
    for (const core::OrderSystem::CombatSoundCue& c :
         world.orders().take_combat_cues()) {
        if (prime) continue;
        // d.6: an anim event (+0xC5 += 1) waits on the actor's slot as a row token
        // (kEvRowToken); person_slot_rows picks the row when it asks.
        if (c.category == core::OrderSystem::CombatSoundCue::kAnimEvent) {
            if (c.actor_index1 == 0 || c.actor_index1 > ents.size()) continue;
            const std::size_t ai = c.actor_index1 - 1;
            Snap& ss = snaps_[ai];
            if (ss.evq.empty() || ss.evq_action != ents[ai].action) {
                ss.evq.clear();
                ss.evq_action = ents[ai].action;
            }
            ss.evq.push_back(kEvRowToken);
            continue;
        }
        core::Entity at;
        at.fine_col = c.col;
        at.fine_row = c.row;
        at.sub_x = c.sub_x;
        at.sub_y = c.sub_y;
        int cx = 0, cy = 0;
        entity_iso_pos(at, cx, cy);
        if (c.bark && human_gang >= 0 && c.gang == human_gang &&
            c.actor_index1 > 0 && c.actor_index1 <= ents.size()) {
            const std::size_t ai = c.actor_index1 - 1;
            queue_bark(kBarkNoPleaseBase + static_cast<int>(rnd() % 3u),
                       female_of(ents[ai], ai), cx, cy, "strike NoPlease");
        }
        const int def =
            c.category == core::OrderSystem::CombatSoundCue::kAnimStrike
                ? melee_row_def(c.anim_set, rng_)
                : c.category == core::OrderSystem::CombatSoundCue::kAnimKick
                ? combat_one_shot_def(2, rng_)   // 67 + ((rand&1)==0)
                : c.category == core::OrderSystem::CombatSoundCue::kAnimCoup
                ? combat_one_shot_def(6, rng_)   // 45
                : c.category == core::OrderSystem::CombatSoundCue::kAnimThrow
                      ? 48
                      : c.category == core::OrderSystem::CombatSoundCue::kAnimCamera
                            ? 62
                            : combat_one_shot_def(c.category, rng_);
        if (def >= 0) emit_command(def, cx, cy, lis, true, "combat one-shot");
    }
    // ---- Enemyspotted 2/3 (0x6F66E0 → 0x401F32 at the looker) ----
    // The core picks the id (rand % 2 + 2); the voice gender is the
    // looker's +0x28 bit 0 (female_of's stand-in where unauthored).
    for (const core::World::StreetLookBark& b : world.take_street_look_barks()) {
        if (prime || b.entity_index >= ents.size()) continue;
        if (ents[b.entity_index].gang != human_gang) continue;   // Only my own men speak up
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        queue_bark(b.bark, female_of(ents[b.entity_index], b.entity_index),
                   sx, sy, "enemy spotted");
    }
    // ---- sound 12 (Raid2) as the police squad's raid starts ----
    // 0x7477D0 phase 1 -> 3 plays it at the squad (0x401F32 -> 0x6ABEA0);
    // the core names the squad's leader. No gang gate.
    // The core queues the gang men's lines for every human gang. Another player's men
    // are not heard here; the police and everybody else are.
    const auto other_players = [&](std::uint32_t i) {
        return ents[i].gang != human_gang && world.human_gang(ents[i].gang);
    };
    for (const core::World::StreetLookBark& b : world.take_raid_barks()) {
        if (prime || b.entity_index >= ents.size() || other_players(b.entity_index)) continue;
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        // The street dispatch's ack (0x6DA6D0 @0x6DBAF5-@0x6DBB82): rand() & 3
        // == 0 -> 8, else a second rand() % 3 + 49 -> 49..51, in the head's voice.
        int id = b.bark;
        if (id == core::World::kBarkAckMarker) {
            const std::uint32_t r1 = rnd();
            id = (r1 & 3u) == 0 ? 8 : 49 + static_cast<int>(rnd() % 3u);
        }
        queue_bark(id, female_of(ents[b.entity_index], b.entity_index),
                   sx, sy, b.bark == core::World::kBarkAckMarker ? "street ack" : "police raid");
    }
    // ---- the lawyer's Employ Police barks ----
    // 0x75E0E0 / 0x75FFF0 call 0x401F32 at the lawyer with his +0x28 bit 0 (the core pushes
    // only the local gang's): the consent 13; the refusal 13 with 66 in 0x6ABEA0's second
    // slot (a7 = 0, the male voice); the enlist 49 + rand() % 3 (the CRT rand, rolled here).
    for (const core::OrderSystem::EmployPoliceBark& b : world.orders().take_employ_police_barks()) {
        if (prime || b.entity_index >= ents.size() || other_players(b.entity_index)) continue;
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        const bool fem = female_of(ents[b.entity_index], b.entity_index);
        if (b.kind == 3) {
            // The throw hold (0x4D2950): 0x401F32 id `(rand() & 1) + 2`.
            queue_bark(2 + static_cast<int>(rnd() & 1u), fem, sx, sy, "throw hold");
            continue;
        }
        if (b.kind == 4) {
            // teamsched r15 (0x4CE040 ph3): 0x401F32(x, y, 19, man +0x28 & 1, 63, target +0x28 & 1).
            const bool fem2 = b.target1 != 0 && b.target1 <= ents.size()
                                  ? female_of(ents[b.target1 - 1], b.target1 - 1)
                                  : false;
            queue_bark(19, fem, sx, sy, "donate", 63, fem2);
            continue;
        }
        if (b.kind != 0) {
            // The kind-41 bribe's answer (0x75F940 @0x75FBB6-@0x75FC23 accepted,
            // @0x75FA90-@0x75FB93 refused): 0x401F32(13, lawyer +0x28 & 1, id2, target +0x28 & 1)
            // with id2 = (rand() & 2) == 0 ? 65 : 70, or 49 + rand() % 3, in the target's voice.
            const bool fem2 = b.target1 != 0 && b.target1 <= ents.size()
                                  ? female_of(ents[b.target1 - 1], b.target1 - 1)
                                  : b.target_female;
            const int id2 = b.kind == 1 ? ((rnd() & 2u) == 0 ? 65 : 70)
                                        : 49 + static_cast<int>(rnd() % 3u);
            queue_bark(13, fem, sx, sy, "bribe answer", id2, fem2);
            continue;
        }
        const int first = b.first == 49 ? 49 + static_cast<int>(rnd() % 3u) : b.first;
        queue_bark(first, fem, sx, sy, "employ police", b.second, false);   // one call, two slots
    }

    // ---- per-entity observation ----------------------------------------
    // Gather the 0x6A5E40 police siren states during this same
    // read-only walk. A prisoner names the escort (def 69), which wins
    // over pursuit (def 14) in either store order. Requests still fire
    // in the event board's original order below.
    std::vector<std::uint8_t> police_state(ents.size(), 0);
    for (std::size_t i = 0; i < ents.size(); ++i) {
        const core::Entity& e = ents[i];
        if (e.kind == core::EntityKind::Person && e.on_map()) {
            if (e.arrested && e.escort_officer > 0 && e.escort_officer <= ents.size())
                police_state[e.escort_officer - 1] = 2;
            if (e.raw_tag >= 17 && e.raw_tag <= 20 && !police_state[i]) {
                const auto* q = world.orders().queue(i);
                const auto* cur = q ? q->current() : nullptr;
                if (cur && cur->kind == core::OrderKind::ArrestEscort) police_state[i] = 1;
            }
        }
        Snap& s = snaps_[i];
        int ex = 0, ey = 0;
        entity_iso_pos(e, ex, ey);

        const bool moved = s.valid && (s.col != e.fine_col || s.row != e.fine_row ||
                                       s.sx != e.sub_x || s.sy != e.sub_y);
        s.moved_t = moved ? 0.0 : s.moved_t + dt;

        // ---- vehicle one-shots (0x6A89D0 class 0xD rows) -------------
        // Horn (def 21, the +88 6/7 driver states): a driven car blocked mid-traffic -
        // stopped >1.5 s with another vehicle within one cell - honks on a cadence.
        // (GOCS v96): "driven" is the car's own state, as retail's
        // rows read it (+79 / +88 of the vehicle, no person): a journey's car with its
        // driver, or an ambient traffic car (it runs on its own; it had the synthetic
        // driver before).
        // The horn is the class-0xD car's third voice (ev+9 == 2;
        // 0x6A83D0 gives class 0xD three slots, class 0xC one), so the tag-12 van has none.
        // The engine-start one-shot that stood here (def 5 on a car pulling away) was the
        // van's row (class 0xC, +79 == 1 -> def 5); retail's class-0xD rows never ask for
        // def 5 or def 3. The van's def 5 is its first voice now (the loop pass below).
        if (!prime && !lis.paused && e.kind == core::EntityKind::Vehicle &&
            e.raw_tag != 12 && e.on_map() && car_running(e)) {
            if (!moved && s.moved_t > 1.5 && s.moved_t < 120.0) {
                s.horn_cd -= dt * std::max(1, lis.speed_mult);
                if (s.horn_cd <= 0.0) {
                    s.horn_cd = 4.0 + 0.5 * static_cast<double>(rnd() % 12u);
                    bool blocked = false;
                    for (std::size_t k = 0; k < ents.size() && !blocked; ++k) {
                        if (k == i) continue;
                        const core::Entity& o = ents[k];
                        if (o.kind != core::EntityKind::Vehicle || !o.on_map())
                            continue;
                        if (std::abs(static_cast<int>(o.fine_col) -
                                     static_cast<int>(e.fine_col)) <= 1 &&
                            std::abs(static_cast<int>(o.fine_row) -
                                     static_cast<int>(e.fine_row)) <= 1)
                            blocked = true;
                    }
                    if (blocked) s.horn_req = true;   // the car's slot 2 asks for def 21
                }
            } else {
                // Re-arm so a fresh stop waits ~4 s before the first honk.
                s.horn_cd = 2.5;
            }
        }

        // ---- the victim's dying cry (0x6A89D0, every class 16..34) ----
        // From his own event node while he is in life state 1 (the Die's fall, the recode's
        // `falling`; state 0 is alive): not latched (ev+10 & 0x10), slot idle (ev+10 & 1), anim
        // frame < 5; def = female ? (rand() & 1) + 57 : rand() % 5 + 51 at the def's own volume
        // (no -1000, 0x6AB330 L19), then the latch is set whether or not the request played (a
        // culled or late man never cries). The latch dies with the node: a new fall is a new
        // episode, and stop_all re-arms it (0x6ABA70's rebuild).
        if (e.kind == core::EntityKind::Person) {
            if (!e.falling) s.cry_latch = false;
            if (e.falling && !s.cry_latch && e.raw_tag >= 16 && e.raw_tag <= 34) {
                if (prime) {
                    s.cry_latch = true;   // adopt the state; history never back-voices
                } else if (in_window(e.fine_col, e.fine_row, lis)) {
                    // The row's gate: slot idle and unlatched ((ev+10 & 0x11) == 0), frame < 5.
                    const SoundNode* nd = board_.find(SoundNode::Kind::Owner,
                                                      static_cast<std::uint32_t>(i), 0);
                    const bool busy = nd != nullptr && nd->playing();
                    if (!busy && e.frame < 5) {
                        const bool fem = female_of(e, i);
                        s.cry_def = fem ? kDefDyingCryFemale + static_cast<int>(rnd() & 1u)
                                        : kDefDyingCryMale + static_cast<int>(rnd() % 5u);
                        s.cry_latch = true;   // set whether or not the request plays
                    }
                }
            }
        }

        if (s.valid && !prime && e.kind == core::EntityKind::Person) {
            // Death flip: the killer's Targetdead report (the executors' tail).
            // no gunshot, no scream and no ManDie here - the street Die's sound is the cry above, and
            // Samples\ManDie.wav etc. are management-book handlers only.
            if (s.alive && !e.alive) {
                // A killer whose current order targets this victim reports
                // it (the executors' tail: rand%2 + 74 Targetdead) — the
                // shoot family plus the bribe/intimidate/kidnap/abduct
                // sites whose rows carry the same rand+74 line.
                for (std::size_t k = 0; k < ents.size(); ++k) {
                    const core::OrderQueue* q = world.orders().queue(k);
                    const core::Order* cur = q != nullptr ? q->current() : nullptr;
                    if (cur == nullptr ||
                        !has_targetdead_tail(
                            static_cast<std::uint8_t>(cur->kind)))
                        continue;
                    if (cur->target_index1 != static_cast<std::uint32_t>(i) + 1)
                        continue;
                    // Every executor's bark sits behind the local-gang gate
                    // (game+0x210 == this+0x74, e.g. 0x4D6E40 L297); a rival killer
                    // neither barks nor draws, and the next killer is still tried.
                    if (human_gang < 0 || ents[k].gang != human_gang) continue;
                    int kx = 0, ky = 0;
                    entity_iso_pos(ents[k], kx, ky);
                    queue_bark(74 + static_cast<int>(rnd() % 2u),
                               female_of(ents[k], k), kx, ky, "target dead");
                    break;
                }
            }
            // Arrest flip: the escorting officer shouts Freeze (10, the
            // 0x5867D0/0x7496F0 sites; police are male-only in the rip, ungated).
            // The suspect's NoArrest/GotMe 64/48 (0x4D9FB0 / 0x49A530)
            // are core pushes at the reaction (World::surrenders_to), local gang only.
            if (!s.arrested && e.arrested) {
                if (e.escort_officer > 0 && e.escort_officer <= ents.size()) {
                    int ox = 0, oy = 0;
                    entity_iso_pos(ents[e.escort_officer - 1], ox, oy);
                    queue_bark(10, false, ox, oy, "freeze");
                }
            }
        }

        // Order transitions -> the bark call table (gang persons only; the
        // civilian director's GoTo legs stay silent via the gang gate).
        const core::OrderQueue* q = world.orders().queue(i);
        const core::Order* cur = q != nullptr ? q->current() : nullptr;
        if (e.kind == core::EntityKind::Person && e.gang >= 0 && e.on_map()) {
            const int now_kind =
                cur != nullptr
                    ? static_cast<int>(static_cast<std::uint8_t>(cur->kind))
                    : -1;
            const int was_kind = s.has_order ? s.order_kind : -1;
            // A bark spoken by a gang person is emitted for the human gang
            // only (gate game+0x210 == this+0x74 at every executor site, 0x4CB340 L60 ..
            // 0x75FFF0 L53); the snapshots below stay kept for every gang.
            const bool local_gang = human_gang >= 0 && e.gang == human_gang;
            if (s.valid && now_kind != was_kind) {
                if (!prime) {
                    // Completion: the exchange line where the unit stands.
                    // Kill/Shoot completions are voiced by the victim-death
                    // handler (Targetdead); Extort by the racket-flip sweep.
                    // An order that pushed failure feedback this
                    // frame takes its FAIL branch bark instead (drained
                    // above) — the success line is suppressed, matching
                    // retail's one-branch exchange pick.
                    // The reply is the COUNTERPART's line (0x401F32 passes
                    // the exchange partner), so a person target's gender
                    // routes it; targetless exchanges fall back to the unit.
                    const bool failed_now =
                        std::find(failed_frame.begin(), failed_frame.end(),
                                  static_cast<std::uint32_t>(i)) !=
                        failed_frame.end();
                    if (local_gang && was_kind >= 0 && e.alive && !failed_now &&
                        !is_shoot_order(static_cast<std::uint8_t>(was_kind)) &&
                        was_kind != 0x12) {
                        const OrderBarks* ob =
                            order_barks(static_cast<std::uint8_t>(was_kind));
                        if (ob != nullptr && ob->complete.valid()) {
                            bool fem = female_of(e, i);
                            if (s.order_target1 > 0 &&
                                s.order_target1 <= ents.size())
                                fem = female_of(ents[s.order_target1 - 1],
                                                s.order_target1 - 1);
                            int bark_id = ob->complete.pick(rnd());
                            // (rows 36..38 closed):
                            // the bomb SUCCESS bark splits on the order's
                            // bit2 — the bit2-SET (walk-in PLANT) arm voices PrivBomb
                            // 36..38 (0x4D2950 @0x4D2D28 rand%3+36); the
                            // bit2-CLEAR (stand-off THROW) arm keeps PubBomb 32..35
                            // (@0x4D30C5 rand%4+32).
                            if (was_kind == 0x19 && s.order_area_small)
                                bark_id = 36 + static_cast<int>(rnd() % 3u);
                            queue_bark(bark_id, fem, ex, ey,
                                       "order complete");
                        }
                    }
                    // Issue: the executor's opening line (or the generic
                    // Uh-Huh!/Ah-Ah! assignment ack) in the unit's voice.
                    if (local_gang && now_kind >= 0 && e.alive) {
                        const OrderBarks* ob =
                            order_barks(static_cast<std::uint8_t>(now_kind));
                        if (ob != nullptr && ob->issue.valid())
                            queue_bark(ob->issue.pick(rnd()), female_of(e, i),
                                       ex, ey, core::order_name(cur->kind));
                    }
                }
            }
            // (gunfire plays per released shot from the OrderSystem
            // feed above — the old 0.8 s + 0.1*rand%8 cadence timer here,
            // which approximated the resolver's cooldown, is retired.)
            s.has_order = cur != nullptr;
            s.order_kind = cur != nullptr ? static_cast<std::uint8_t>(cur->kind)
                                          : std::uint8_t{0};
            s.order_area_small =
                cur != nullptr && (cur->flags & core::kOrderAreaSmall) != 0;
            s.order_target1 = cur != nullptr ? cur->target_index1 : 0;
        } else {
            s.has_order = false;
            s.order_target1 = 0;
        }

        s.valid = true;
        s.alive = e.alive;
        s.arrested = e.arrested;
        s.col = e.fine_col;
        s.row = e.fine_row;
        s.sx = e.sub_x;
        s.sy = e.sub_y;
    }

    // ---- racket flips (extortion success: perp line + owner capitulates) --
    if (grid != nullptr) {
        const std::vector<core::Cell>& cells = grid->cells();
        if (prev_racket_.size() != cells.size())
            prev_racket_.assign(cells.size(), -1);
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::int8_t g = cells[c].racket_gang;
            if (!prime && g >= 0 && g == human_gang && prev_racket_[c] < 0) {   // Local gang only
                int cx = 0, cy = 0;
                cell_iso_pos(cells[c].fine_col, cells[c].fine_row, cx, cy);
                // Order12_ExtortBusiness exchange: Extort1..4 (the gang
                // perp - male stock walks) then the owner's OkWeak1..4
                // (success path). The owner entity is not tracked on the
                // cell, so their gender is the same deterministic identity
                // hash applied to the cell coordinate.
                // One 0x6ABEA0 call: Extort1..4 (the perp) then the owner's OkWeak
                // (0x4D0B10 draws the second id first).
                const bool owner_fem =
                    (((cells[c].fine_col * 31u) ^ cells[c].fine_row) & 1u) != 0;
                const int ok_id = 52 + static_cast<int>(rnd() % 4u);
                queue_bark(25 + static_cast<int>(rnd() % 4u), false, cx, cy,
                           "extort", ok_id, owner_fem);
            }
            prev_racket_[c] = g;
        }
    }

    // ---- speech pump (SoundMgr_UpdateSpeech 0x6AC400) -------------
    // Once per street update, and only where 0x709380 would run it
    // (not while the pause flag is set: it calls the stop-all 0x6ABA70 there,
    // which keeps the speech). ONE action per pump, slot 0 -> 1 -> 2:
    //  - slot 0 pending, handle idle: distance gate (d < 535 plays through
    //    0x7301E0 with flags 0 = flat, centred, full level; else ALL three
    //    slots are deleted); handle busy and the stream done
    //    (0x730F80): stop it, handle = -1, free slot 0;
    //  - else slot 1 / slot 2: idle -> stream it with NO distance test,
    //    busy and done -> free it.
    // There is no speed test here: fast speed only refuses NEW calls at 0x6ABEA0.
    if (!lis.paused) {
        if (stream_busy_) stream_left_ -= dt;
        const auto start_slot = [&](int k) {
            AudioEvent ev;
            ev.type = AudioEvent::Type::Bark;
            ev.bark_id = slots_.id[k];
            ev.female = slots_.female[k];
            ev.left = 1.0f;    // 0x403995 flags 0: no pan, no volume control
            ev.right = 1.0f;
            ev.what = slots_.what;
            ev.ex = slots_.x;
            ev.ey = slots_.y;
            if (snd_debug_enabled())
                std::printf("[snd] bark %d '%s' [%s] (%s) at (%d,%d)\n",
                            ev.bark_id,
                            bark_name(ev.bark_id) != nullptr ? bark_name(ev.bark_id) : "?",
                            ev.female ? "F" : "M", ev.what, ev.ex, ev.ey);
            out.push_back(std::move(ev));
            stream_busy_ = true;
            stream_left_ = 1.0;   // nominal until the app reports the real length
        };
        const auto finish_slot = [&](int k) {
            stream_busy_ = false;   // 0x730CB0 stop, handle = -1
            slots_.used[k] = false;
        };
        int pending = -1;
        for (int k = 0; k < 3 && pending < 0; ++k)
            if (slots_.used[k]) pending = k;
        if (pending == 0) {
            if (!stream_busy_) {
                // 0x6AC400: the call's world point against the view
                // centre. The recode keeps the bark point in the iso anchor
                // space (x = X + Y, the retail sx term; its y carries the
                // anchor's -11 where retail's row bias is -48), so the bias
                // is corrected here: by = y - 37 = (Y - X) / 2 - 48.
                const double dx = static_cast<double>(slots_.x) - lis.x;
                const double dy = static_cast<double>(slots_.y - 37) - lis.y;
                const int bdist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
                if (bdist < kSpeechMaxDist) {
                    start_slot(0);
                } else {
                    if (snd_debug_enabled())
                        std::printf(
                            "[snd] drop bark %d '%s' (%s) at (%d,%d) dist %d >= max %d\n",
                            slots_.id[0],
                            bark_name(slots_.id[0]) != nullptr ? bark_name(slots_.id[0]) : "?",
                            slots_.what, slots_.x, slots_.y, bdist, kSpeechMaxDist);
                    slots_ = SpeechSlots{};   // all three slots deleted
                }
            } else if (stream_left_ <= 0.0) {
                finish_slot(0);
            }
        } else if (pending > 0) {
            if (!stream_busy_)
                start_slot(pending);
            else if (stream_left_ <= 0.0)
                finish_slot(pending);
        }
    }

    // ---- the event board (557 / 558): 0x6A5E40's node list over the owner window ----
    // Every owner of a class with slots (0x6A83D0) inside the 20 x 20 window gets one node per
    // slot (0x6A7B50); the rows below ask for their def through 0x6AB330's request (a slot that
    // plays refuses, the shared roll gates the periods, the priority byte ranks it), then one
    // sort / promote (0x6A86A0) keeps at most five nodes playing. The old loops_ / second-voice
    // pools and their engine-voice cap are gone: this is the only voice limit.
    loops_.clear();
    clock_s_ += dt;
    board_.begin(clock_s_);
    {
        // 0x6AB330's roll, SoundMgr+10200: rand(), re-rolled once per 100 ms
        // in 0x6A5E40. Its own RNG: presentation only, it never touches the sim's.
        second_roll_s_ -= dt;
        if (second_roll_s_ <= 0.0) {
            second_roll_ = second_rng_.next_u32();
            second_roll_s_ = 0.1;
        }
        // 0x6A6D60 (the Rooftop / City Plan listener) never runs the owner pass
        // (0x6A7B50 a7 & 2): no owner node is listed, none asks, and the board drops the old ones.
        // Residual: retail's shift case keeps the street's owner nodes (0x6A7DB0 culls only cell
        // nodes) until the next full rebuild (a command's +10120, or a move past header +8 = 2).
        for (std::size_t i = 0; !lis.map_view && i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            // A person in the Die's fall is still a listed owner (life state 1, the dying row).
            if (!e.on_map() && !(e.falling && !e.custody && !e.aboard)) continue;
            const int slots = sound_slot_count(e.raw_tag);
            if (slots == 0) continue;                         // 0x6A83D0: no node
            if (!in_window(e.fine_col, e.fine_row, lis)) continue;
            int ex = 0, ey = 0;
            entity_iso_pos(e, ex, ey);
            const std::uint32_t owner = static_cast<std::uint32_t>(i);
            SoundNode* nd[3] = {nullptr, nullptr, nullptr};
            board_.make_room(3);   // the three pointers stay good while the slots are touched
            for (int k = 0; k < slots && k < 3; ++k)
                nd[k] = &board_.touch(SoundNode::Kind::Owner, owner,
                                      static_cast<std::uint8_t>(k), ex, ey);
            SoundNode& n0 = *nd[0];
            int sample = -1;
            if (e.raw_tag == 9 || e.raw_tag == 10) {
                // Class 9, the train head; class 10 carriages
                // have no row. Its rows outrank the generic vehicle rows.
                if (e.raw_tag == 9) {
                    // 0x6A89D0 asks for its def every update, and 0x6AB330
                    // refuses it while the slot's voice plays. So def 6, a loop,
                    // runs on through state 4 until state 0 stops it (def 18 only
                    // sounds if the slot was silent), and the one-shots hold def 6
                    // back until they end.
                    const int st = world.rail().train_state();
                    sample = train_state_sample(st);
                    if (st == 0) {
                        // (0x6A89D0 case 9): the dwell stops whatever slot 0
                        // plays (17, 6 or 18) at once (StopVoice 0x4017AD); the slot-1 def 16 is
                        // untouched (no state test on it).
                        if (n0.playing()) {
                            if (!n0.loops()) {
                                AudioEvent stop;
                                stop.type = AudioEvent::Type::StopVoice;
                                stop.voice_key = n0.id();
                                stop.what = "train dwell cut";
                                out.push_back(std::move(stop));
                            }
                            board_.stop(n0);
                        }
                        sample = -1;
                    }
                }
            } else if (e.raw_tag == 8) {
                // Class 8, the tram: sample 0 while moving
                // (owner+79; the "person A" label is wrong).
                // (lane gaps1to1 r4), REDUCTION (named, closed): the tram's
                // +79 has no writer in its update 0x621020 (vt+0x38; no byte store at +0x4F) and
                // the +79 writers of the corpus's movers are the car family's (0x611300 0 / 4,
                // 0x615730 / 0x615970 6, 0x617090 1); what the tram's byte holds after its
                // scenario / ctor load was not settled statically, and RailSystem keeps no such
                // byte. The stand-in (moved within 0.35 s) stays; a capture of a tram's +0x4F
                // over a run settles it.
                if (snaps_[i].moved_t < 0.35) sample = 0;
            } else if (e.kind == core::EntityKind::Person && police_state[i] != 0) {
                sample = police_state[i] == 1 ? kSampleSiren
                                              : kSampleSirenPrecinct;
            } else if (e.kind == core::EntityKind::Vehicle && e.raw_tag == 12) {
                // Class 0xC, the van (0x605EB0 writes +10 = 12).
                // 0x6A89D0 case 0xC: +79 == 0 stops the voice, +79 == 1 (the mover's
                // moving state, 0x6121F0 L497 / L595 / L615) asks for def 5, any other
                // state (4 / 6, held) for def 3. The mover's byte; a van
                // with no mover keeps the stand-in (moving within 0.35 s for 1).
                if (mover79[i] >= 0) {
                    if (mover79[i] == 1) sample = kSampleEngineStart;   // def 5
                    else if (mover79[i] != 0) sample = kSampleVehicleIdle;   // def 3
                } else if (snaps_[i].moved_t < 0.35) {
                    sample = kSampleEngineStart;   // def 5, a one-shot asked for again
                } else if (car_running(e)) {
                    sample = kSampleVehicleIdle;   // def 3
                }
            } else if (e.kind == core::EntityKind::Vehicle &&
                       (mover79[i] >= 0 ? mover79[i] != 0
                                        : (snaps_[i].moved_t < 0.35 || car_running(e))))
                // class 0xD: +79 != 0 -> def 2, moving or held (case 0xD, ev+9 == 0:
                // the siren test fails for a car of no force, then def 2). It asked for
                // def 3 while held: that is the van's row. The mover's byte.
                sample = kSampleVehicleDrive;
            // ev+9 == 1, the owner's second voice. Tram and train
            // run it whenever the owner is listed; a class-0xD car while its +79 is set
            // (the same stand-in as its first voice, moving or held;
            // case 0xD's ev+9 == 1 arm asks for def 4 on +79 alone).
            int second = -1;
            if (e.raw_tag == 8)
                second = kSampleTramBell;   // def 1
            else if (e.raw_tag == 9)
                second = 16;
            else if (e.raw_tag == 13 && e.kind == core::EntityKind::Vehicle &&
                     (mover79[i] >= 0 ? mover79[i] != 0
                                      : (snaps_[i].moved_t < 0.35 || car_running(e))))
                second = 4;
            // Slot 0. The state-end rows stop a looping voice (0x4017AD); a loop whose row now
            // names another def restarts on it (CHOICE: the recode's stand-in states swap defs
            // - drive / idle, the two sirens - where retail's rows stop and ask again; the
            // train keeps its refusal, state 4 never cuts def 6).
            // (A tommy burst's loop belongs to the person rows below, not to these states.)
            const bool burst = (n0.flags & SoundNode::kBurst) != 0;
            if (sample < 0) {
                if (n0.playing() && n0.loops() && !burst) board_.stop(n0);
            } else {
                if (n0.playing() && n0.loops() && n0.def != sample && e.raw_tag != 9 && !burst)
                    board_.stop(n0);
                (void)ask(n0, sample, lis);
            }
            if (slots >= 2 && second >= 0) (void)ask(*nd[1], second, lis, false, "second voice");
            // Slot 2 (the car's skid / horn def 21), requested on the blocked-car cadence.
            if (slots >= 3 && snaps_[i].horn_req) (void)ask(*nd[2], kSampleHorn, lis, false, "horn");
            snaps_[i].horn_req = false;
            if (e.kind == core::EntityKind::Person) person_slot_rows(i, e, n0, lis);
        }
        // The cell nodes of the window (0x6A7B50 a7 & 1), rebuilt when the camera block
        // moves and kept across the per-update owner rebuilds; each asks for its def through
        // 0x6AB3E0 (a playing node is not restarted). CHOICE: a strip rebuild of a short camera
        // move (header +8 = 2) and a full rebuild produce the same set; one full pass is used.
        if (grid != nullptr) {
            int cc = 0, cr = 0;
            camera_block(lis, cc, cr);
            if (cell_grid_ != grid || cell_grid_cells_ != n_cells || cc != cell_block_c_ ||
                cr != cell_block_r_) {
                cell_grid_ = grid;
                cell_grid_cells_ = n_cells;
                cell_block_c_ = cc;
                cell_block_r_ = cr;
                cell_sites_.clear();
                const int cols = board_.window_cols(), rows = board_.window_rows();
                for (int fr = cr - rows / 2; fr < cr + (rows - rows / 2); ++fr) {
                    for (int fc = cc - cols / 2; fc < cc + (cols - cols / 2); ++fc) {
                        if (fc < 0 || fr < 0) continue;
                        const core::Cell* cell = grid->at(static_cast<std::uint32_t>(fc),
                                                          static_cast<std::uint32_t>(fr));
                        if (cell == nullptr || cell_sound_nodes(*grid, *cell) == 0) continue;
                        CellSite cs;
                        cs.col = static_cast<std::uint16_t>(fc);
                        cs.row = static_cast<std::uint16_t>(fr);
                        cs.key = (static_cast<std::uint32_t>(fr) << 10) |
                                 static_cast<std::uint32_t>(fc & 1023);
                        cell_iso_pos(fc, fr, cs.x, cs.y);
                        cell_sites_.push_back(cs);
                    }
                }
            }
            for (const CellSite& cs : cell_sites_) {
                const core::Cell* cell = grid->at(cs.col, cs.row);
                if (cell == nullptr) continue;
                SoundNode& n = board_.touch(SoundNode::Kind::Cell, cs.key, 0, cs.x, cs.y);
                const int def = cell_sound_def(*grid, *cell, second_roll_, cell_rng_, n.playing());
                if (def >= 0) (void)ask(n, def, lis);
            }
        }
    }

    // ---- ambient beds (the AmbientDef consumer) --------------------
    update_ambient_beds(out, lis, dt);

    // The command row (0x6A89D0 case 0x26): measured against the camera every update.
    // Playing: past its deadline (+36) or out of range -> priority 0xFF (a loop is stopped, a
    // one-shot released); not playing and already started -> dead; never started and out of range
    // -> dead; else it waits for a voice (pending) with fresh gains.
    for (SoundNode& n : board_.nodes()) {
        if (n.kind != SoundNode::Kind::Command) continue;
        if (!n.playing() && n.started_once) {
            n.sticky = false;
            n.seen = false;
            continue;
        }
        int base_vol, min_d, max_d, dop;
        clip_def(n.def, base_vol, min_d, max_d, dop);
        const double dx = static_cast<double>(n.x) - lis.x;
        const double dy = static_cast<double>(n.y) - lis.y;
        const int dist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
        const int vol = attenuate_volume(n.base_vol >= 0 ? n.base_vol : base_vol, dist, min_d, max_d);
        const bool expired = n.deadline_s > 0.0 && clock_s_ >= n.deadline_s;
        if (vol < 0 || expired) {
            if (n.playing()) {
                n.prio = 0xFF;
            } else {
                n.sticky = false;
                n.seen = false;
                n.flags = 0;
            }
            continue;
        }
        n.vol = vol;
        float l, r;
        pan_gains(curve_.pan_cb(static_cast<int>((lis.x - static_cast<double>(n.x)) * lis.zoom)),
                  l, r);
        const float g = curve_.vol_gain(vol);
        n.left = g * l;
        n.right = g * r;
    }

    // 0x6A8580 / 0x6A78C0 / 0x6A86A0: continuity, sort, promote under the cap.
    board_.resolve();
    for (const SoundNode& n : board_.nodes()) {
        if (!n.playing()) continue;
        if (n.loops()) {
            LoopWant w;
            // Owner nodes key by entity index; the other kinds get disjoint high-bit keys.
            w.entity = n.kind == SoundNode::Kind::Cell      ? (0xA0000000u | n.key)
                       : n.kind == SoundNode::Kind::Command ? (0x40000000u | n.key)
                       : n.kind == SoundNode::Kind::Ambient ? (0x60000000u | n.key)
                                                            : n.key;
            w.slot = n.slot;
            w.inst = n.inst;
            w.sample = n.def;
            w.left = n.left;
            w.right = n.right;
            w.freq_ratio = n.freq;
            loops_.push_back(w);
        } else if (n.started_now) {
            AudioEvent ev;
            ev.type = AudioEvent::Type::Clip;
            ev.sample = n.def;
            ev.inst = n.inst;
            ev.left = n.left;
            ev.right = n.right;
            ev.voice_key = n.id();
            ev.combat = n.combat;
            ev.what = n.what;
            ev.ex = n.x;
            ev.ey = n.y;
            if (snd_debug_enabled())
                std::printf("[snd] clip %d '%s' inst %d at (%d,%d) dist %d gain %.2f/%.2f\n", n.def,
                            n.what, n.inst, n.x, n.y, n.dist, ev.left, ev.right);
            out.push_back(std::move(ev));
        }
    }
    board_.drop_dead_commands();
    if (snd_debug_enabled()) {
        for (const LoopWant& p : prev_loops_) {
            bool still = false;
            for (const LoopWant& w : loops_)
                if (w.entity == p.entity && w.sample == p.sample) still = true;
            if (!still)
                std::printf("[snd] loop- ent %u sample %d\n", p.entity, p.sample);
        }
        for (const LoopWant& w : loops_) {
            bool had = false;
            for (const LoopWant& p : prev_loops_)
                if (p.entity == w.entity && p.sample == w.sample) had = true;
            if (!had)
                std::printf("[snd] loop+ ent %u sample %d gain %.2f/%.2f\n", w.entity, w.sample,
                            w.left, w.right);
        }
        prev_loops_ = loops_;
    }

    primed_ = true;
    return out;
}

// s1h / s3: the person classes' one slot (0x6A89D0). In order: the dying cry the
// observer drew (requested on the slot; the latch is already set whether or not it plays), the
// tail of a tommy burst when the action left the hold set, and the head of the
// pending sound-event count (the weapon row: the count drops only when the request succeeds,
// the tommy row latches 0x20 whenever the count is non-zero).
void SoundEventService::person_slot_rows(std::size_t i, const core::Entity& e, SoundNode& n,
                                         const SoundListener& lis) {
    Snap& s = snaps_[i];
    if (e.action != s.evq_action) {   // SetPhase 0x6F63F0 zeroes the counts
        s.evq.clear();
        s.evq_action = e.action;
    }
    if (s.cry_def >= 0) {
        (void)ask(n, s.cry_def, lis, false, "dying cry");
        s.cry_def = -1;
    }
    const std::uint8_t a = e.action;
    const bool hold = a == 7 || a == 8 || a == 9 || a == 11 || a == 12 || a == 14 || a == 15 ||
                      a == 16;
    if ((n.flags & SoundNode::kBurst) != 0 && !hold) {
        // The default arm: stop the loop, clear its bits, request 43 after 42 else 61.
        n.prio = 0xFF;
        const bool was_loop = n.playing();
        if (was_loop) board_.stop(n);
        n.flags = static_cast<std::uint8_t>(n.flags & ~(SoundNode::kLoop | SoundNode::kPending));
        (void)was_loop;
        (void)ask(n, n.def == kDefTommyLoopA ? kDefTommyTailA : kDefTommyTailB, lis, true,
                  "tommy tail");
        n.flags = static_cast<std::uint8_t>(n.flags & ~SoundNode::kBurst);
    }
    if (!s.evq.empty() && s.evq.front() == kEvRowToken) {
        // d.6: 0x6A89D0, one request per update while +0xC5 != 0, the
        // count down only when the request succeeds.
        bool burst = false;
        const int def = person_event_row(a, e.anim_set, n.playing(), rng_, burst);
        if (def >= 0) {
            const bool ok = ask(n, def, lis, true, "anim event");
            if (ok) s.evq.erase(s.evq.begin());
            if (burst) n.flags = static_cast<std::uint8_t>(n.flags | SoundNode::kBurst);
        }
    } else if (!s.evq.empty() && (a == 7 || a == 8 || a == 9)) {
        const int def = s.evq.front();
        const bool tommy = def == kDefTommyLoopA || def == kDefTommyLoopB;
        const bool ok = ask(n, def, lis, true, "weapon shot");
        if (ok) s.evq.erase(s.evq.begin());
        if (tommy) n.flags = static_cast<std::uint8_t>(n.flags | SoundNode::kBurst);
    }
}

// The ambient sound bed, closing the last soundscape gap: Sound.dat's
// 60-byte AmbientDef table was parsed (assets/sound_dat.h) and never consumed,
// leaving the city silent between positional loops.
//
// RETAIL ADJUDICATION (the item asks for it; faithful, not invented -
// every claim reads from the decompiled corpus):
//   * SoundMgr_BuildAmbientSources 0x6AB490 allocates ONE persistent runtime
//     emitter per 60-byte def at Sound.dat load; the stock file carries
//     exactly TWO, binding 36-byte clip rows 7 and 8 (2.35 s / 1.54 s hums,
//     non-looping: both rows carry loop byte 0).
//   * The master update 0x6A5E40 re-appends one event node per emitter into
//     the live event list every rebuild sweep with ZEROED world coordinates,
//     and the cull pass 0x6A7DB0 skips owner-carrying nodes: the beds are
//     CITY-GLOBAL - no position, no distance attenuation, no camera-zone
//     keying, no cell filter. (coverage_11's "Sound_AmbientCellFilter"
//     0x6AC6D0 is re-identified as the per-weapon
//     animation discharge gate; the corpus has no ambient zone map.)
//   * The class-0x25 arm of SoundMgr_UpdateEntitySound 0x6A89D0 is the
//     scheduler: when the bed's voice is idle and its deadline has passed it
//     re-rolls volume/pitch/pan and re-fires the clip as a plain one-shot,
//     then arms the next deadline at now + def[13] + rand()%def[14] ms
//     (stock 5000/10000 = a hum every 5-15 s per bed). No crossfade, no bed
//     switching - both beds run for the whole session.
//   * Per-fire rolls (same arm, only when min != max): the event VOLUME word
//     rolls in [def[1],def[2]) = [100,1500) linear units through the Log.dat
//     curve (~-61..-19 dB - a quiet wash under the positional layer); the
//     PAN rolls in [def[5],def[6]) DirectSound centibels (bed 0 spans the
//     full stereo field, bed 1 [-1000,10000) sits right-of-centre); the
//     stock pitch bounds are pinned 22050/22050 so pitch never rolls (the
//     0x6AC800 ctor seeds the word at 22050).
//   * AmbientSource_UpdateDrift 0x6AC9D0 (the 100 ms pan/pitch/volume
//     random-walk between the same bounds) exists but is DORMANT for the
//     shipped data: all six step/flip-period fields (raw[7..12]) are zero
//     and the walk only moves on a nonzero step. The audible retail
//     mechanism is the re-fire re-roll above.
//   * No day-cycle arm: nothing in the 0x6A series reads clock state
//     And records no weather/ambient system beyond
//     props/boats/trains. Beds run whenever the city runs.
//
// RECODE MAPPING: each fire goes through the ordinary one-shot AudioEvent
// path (app: play_panned -> the SFX mixer gain + SP_SOUND gate, like every
// other clip), with the rolled volume mapped through the same Log.dat curve
// and the rolled pan applied verbatim (it is already DirectSound pan
// centibels). The bed clock is GetTickCount and runs through pause (update()'s gate
// advances it); no bed fires while the street frame is gated, a hum still playing refuses its
// bed (0x6A89D0), and the stop-all stops the hum. On the first run frame after a pause
// each bed whose deadline elapsed fires once and re-arms from `now`. Fast-forward stays
// wall-clock like retail. Presentation-only by construction: wall-clock dt, a dedicated RNG,
// zero sim reads - determinism digests unaffected.
// (lane gaps1to1 r2): 0x702470, run by the 0x7023F0 timer every 1000 ms
// (070/00702470.txt; disasm @0x70248C-@0x7024FD): per handle in order, rand() & 7 >= 3, then
// 0x4016E0 = 0x733BB0's status (playing or looping: skip), then volume -(rand() & 0x1FFF), pan
// (rand() & 0x3FFF) - 0x2000 (hundredths of a dB, the DirectSound units the pan curve takes)
// and one Play (0x733910, flags 0). Handle k plays raw k (k < 5), else raw (k - 5) / 2.
// REDUCTION (named): the app's stop-all on a paused street frame stops these one-shots with the
// event voices (retail's are separate buffers 0x6ABA70 does not reach).
void SoundEventService::construction_timer(std::vector<AudioEvent>& out, double dt) {
    build_clock_s_ += dt;
    if (build_clock_s_ < build_next_s_) return;
    build_next_s_ += 1.0;
    if (build_next_s_ <= build_clock_s_) build_next_s_ = build_clock_s_ + 1.0;
    for (int k = 0; k < kConstructionHandles; ++k) {
        if ((build_rng_.next_u32() & 7u) < 3u) continue;
        const int raw = k < kConstructionRawCount ? k : (k - kConstructionRawCount) / 2;
        const int sample = kSampleConstructionBase + raw;
        if (instance_playing_ && instance_playing_(sample, k)) continue;
        const int vol = -static_cast<int>(build_rng_.next_u32() & 0x1FFFu);
        const int pan = static_cast<int>(build_rng_.next_u32() & 0x3FFFu) - 0x2000;
        float l, r;
        pan_gains(pan, l, r);
        const float g = centibels_to_gain(vol);   // SetVolume takes hundredths of a dB
        AudioEvent ev;
        ev.type = AudioEvent::Type::Clip;
        ev.sample = sample;
        ev.inst = k;
        ev.voice_key = 0xC0000000u | static_cast<std::uint32_t>(k);
        ev.left = g * l;
        ev.right = g * r;
        ev.what = "construction";
        out.push_back(std::move(ev));
    }
}

void SoundEventService::update_ambient_beds(std::vector<AudioEvent>& out,
                                            const SoundListener& lis,
                                            double dt) {
    (void)lis;
    (void)out;
    bed_clock_s_ += dt;
    if (dat_ == nullptr || dat_->ambients().empty()) return;
    const std::vector<assets::AmbientDef>& defs = dat_->ambients();
    if (beds_.size() != defs.size()) beds_.assign(defs.size(), AmbientBed{});
    for (std::size_t i = 0; i < beds_.size(); ++i) {
        const assets::AmbientDef& d = defs[i];
        AmbientBed& b = beds_[i];
        // The emitter's own event node (0x6A5E40: one per ambient def, every rebuild,
        // no position: city-global), requested through the class-0x25 row below. Priority = the
        // def's flag byte (+44 = 10, L688), so a bed is the first thing the 5-voice cap drops.
        SoundNode& n = board_.touch(SoundNode::Kind::Ambient, static_cast<std::uint32_t>(i), 0, 0, 0);
        // 0x6A89D0: a bed whose hum still plays never re-fires (and keeps its deadline).
        if (n.playing()) continue;
        // deadline 0 or strictly in the past; retail's initial deadline is the refire
        // base as an absolute GetTickCount value (0x6AB490), always past, so the first update fires.
        if (!(b.next_fire_s == 0.0 || b.next_fire_s < bed_clock_s_)) continue;
        // Arm the next deadline first (now + rand() % mod + base; the retail rand() clone keeps
        // the roll idiom bit-for-bit). A refire_rand of 0 would divide by zero in retail; the
        // recode's guard (mod 1) and the 100 ms floor are crash hygiene, unreachable with the
        // stock Sound.dat (base 5000, mod 10000).
        const std::uint32_t mod =
            d.refire_rand_ms() > 0
                ? static_cast<std::uint32_t>(d.refire_rand_ms())
                : 1u;
        const double wait_ms = std::max(
            100.0, static_cast<double>(std::max(0, d.refire_base_ms())) +
                       static_cast<double>(bed_rng_.next_u32() % mod));
        b.next_fire_s = bed_clock_s_ + wait_ms / 1000.0;
        const int clip = d.clip_index();
        if (clip < 0 || !dat_->valid_clip(static_cast<std::size_t>(clip)))
            continue;
        // The roll uses ONE rand() for all three fields (L674; @0x6A9715 kept in var_4): the
        // volume v % (max - min) + min and the pan v % (pmax - pmin) + pmin, each only when its
        // bounds differ (equal bounds hold the initial value - volume starts at def[1], pan at
        // centre, the 0x6AB490/0x6AC800 initial state). The pitch field never rolls with stock data.
        const std::uint32_t v = bed_rng_.next_u32();
        int vol_word = d.vol_roll_min();
        if (d.vol_roll_max() > d.vol_roll_min())
            vol_word += static_cast<int>(
                v % static_cast<std::uint32_t>(d.vol_roll_max() - d.vol_roll_min()));
        int pan_cb = 0;
        if (d.pan_roll_max() > d.pan_roll_min())
            pan_cb = d.pan_roll_min() +
                     static_cast<int>(v % static_cast<std::uint32_t>(d.pan_roll_max() -
                                                                      d.pan_roll_min()));
        const float gain = curve_.vol_gain(vol_word);
        float l, r;
        pan_gains(pan_cb, l, r);
        n.left = gain * l;
        n.right = gain * r;
        n.vol = vol_word;
        n.def = clip;
        n.prio = static_cast<std::uint8_t>(d.flag());   // L688: node +8 = def +44
        n.flags = static_cast<std::uint8_t>(
            SoundNode::kPending | (board_.def_loops(clip) ? SoundNode::kLoop : 0));
        n.what = "ambient bed";
        if (snd_debug_enabled())
            std::printf("[snd] ambient bed %zu clip %d vol %d pan %d cb gain %.3f/%.3f next %.1fs\n",
                        i, clip, vol_word, pan_cb, n.left, n.right, b.next_fire_s - bed_clock_s_);
    }
}

}  // namespace goc::game
