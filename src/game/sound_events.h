// Authentic sound events - the game-layer port of the original's positional
// sound-EVENT engine (SoundMgr, dword_7C0040) and speech/bark picker, built
// from the deep-RE corpus. Two halves live here:
//   1. The RE'd DATA: Speech_BarkNameTable 0x6AC060 (bark id 2..75 -> wav
//      name), PlayOrderRefusedSpeech 0x5BBEE0 (reason -> NotEnough* name),
//      the per-order sub_401F32 bark call table, Sound_PlayCombatOneShot
//      0x6ABCA0 def indices, SoundMgr_UpdateEntitySound 0x6A89D0 entity-class
//      -> Sound.dat sample rows, the Data\Log.dat 5000-entry s16 centibel
//      curve and the exact pan (0x6AABD0) + linear min/max-distance
//      attenuation (0x6A99B0) math.
//   2. SoundEventService: observes the World's public state each frame and
//      emits playback commands (the app maps them onto the platform device):
//      camera-gated speech queue (0x6ABEA0/0x6AC400: <= 3 slots, one bark at
//      a time, only within 535 px and at game speed <= 1), order-transition
//      barks, the executors' refusal/fail branches (0x5BBEE0
//      reasoned refusal voices + the NotPaying/NoBribe/... fail barks off
//      the OrderSystem feedback surfaces), kill gunshot/scream/death-voice,
//      arrest Freeze/GotMe, racket-flip exchanges, sustained combat gunfire,
//      and looping engine/footstep voices with doppler - culled off-camera
//      like SoundMgr_CullOffscreenEvents.
#pragma once

#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "assets/sound_dat.h"
#include "game/sound_board.h"
#include "core/orders/orders.h"
#include "core/sim/world.h"

