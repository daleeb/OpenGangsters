// The messages of a multiplayer session, over a NetSession. The host decides everything that
// is shared; a guest asks and is told. Has the whole exchange.
//
// Everything that arrives is untrusted. A message that does not decode exactly, or that the sender may
// not send, ends that connection (EndReason::bad_data). A well-formed request that is merely not
// allowed now is answered with Refusal and changes nothing.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/mp/compat.h"
#include "game/mp/match_save.h"
#include "game/mp/match_setup.h"
#include "game/mp/wire.h"

namespace goc::game::mp {

// The first byte of every message. The values travel between PCs: never reuse one.
enum class Msg : std::uint8_t {
    // guest -> host
    hello = 1,       // Hello, once, first
    seat_request,    // SeatRequest: his colour, name, readiness in the lobby
    loaded,          // Loaded: his copy of the city stands ready
    command,         // Command: one order
    progress,        // Progress: how far his copy has run
    week_ready,      // WeekReady: finished planning (or not after all)
    clock_wish,      // ClockWish: the speed he agrees to, and whether he wants a pause
    surrender,       // Surrender: he gives up; the host puts it in the stream
    chat_say,        // ChatSay: a line for everybody or for one player
    // host -> guest
    refused = 64,    // Refused: no seat; the connection closes behind it
    lobby,           // Lobby: the whole lobby, after every change
    start,           // MatchSetup: build this city
    start_failed,    // StartFailed: back to the lobby
    go,              // Go: every copy matched, play
    turn,            // Turn: the next stretch of the shared stream
    refusal,         // Refusal: a request that was not accepted into the stream
    week_status,     // WeekStatus: who has finished planning
    stopped,         // Stopped: the match cannot go on
    clock_wishes,    // ClockWishes: everybody's
    planning_clock,  // PlanningClock: how long this planning window still lasts
    chat,            // ChatLine: only to the players who may read it
    welcome,         // Welcome: first of all, before his Hello
    seat_key,        // SeatKey: his own, and how to tell the others'
    restore,         // Restore: this city follows in parts; go on from it
    restore_part,    // RestorePart
    missing,         // Missing: who the match waits for
};

// away: kept for a player of a saved match who is not here yet.
enum class SeatKind : std::uint8_t { open, human, ai, away };

// What a guest needs to know before he says who he is.
struct Welcome {
    std::uint16_t protocol = kProtocol;
    std::uint64_t room = 0;          // of this hosting
    bool locked = false;             // it asks for a password
    net::Key16 salt{};
    net::Key32 nonce{};              // of this connection alone
    std::uint64_t match_id = 0;      // the match that is running or being opened again; 0 = a new game
};

struct Hello {
    Compat compat;
    std::string name;
    Identity who;
    std::int32_t colour = 0;     // the one he would like
    net::Key32 password{};       // net::password_proof; zeros = none
    std::uint64_t match_id = 0;  // he has a seat in this match, and the key to it
    net::Key16 key{};
};

struct Refused {
    enum class Why : std::uint8_t { other, password };   // password: he may ask for it and try again
    std::string why;
    Why kind = Why::other;
};

struct LobbySeat {
    SeatKind kind = SeatKind::open;
    std::string name;
    Identity who;
    std::int32_t colour = 0;
    bool ready = false;
    bool host = false;
};

struct Lobby {
    std::uint32_t revision = 0;      // moves with every change
    std::uint32_t rules_revision = 0;   // moves with the settings: readiness is given for one of these
    std::uint8_t your_seat = 0;
    MatchRules rules;
    std::vector<LobbySeat> seats;    // by gang
    std::uint32_t saved_week = 0;    // a saved match goes on from this week, the first is 1; 0 = a new one
};

struct SeatRequest {
    std::uint32_t rules_revision = 0;
    std::int32_t colour = -1;    // -1 = no change
    bool ready = false;
};

struct Loaded {
    std::uint64_t match_id = 0;
    std::string error;                    // empty = built
    std::uint64_t hash = 0;               // replay_state_hash of the starting city
    std::vector<std::uint64_t> sections;  // and of each part, to name the first that differs
};

struct SeatKey {
    std::uint64_t match_id = 0;
    net::Key16 key{};
    SeatProofs proofs{};
};
struct Restore {
    enum class Why : std::uint8_t { saved, came_back, differed };
    Why why = Why::saved;
    MatchSetup setup;
    Checkpoint at;
    std::uint32_t size = 0;      // of the city file
    std::uint32_t packed = 0;    // squeezed, in all parts together
};
struct RestorePart {
    std::uint32_t at = 0;        // where in the squeezed file it belongs: no gaps, no repeats
    std::vector<std::uint8_t> bytes;
};
struct Missing {
    std::uint8_t lost = 0;       // bit per gang: no connection
    std::uint8_t copying = 0;    // he is being given the host's city
    std::uint32_t left_ms = 0;   // until the host may go on without the lost ones
};

struct StartFailed { std::string why; };
struct Go { std::uint64_t match_id = 0; };

// One entry of the shared stream. Every PC applies the entries in order, each before the first tick
// that would start at `tick` or later, or at once while the city stands still (planning, a pause).
struct Entry {
    enum class Kind : std::uint8_t { command, begin_week, speed, pause, surrender };
    Kind kind = Kind::command;
    std::uint32_t seq = 0;      // 1, 2, 3 ... without a gap
    std::uint64_t tick = 0;
    std::uint8_t seat = 0;      // command, surrender: whose
    std::uint32_t ticket = 0;   // command: the issuer's own number for it
    std::uint32_t week = 0;     // command: the week and phase the issuer saw
    bool planning = false;
    std::int32_t value = 0;     // speed level; pause 1 / 0
    std::vector<std::uint8_t> body;   // command: encode_command
};

struct Command {
    std::uint32_t ticket = 0;   // 1, 2, 3 ... per player without a gap: a repeat is dropped
    std::uint32_t week = 0;
    bool planning = false;
    std::vector<std::uint8_t> body;
};

struct Turn {
    std::uint64_t limit = 0;    // no tick may start at or after this one yet
    std::vector<Entry> entries;
};

struct Refusal {
    enum class Why : std::uint8_t { not_a_player_order, too_fast, already_ready, not_the_host };
    std::uint32_t ticket = 0;
    Why why = Why::not_a_player_order;
};

struct Progress {
    std::uint64_t tick = 0;
    std::uint32_t seq = 0;      // the last entry applied
    std::uint32_t check = 0;    // which weekly check `hash` belongs to (0 = none in this message)
    std::uint64_t hash = 0;
};

struct WeekReady {
    std::uint32_t week = 0;
    bool ready = false;
};
struct WeekStatus {
    std::uint32_t week = 0;
    std::uint8_t ready = 0;     // bit per gang
    std::uint8_t playing = 0;   // the players still in the match
};
struct Stopped { std::string why; };

struct ClockWish {
    std::uint8_t speed = 0;     // level 0..4
    bool paused = false;
};
struct ClockWishes {
    std::array<std::uint8_t, kMaxSeats> speed{};
    std::uint8_t paused = 0;    // bit per gang
};
struct Surrender { std::uint32_t week = 0; };
// Time left, never a time of day: the PCs' clocks may differ.
struct PlanningClock {
    std::uint32_t week = 0;
    std::uint32_t left_ms = 0;
    bool running = true;        // false = held while somebody is missing
};

inline constexpr std::uint8_t kChatAll = 0xFF;
inline constexpr std::size_t kMaxChatBytes = 100;
struct ChatSay {
    std::uint8_t to = kChatAll;
    std::string text;
};
struct ChatLine {
    std::uint8_t from = 0;
    std::uint8_t to = kChatAll;
    std::string text;
};

inline constexpr std::size_t kMaxCommandBytes = 16 * 1024;
inline constexpr std::size_t kMaxTextBytes = 400;
inline constexpr std::size_t kMaxEntries = 1024;   // per Turn
inline constexpr std::size_t kPartBytes = 48 * 1024;

// encode: the whole message with its first byte. decode: false unless `b` is exactly one such message.
std::vector<std::uint8_t> encode(const Hello&);
std::vector<std::uint8_t> encode(const Refused&);
std::vector<std::uint8_t> encode(const Lobby&);
std::vector<std::uint8_t> encode(const SeatRequest&);
std::vector<std::uint8_t> encode(const MatchSetup&);
std::vector<std::uint8_t> encode(const Loaded&);
std::vector<std::uint8_t> encode(const StartFailed&);
std::vector<std::uint8_t> encode(const Go&);
std::vector<std::uint8_t> encode(const Command&);
std::vector<std::uint8_t> encode(const Turn&);
std::vector<std::uint8_t> encode(const Refusal&);
std::vector<std::uint8_t> encode(const Progress&);
std::vector<std::uint8_t> encode(const WeekReady&);
std::vector<std::uint8_t> encode(const WeekStatus&);
std::vector<std::uint8_t> encode(const Stopped&);
std::vector<std::uint8_t> encode(const ClockWish&);
std::vector<std::uint8_t> encode(const ClockWishes&);
std::vector<std::uint8_t> encode(const Surrender&);
std::vector<std::uint8_t> encode(const PlanningClock&);
std::vector<std::uint8_t> encode(const ChatSay&);
std::vector<std::uint8_t> encode(const ChatLine&);
std::vector<std::uint8_t> encode(const Welcome&);
std::vector<std::uint8_t> encode(const SeatKey&);
std::vector<std::uint8_t> encode(const Restore&);
std::vector<std::uint8_t> encode(const RestorePart&);
std::vector<std::uint8_t> encode(const Missing&);

using Bytes = std::span<const std::uint8_t>;
bool decode(Bytes b, Hello& m);
bool decode(Bytes b, Refused& m);
bool decode(Bytes b, Lobby& m);
bool decode(Bytes b, SeatRequest& m);
bool decode(Bytes b, MatchSetup& m);
bool decode(Bytes b, Loaded& m);
bool decode(Bytes b, StartFailed& m);
bool decode(Bytes b, Go& m);
bool decode(Bytes b, Command& m);
bool decode(Bytes b, Turn& m);
bool decode(Bytes b, Refusal& m);
bool decode(Bytes b, Progress& m);
bool decode(Bytes b, WeekReady& m);
bool decode(Bytes b, WeekStatus& m);
bool decode(Bytes b, Stopped& m);
bool decode(Bytes b, ClockWish& m);
bool decode(Bytes b, ClockWishes& m);
bool decode(Bytes b, Surrender& m);
bool decode(Bytes b, PlanningClock& m);
bool decode(Bytes b, ChatSay& m);
bool decode(Bytes b, ChatLine& m);
bool decode(Bytes b, Welcome& m);
bool decode(Bytes b, SeatKey& m);
bool decode(Bytes b, Restore& m);
bool decode(Bytes b, RestorePart& m);
bool decode(Bytes b, Missing& m);

}  // namespace goc::game::mp