namespace goc::game {

// ---- bark vocabulary (0x6AC060) ---------------------------------------------
inline constexpr int kBarkFirst = 2;
inline constexpr int kBarkLast = 75;
// wav base name for a bark id; nullptr outside 2..75 (ids 0/1 unused).
const char* bark_name(int id);
// "Samples/Male/<name>.wav" | "Samples/Female/<name>.wav"; "" if id invalid.
std::string bark_rel_path(int id, bool female);

// ---- order-refused speech (0x5BBEE0) ----------------------------------------
// reason is the original's negative order-cost code (-12..-1); -9/-4 and
// anything else return nullptr (the exe's switch skips them too).
const char* refusal_name(int reason);
std::string refusal_rel_path(int reason, bool female);

// Gendered death voice (OnPersonDied 0x680810 family). GU2: the exe requests Women*.wav; the install ships
// Woman*.wav, so the female voice is silent, as in the original (the user's ruling of 2026-12-03).
std::string death_rel_path(bool female);

// Assault-resolution voices (OnAssaultResolved 0x682980,)
// : the VICTIM's line at the end of an assault mission -
// Man/WomanKillAssault when the target died (retail kill mask
// desc[0x24] & 0x38000000), Man/WomanAssault when they survived; gender =
// the victim's identity bit (desc[0x28] & 1). The exe's Women* names (GU2): silent female lines on the
// stock install, as in the original.
std::string assault_rel_path(bool female, bool killed);

// ---- person gender ----------------------------------------------------
// The original keys every voice on the person's identity bit0 (bark
// gender = `entity flags & 1`, death voice = `person+0x28 & 1`). The recode
// models it as the ADDITIVE `Entity::gender` field (0 unauthored / 1 male /
// 2 female): an authored value wins; unauthored persons derive a
// DETERMINISTIC stand-in - police (tags 17-20) and gang units stay male (the
// rip ships the police lines male-only: Female\ lacks Freeze/Raid2; the stock
// gang walks are male), civilians split ~50/50 on a stable identity hash
// (id ^ appearance GROUP - packs 4 variants per
// group). The human leader is overridden via DEFAULT_GENDER through
// SoundEventService::set_human_leader_female.
bool person_female(const core::Entity& e);

// ---- order kind -> bark picks (the 0x401F32 call-site table) ----------------
// The original varies each phrase with `abs(rand()) % count + base`.
struct BarkPick {
    std::uint8_t base = 0;    // first bark id (0 = no bark)
    std::uint8_t count = 0;   // number of alternates
    bool valid() const { return base != 0 && count != 0; }
    int pick(std::uint32_t r) const { return base + static_cast<int>(r % count); }
};

struct OrderBarks {
    std::uint8_t kind;    // core::OrderKind numeric value (original enum ids)
    BarkPick issue;       // spoken when the order is taken
    BarkPick complete;    // spoken at the destination/exchange
    // ([success-path] rows closed): the executor's
    // REFUSED/FAILED branch — NotPaying 56..59 / NoBribe 65 / NoRecruit
    // 67..68 / NoKidnap 69 / HuhNoWay 70..73 / PubFail 39 per the 0x401F32
    // call sites, driven by the OrderSystem's failure feedback. {0,0} =
    // the corpus pins no fail bark for the kind (fails stay telegram-only).
    BarkPick fail;
};
// Table row for an order kind, or nullptr for silent kinds (Stand, desk
// orders 0x24+). Rows are data from the RE'd executor call sites; the
// remaining unobservable branches are flagged in the .cpp comments.
const OrderBarks* order_barks(std::uint8_t kind);

// The "Uh-Huh!" / "Ah-Ah!" ack is the street dispatch's (0x6DA6D0:
// 8 with p 1/4, else 49..51), pushed by SimCommands::street_ack; there is no
// per-order-kind issue ack, and bark 9 is only the Kill refusal (0x6DA370 L203).

// ---- combat one-shots -> Sound.dat def indices (0x6ABCA0 et al.) ------------
inline constexpr int kDefScreamMale = 48;      // category 1 (male)
inline constexpr int kDefScreamFemale = 64;    // category 1 (female)
inline constexpr int kDefBodyFallA = 67;       // category 2
inline constexpr int kDefBodyFallB = 68;
inline constexpr int kDefGunshotBase = 51;     // category 4: 0x6ABCA0's die-in-place pick 51..56
inline constexpr int kDefGunshotCount = 6;
// (0x6A89D0): Sound.dat 51..55 / 57..58 are the victim's dying cry, played
// from his own event node while he is in life state 1 (the recode's `falling`): male
// rand() % 5 + 51 (never 56), female (rand() & 1) + 57.
inline constexpr int kDefDyingCryMale = 51;
inline constexpr int kDefDyingCryFemale = 57;
// Category 5 pair 57/58 (0x6ABCA0), the female die-in-place pick; the same defs are the
// 0x6A89D0 female dying cry (kDefDyingCryFemale).
inline constexpr int kDefTommyBase = 57;
inline constexpr int kDefTommyCount = 2;
inline constexpr int kDefRicochet = 45;        // category 6
// The 0x6ABCA0 category pick (-1 = none); 0x4E0220's bark base.
int combat_one_shot_def(int category, core::IRng& rng);
// 0x6A89D0's gang melee rows: 4 / 5 bat, club ->
// 49 + (rand&1 == 0); 11 knife -> 65 + (rand&1 == 0); 0 fists -> rand&1 ? 48
// : 64; other sets none. The throw row is 48 for any set.
int melee_row_def(int anim_set, core::IRng& rng);
// d.6: 0x6A89D0's classes 0x1C..0x1F rows for one pending +0xC5 event,
// by the person's action (+0x11) and set (+0x58), the draw taken at the request as retail
// does: 7 / 8 / 9 by set 1 -> 62, 2 -> 44, 3 -> (rand&1) == 0 ? 60 : 42 (`burst` set),
// 4 / 5 -> ((rand&1) == 0) + 49 only while the slot is idle (ev+10 bit 0), 9 -> 45, 10 -> 41;
// 11 -> 48; 12 -> ((rand&1) == 0) + 67; 14 -> 45; 15 / 16 by set 0 -> (rand&1) == 0 ? 64 : 48,
// 11 -> ((rand&1) == 0) + 65. -1 = no request (the count stays).
int person_event_row(int action, int anim_set, bool slot_playing, core::IRng& rng, bool& burst);
// Class 9 is the TRAIN (the census's "person B"): this+372 =
// RailSystem::TrainState. 0 dwell silent, 1 -> 17, 2 / 3 -> 6, 4 -> 18.
int train_state_sample(int state);
inline constexpr int kBarkNoPleaseBase = 45;   // NoPlease1..3 (rand%3+45)
// The tommy gun's loop pair and their burst tails.
inline constexpr int kDefTommyLoopA = 42;      // tail 43
inline constexpr int kDefTommyLoopB = 60;      // tail 61
// d.6: a Snap::evq entry that is a bare +0xC5 count (the row is picked at the ask).
inline constexpr int kEvRowToken = -1;
inline constexpr int kDefTommyTailA = 43;
inline constexpr int kDefTommyTailB = 61;
int weapon_layer_def(int raw_tag, int weapon, std::uint32_t r);
int tommy_tail_def(int loop_def);
inline constexpr int kDefGunshotAltA = 39;     // Sound_PlayGunshotAt 0x6ABB70
inline constexpr int kDefGunshotAltB = 40;
// Both "explosion" defs are the cell violence
// event's (Cell_OnViolenceEvent 0x524820): bomb (fireKind 1) and molotov
// (2) blasts play def 46 via Sound_PlaySample46At 0x6ABC40(96x, 96y,
// 10000) — the extra arg read as the RADIUS override, the doc's reading
// (the def's own max is 1070; the 10000 px reach matches the long-range
// family 39/40/74) — and the torch/incendiary (fireKind 3) plays def 74
// via Sound_PlaySample74At 0x6ABBE0 at the §2.2 step-2 parameter pick.
inline constexpr int kDefExplosion = 74;       // Sound_PlaySample74At 0x6ABBE0
inline constexpr int kDefSample46 = 46;        // Sound_PlaySample46At 0x6ABC40
// 0x6ABC40's a4 at 0x524820 is the command's DURATION in ms (0x6AB6B0 a6: +36 = GetTickCount() + a6;
// the blast def 46 loops for that long), not a radius: the audible range stays the def's own.
inline constexpr int kBlastDurationMs = 10000;

// ---- entity class -> Sound.dat sample rows (0x6A89D0) -----------------------
// The continuous entity-sound state machine (engines, sirens, footsteps,
// per-weapon fire) kept as data: the service consumes the observable subset
// and tests bounds-check every referenced def index against Sound.dat.
struct EntitySoundRow {
    std::uint8_t entity_class;   // entity +0x0A class byte
    std::int16_t sample;         // Sound.dat 36-byte def index
    const char* condition;       // decompiled sub-state (documentation)
};
extern const EntitySoundRow kEntitySoundTable[];
extern const std::size_t kEntitySoundTableSize;

// Observable-state rows the service drives directly (the previously
// dormant class-0xC/0xD rows are wired to the observable sim states - see
// the loop/one-shot sections in the .cpp).
inline constexpr int kSampleTramBell = 1;        // class 8, the second voice
inline constexpr int kSampleVehicleDrive = 2;    // class 0xD (car), owner+79 != 0
inline constexpr int kSampleVehicleIdle = 3;     // class 0xC (van), owner+79 held (4 / 6)
inline constexpr int kSampleEngineStart = 5;     // class 0xC (van), owner+79 == 1 (moving)
inline constexpr int kSampleSiren = 14;          // class 0xD, siren condition
inline constexpr int kSampleHorn = 21;           // class 0xD, +88 == 6/7
inline constexpr int kSampleSirenPrecinct = 69;  // class 0xD, precinct scan

// ---- the construction sounds (lane gaps1to1 r2) ------
// ConstructionSounds_Load 0x702270 (070/00702270.txt) loads the five
// Sound\*.raw beds - Bulldozer, Saw, Hammering, Excavator, Jackhammer, in
// that order - as static DSBuffers (loader 0x733460: headerless mono s16
// 22050), then TWO DuplicateSoundBuffer copies of each (0x403251), 15 handles:
// slots 0..4 the raws, slot 5 + 2r and 6 + 2r raw r's copies. Their player is
// the object's own multimedia timer: 0x7023F0 (thunk 0x4054CA, started at the
// session bring-up 0x72BA90 and after every load 0x703BC0 / 0x7045F0 / 0x7047D0;
// stopped only by 0x702520 before a reload) sets timeSetEvent(1000 ms,
// periodic) -> 0x702460 -> 0x702470: for each of the 15 handles in order,
// rand() & 7 >= 3 and the buffer not playing (0x733BB0: status & 5 == 0) ->
// volume -(rand() & 0x1FFF), pan (rand() & 0x3FFF) - 0x2000 (0x733A10 flags
// 0x16: pan vt+0x40, volume vt+0x3C, @0x7024B3 / @0x7024C3), then Play once
// (0x733910, not looped). No position, no site, no game state: the city's
// background noise, on its own clock, outside the SoundMgr board. Synthetic
// sample ids outside the Sound.dat def range route the app's buffer resolver
// at the raw files.
inline constexpr int kSampleConstructionBase = 0x100;
inline constexpr int kConstructionRawCount = 5;
inline constexpr bool is_construction_sample(int s) {
    return s >= kSampleConstructionBase &&
           s < kSampleConstructionBase + kConstructionRawCount;
}
// "Sound/<name>.raw" for slot i (the 0x702270 load order); "" outside 0..4.
std::string construction_raw_rel(int i);

// ---- Log.dat pan/attenuation curve (0x6AABD0 / dynamic answer A3) -----------
struct LogCurve {
    std::vector<std::int16_t> v;   // 5000 centibel entries, -10000..0
    bool valid() const { return v.size() == 5000; }
};
std::optional<LogCurve> load_log_curve(const std::string& path);
std::optional<LogCurve> parse_log_curve(const std::vector<std::uint8_t>& bytes);
// The shipped file's exact shape: clamp(trunc(3600*log10(i/5000)), -10000, 0).
LogCurve synth_log_curve();

// pan(rel) = sign(rel) * curve[4999 - min(20*|rel|, 4999)]  (centibels; rel is
// the emitter's screen-relative x offset in px, original 640-wide view space).
int pan_centibels(const LogCurve& c, int rel_pan);

// Linear min/max-distance ramp (0x6A99B0, exact integer math):
//   dist >  max_dist -> -1 (cull, don't play)
//   dist <= min_dist -> base_vol
//   else               base_vol - (base_vol * (((dist-min)<<8)/(max-min)) >> 8)
int attenuate_volume(int base_vol, int dist, int min_dist, int max_dist);

// DirectSound centibels (-10000..0) -> linear gain 0..1.
inline float centibels_to_gain(int cb) {
    if (cb <= -10000) return 0.0f;
    if (cb >= 0) return 1.0f;
    return std::pow(10.0f, static_cast<float>(cb) / 2000.0f);
}

// Split a DirectSound pan into per-channel linear multipliers (positive pan
// attenuates the LEFT channel by that many centibels, negative the RIGHT).
void pan_gains(int pan_cb, float& left, float& right);

// Default def-table distances (Sound.dat 36-byte records, shared constants)
// and the speech audibility gate from SoundMgr_UpdateSpeech 0x6AC400.
inline constexpr int kDefaultMaxDist = 1070;
inline constexpr int kDefaultMinDist = 535;
inline constexpr int kSpeechMaxDist = 535;

// Convenience wrapper binding the curve to the pan/volume conversions.
class PanCurve {
public:
    static PanCurve from_file_or_synthetic(const std::string& path);
    static PanCurve synthetic();

    std::int16_t at(int i) const;         // clamped index 0..4999
    int pan_cb(int rel) const { return pan_centibels(c_, rel); }
    // Linear volume units (0..4999, the def base-volume scale) -> gain 0..1
    // through the log curve (Log.dat IS the game's linear->centibel map;
    // full scale 4999 = 0 cb = gain 1).
    float vol_gain(int vol) const;
    const LogCurve& curve() const { return c_; }

private:
    LogCurve c_;
};

// ---- the cell-sound driver (0x6A8070 count, 0x6A9BD0 picks) ---------------------------
// How many event nodes a cell hosts (0 or 1): 0x6A8070's switch on the cell type byte.
int cell_sound_nodes(const core::CityGrid& grid, const core::Cell& cell);
// The def the cell asks for this update (0x6A9BD0), or -1 for none. `roll` = the shared 100 ms
// roll (SoundMgr+10200); `playing` = the cell's node plays (the type-0 pick is made only when
// it does not, with a CRT rand() draw from `rng`, before any gate).
int cell_sound_def(const core::CityGrid& grid, const core::Cell& cell, std::uint32_t roll,
                   core::IRng& rng, bool playing);

// ---- the service -------------------------------------------------------------
// One playback command. `left`/`right` are final per-channel linear gains
// (attenuation x pan already applied).
struct AudioEvent {
    enum class Type : std::uint8_t {
        Clip,    // Sound.dat clip index in `sample`
        Bark,    // Samples\{Male,Female}\<bark_name(bark_id)>.wav
        // The management book's voice (+0x33EC): a loose wav at `rel_path`
        // (Samples\Man|Women Die / Assault / KillAssault), streamed FLAT (0x7301E0 flags 0),
        // dropped while the book's voice handle is busy. Never positional.
        BookVoice,
        // 0x4017AD StopVoice for the keyed one-shot `voice_key`.
        StopVoice,
        // Order-refused speech (PlayOrderRefusedSpeech 0x5BBEE0): `reason`
        // carries the -12..-1 code; streamed FLAT (retail plays it through
        // the object voice handle - no queue, no camera gate, no speed
        // gate; the app's play_refusal hold models the +0x33EC idle gate).
        Refusal,
    };
    Type type = Type::Clip;
    int sample = -1;
    int bark_id = 0;
    int reason = 0;              // Refusal: the 0x5BBEE0 reason code
    bool female = false;
    std::string rel_path;
    float left = 1.0f;
    float right = 1.0f;
    // Non-zero = a stoppable slot-0 one-shot, ((owner + 1) << 2) | slot (ev+9).
    std::uint32_t voice_key = 0;
    int inst = -1;               // The def instance (DirectSound buffer) it plays on
    bool combat = false;         // a combat one-shot (label only:
                                 // retail music never follows combat)
    const char* what = "";       // debug-log label (GOC_SND_DEBUG)
    int ex = 0, ey = 0;          // emitter iso world px (debug)
};

// Camera/listener state for one frame (iso world px focus = Camera::x/y).
struct SoundListener {
    float x = 0.0f, y = 0.0f;
    int view_w = 640, view_h = 480;
    float zoom = 1.0f;
    int speed_mult = 1;          // Scheduler tick scale (speech gate <= 1)
    // (0x709380): the street frame under the player's pause calls the
    // stop-all 0x6ABA70 and no master update (StopAll); under the week-complete latch
    // (+0x16E8) it calls neither (Hold).
    bool paused = false;
    bool hold = false;
    // (lane uirest): the Rooftop 0x754E30 / City Plan 0x4EC770 frame feeds the
    // listener to 0x6A6D60 (thunk 0x408AAD) in place of the street's 0x6A5E40; x / y are then the
    // map window's listener point (0x754E30 0x4EC770) as a view focus.
    // 0x6A6D60 lists the window through 0x6A7B50 with a7 = 1 only (cells; pseudocode L185 / L321
    // L456 / L492), never the owner pass (a7 & 2), so no person / vehicle node; and both the
    // pause (+0x14E4) and the week latch (+0x16E8) run the stop-all 0x40474B -> 0x6ABA70.
    bool map_view = false;
};

// A looping positional voice the service wants alive this frame (engine /
// siren - the SoundMgr event-list equivalent). Keyed by entity index.
struct LoopWant {
    std::uint32_t entity = 0;    // owner index; 0x80000000 | cell for a cell / site node
    std::uint8_t slot = 0;       // ev+9
    int inst = -1;               // The def instance it plays on
    int sample = -1;
    float left = 1.0f, right = 1.0f;
    float freq_ratio = 1.0f;     // doppler (0x6AABD0 step 2)
};

class SoundEventService {
public:
    static constexpr int kSpeechSlots = 3;   // SoundMgr +0x2810 queue depth
    // The 0x702270 object's 15 handles (5 raws + 2 copies each), outside
    // the event board's 5 voices (Sound.dat header +36).
    static constexpr int kConstructionHandles = 15;
    // The app's answer to 0x733BB0 for one handle: is (sample, instance) still playing.
    void set_instance_probe(std::function<bool(int sample, int inst)> f) {
        instance_playing_ = std::move(f);
    }

    void set_pan_curve(PanCurve c) { curve_ = std::move(c); }
    const PanCurve& pan_curve() const { return curve_; }
    // Sound.dat defs for per-clip volume/distance/doppler (nullable).
    void set_sound_dat(const assets::SoundDat* dat) {
        dat_ = dat;
        board_.set_dat(dat);
    }
    // R6/ DEFAULT_GENDER identity bit for the human gang's designated
    // boss - overrides person_female() for that one entity.
    void set_human_leader_female(bool f) { leader_female_ = f; }

    // Observe the world, advance the speech queue, refresh loop wants, and
    // return the one-shots to play this frame. `world` is only read; the
    // reference is non-const because World::orders() has no const accessor.
    std::vector<AudioEvent> update(core::World& world, const SoundListener& lis,
                                   double dt);

    // The app reports the started bark's real length (no pad: 0x730F80 tells
    // the pump the stream is done) so the speech stream stays busy for exactly
    // that long (SoundMgr +0x2804 handle equivalent).
    void on_bark_started(double seconds) { stream_left_ = seconds; }

    // The management book's voice (+0x33EC; 0x680810 / 0x67C7B0 / 0x67CED0 / 0x682290 /
    // 0x682BB0 / 0x682980). The player's book commands queue the loose wav here; update()
    // hands it on as a BookVoice event under every gate (the stream device is not SoundMgr).
    // The director drops it while the book's voice handle is busy (retail: not queued).
    void play_book_voice(std::string rel) { book_voices_.push_back(std::move(rel)); }
    // The person's +0x28 bit 0 (stand-in + the human leader override) for those callers.
    bool voice_female(const core::Entity& e, std::size_t idx) const {
        return female_of(e, idx);
    }

    // SoundMgr stop-all 0x6ABA70 - the event lists, the
    // playing events and the +0x2784 list go. It never touches the
    // speech slots / stream handle (+0x2804..+0x281E, no such operand in the
    // disassembly), so a streaming bark and its pending slots survive it (the
    // weekly rollover, every paused street frame). reset() still clears them.
    // The observation snapshots stay (the next update only re-arms what is
    // still happening).
    // The node rebuild re-creates every event node with clear flags, so a
    // dying cry latch, a busy slot and a bed's playing hum are gone (0x6ABA70).
    void stop_all() {
        loops_.clear();
        board_.clear();
        for (Snap& s : snaps_) {
            s.cry_latch = false;
            s.evq.clear();
            s.horn_req = false;
        }
    }
    // A session build (the shell's one session reset). The new
    // world shares nothing with the per-entity snapshots, which are keyed by
    // store index: drop them, the racket mirror and the pending C1 marks
    // along with everything stop_all drops, and prime again on the next
    // update. (The old scene-swap test was a changed cell count; every
    // generated city is 40x32, so a new session was diffed against the old
    // one and each index alive there and dead here "died" on frame one.)
    void reset() {
        stop_all();
        snaps_.clear();
        prev_racket_.clear();
        book_voices_.clear();
        prev_loops_.clear();
        primed_ = false;
        clock_s_ = 0.0;
        cell_sites_.clear();
        cell_grid_ = nullptr;
        cell_block_c_ = cell_block_r_ = -1000000;
    }
    // Pending speech slots (SoundMgr +0x2810 / +0x2814 / +0x2818 named).
    std::size_t queued_speech() const {
        return static_cast<std::size_t>(slots_.used[0]) + slots_.used[1] + slots_.used[2];
    }
    // The speech stream (+0x2804 != -1) is busy: every new call is dropped.
    bool speech_streaming() const { return stream_busy_; }

    const std::vector<LoopWant>& loops() const { return loops_; }

    // Entity / cell anchor -> iso world px (the renderer's person-anchor
    // formula; the audio's world space matches the camera focus convention).
    static void entity_iso_pos(const core::Entity& e, int& x, int& y);
    // The camera block (the fine cell under the camera focus; the inverse of cell_iso_pos).
    static void camera_block(const SoundListener& lis, int& col, int& row);
    // The 20 x 20 owner window around the camera block (Sound.dat header +0 / +4; 0x6A5E10).
    bool in_window(int fine_col, int fine_row, const SoundListener& lis) const;
    static void cell_iso_pos(int fine_col, int fine_row, int& x, int& y);

private:
    struct Snap {
        bool valid = false;
        bool alive = true;
        bool arrested = false;
        bool has_order = false;
        std::uint8_t order_kind = 0;
        // The order's bit2 (kOrderAreaSmall) — the bomb success/
        // fail barks split on it (0x4D2950: bit2 SET = walk-in plant =
        // PrivBomb/PrivFail, bit2 CLEAR = stand-off throw =
        // PubBomb/PubFail).
        bool order_area_small = false;
        std::uint32_t order_target1 = 0;  // exchange counterpart (index + 1)
        bool arrival_played = false;
        std::uint16_t col = 0, row = 0;
        std::int8_t sx = 0, sy = 0;
        double moved_t = 1e9;        // seconds since the entity last moved
        int prev_dist = -1;          // doppler memory (0x6AABD0)
        double horn_cd = 0.0;        // blocked-vehicle horn cadence
        bool was_moving = false;     // engine start edge detect
        // The node's ev+10 bit 0x10 latch (one dying cry per fall).
        bool cry_latch = false;
        // The cry's def (drawn by the row, requested on the person's one slot) and the
        // blocked-car horn wanting its slot-2 request.
        int cry_def = -1;
        bool horn_req = false;
        // s3: the person slot's pending sound-event count (+116 / +123 / +197), as the
        // defs the anim event cues asked for: +1 per cue, -1 only when the slot's request
        // succeeds, zeroed when the person's action byte changes (SetPhase 0x6F63F0).
        std::vector<int> evq;
        std::uint8_t evq_action = 0;
    };
    // SoundMgr +0x2810..+0x281E: three sample slots with their gender bytes
    // and the one position (x / y +0x2808 / +0x280C) the first call stored.
    struct SpeechSlots {
        int id[3] = {0, 0, 0};
        bool female[3] = {false, false, false};
        bool used[3] = {false, false, false};
        int x = 0, y = 0;
        const char* what = "";
    };

    // One city-global ambient bed (the AmbientDef consumer). Retail
    // model, adjudicated from the corpus (see the .cpp note): each 60-byte
    // def owns a persistent emitter whose clip re-fires as a plain one-shot
    // every refire_base + rand()%refire_rand ms at a freshly rolled volume
    // and stereo pan - no zone keying, no camera coupling, no day cycle,
    // no crossfade (both stock beds run whenever the city runs). State is
    // presentation-only: wall-clock dt, a dedicated RNG, zero sim reads.
    struct AmbientBed {
        double next_fire_s = 0.0;   // bed-clock deadline (0 = fire at boot)
        // The hum still plays until this bed-clock time (ev+10 bit 0, 0x6A89D0 L665).
    };
    void update_ambient_beds(std::vector<AudioEvent>& out,
                             const SoundListener& lis, double dt);

    // 0x6ABEA0 accept: one call = up to two samples (id3 is 0 at every one of
    // the 35 sites). Dropped while a bark streams, at fast speed, or when id1
    // is unnamed; each slot fills only if empty.
    void queue_bark(int id, bool female, int x, int y, const char* what,
                    int id2 = 0, bool female2 = false);

    // Length in seconds of a Sound.dat clip (0 without the file).
    double clip_len_s(int def) const;
    void clip_def(int sample, int& base_vol, int& min_d, int& max_d,
                  int& doppler) const;
    // 0x6AB330 for the owner node `n`: 0x6A99B0's distance / volume / pan / doppler written
    // into the node, then the board's request. True when the node was set pending.
    bool ask(SoundNode& n, int def, const SoundListener& lis, bool combat = false,
             const char* what = "");
    // 0x6AB6B0: a one-shot command object (priority 7 for the combat cues, else the def's own),
    // pending until a voice is free; culled commands die at once.
    bool emit_command(int def, int x, int y, const SoundListener& lis, bool combat,
                      const char* what, int duration_ms = 0);
    // The person slot's event rows (dying cry, weapon cues, the tommy burst latch).
    void person_slot_rows(std::size_t i, const core::Entity& e, SoundNode& n,
                          const SoundListener& lis);
    // Sound.dat byte +14, which 0x6AB330 turns into the voice's loop flag
    // (ev+10 |= 8). Without the file the old loops stand.
    bool clip_loops(int def) const;
    // person_female() + the human-leader DEFAULT_GENDER override (by index).
    bool female_of(const core::Entity& e, std::size_t idx) const {
        if (leader_female_ && human_boss_index1_ == idx + 1) return true;
        return person_female(e);
    }
    std::uint32_t rnd() { return rng_.next_u32(); }

    PanCurve curve_ = PanCurve::synthetic();
    const assets::SoundDat* dat_ = nullptr;
    std::vector<Snap> snaps_;
    std::vector<std::int8_t> prev_racket_;
    SpeechSlots slots_;
    bool stream_busy_ = false;   // +0x2804 handle != -1
    double stream_left_ = 0.0;   // seconds until 0x730F80 reports done
    std::vector<std::string> book_voices_;   // Queued book voices
    std::vector<LoopWant> loops_;
    // (0x6A89D0): the tommy burst latch (ev+10 bit 0x20) lives on
    // the person's slot node (SoundNode::kBurst); its looping voice 42 / 60 is the node's own.
    // Retail's event-node list, 5-voice cap and per-def instances.
    SoundBoard board_;
    // The cells of the 20 x 20 window that host a node (0x6A7B50's a7 & 1 pass), rebuilt
    // when the camera block moves (the cell nodes survive the per-update owner rebuilds).
    struct CellSite {
        std::uint16_t col = 0, row = 0;
        std::uint32_t key = 0;
        int x = 0, y = 0;
    };
    std::vector<CellSite> cell_sites_;
    int cell_block_c_ = -1000000, cell_block_r_ = -1000000;
    const core::CityGrid* cell_grid_ = nullptr;
    std::size_t cell_grid_cells_ = 0;
    double clock_s_ = 0.0;            // presentation clock for the one-shots' voice ends
    std::uint32_t command_serial_ = 0;
    std::uint32_t second_roll_ = 1;   // SoundMgr+10200: the shared 100 ms roll (0x6A5E40)
    double second_roll_s_ = 0.0;
    std::vector<LoopWant> prev_loops_;   // GOC_SND_DEBUG membership diffing
    bool primed_ = false;
    bool speech_ok_ = true;
    bool leader_female_ = false;            // DEFAULT_GENDER
    std::uint32_t human_boss_index1_ = 0;   // refreshed per update
    core::Msvc1998Rng rng_{0x51D5EEDu};
    core::Msvc1998Rng second_rng_{0x2B7E151u};
    core::Msvc1998Rng cell_rng_{0x6A9BD0u};   // the type-0 cell pick's rand() & 7 (presentation)
    // Ambient-bed state. Own RNG (the retail rand() clone, matching
    // the roll idiom bit-for-bit): the bed rolls must not perturb the
    // established bark/pick sequences fed by rng_.
    std::vector<AmbientBed> beds_;
    double bed_clock_s_ = 0.0;   // advances only while unpaused (.cpp note)
    core::Msvc1998Rng bed_rng_{0xA3B1E57u};
    // The 1000 ms timer's clock (wall-clock, every frame, paused or not)
    // and its rand() (own clone: presentation only, keeps the other rows' sequences).
    void construction_timer(std::vector<AudioEvent>& out, double dt);
    double build_clock_s_ = 0.0;
    double build_next_s_ = 1.0;
    core::Msvc1998Rng build_rng_{0x7024700u};
    std::function<bool(int, int)> instance_playing_;
};

}  // namespace goc::game
