// A match on disk. Every PC writes one at the start of the match and at every Begin, with the
// whole city, who plays which gang and where the shared stream stood, so any player can open the match
// again when the host is gone. All copies hold the same city; only the owner's seat and key differ.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "game/mp/match_setup.h"
#include "net/auth.h"

namespace goc::game::mp {

// Where a match stood when its city was copied. Between the PCs, too: a player who comes back is given
// the host's city together with this.
struct Checkpoint {
    std::string scene;            // the city file's own scene name
    std::uint64_t hash = 0;       // replay_state_hash of the city
    std::uint32_t week = 0;
    std::uint32_t first_week = 0;
    std::uint64_t tick = 0;       // the match's own count: a loaded city's starts at 0 again
    std::uint64_t limit = 0;
    std::uint32_t seq = 0;        // the last entry of the stream the city has seen
    std::uint32_t check = 0;
    bool planning = true;
    bool paused = false;
    std::int32_t speed = 0;
};

// A city to go on from, instead of its beginning.
struct CityCopy {
    Checkpoint at;
    std::vector<std::uint8_t> bytes;       // a GOCS file (save_world_state)
};

// How a player proves that a seat is his: a random key only his PC holds. The others know its SHA-256,
// so whoever opens the match again can tell its players without asking the old host.
using SeatProofs = std::array<net::Key32, kMaxSeats>;
net::Key32 seat_proof(const net::Key16& key);

struct MatchSave {
    std::string build;            // the program that wrote it
    std::uint32_t rules = 0;      // Compat::rules: another simulation cannot go on with it
    std::int64_t saved_at = 0;    // seconds since 1970, for the list
    MatchSetup setup;
    std::array<std::string, kMaxSeats> names;
    SeatProofs proofs{};
    std::uint8_t seat = 0;        // the owner's
    net::Key16 key{};
    std::uint8_t playing = 0;     // the players still in the match
    std::uint8_t out = 0;         // of these, the beaten who only watch (B39; 0 in a file before it)
    Checkpoint at;
    std::vector<std::uint8_t> city;   // a GOCS file (save_world_state)
};

// Two files a match, by turns, each written beside its place and then moved there: a write that is cut
// short leaves the one before it whole.
bool write_match_save(const std::filesystem::path& dir, const MatchSave& s, std::string& error);
// None when the file is damaged. `head_only` leaves the city out (it is checked all the same).
std::optional<MatchSave> read_match_save(const std::filesystem::path& file, bool head_only = false);

struct SavedMatch {
    std::filesystem::path file;
    MatchSave head;
};
// The newest file of every match, newest first.
std::vector<SavedMatch> list_match_saves(const std::filesystem::path& dir);
std::optional<MatchSave> newest_match_save(const std::filesystem::path& dir, std::uint64_t match_id, bool head_only);
void remove_match_saves(const std::filesystem::path& dir, std::uint64_t match_id);

// A city as bytes. Both go through a file in `dir`, the only form the city's own code knows.
bool read_file(const std::filesystem::path& file, std::vector<std::uint8_t>& out);
bool write_file(const std::filesystem::path& file, std::span<const std::uint8_t> bytes);

// Two thirds of a city file are zeros: runs of them are counted for the way over the network.
std::vector<std::uint8_t> squeeze(std::span<const std::uint8_t> bytes);
// False when `packed` is not a squeezed file of exactly `size` bytes.
bool unsqueeze(std::span<const std::uint8_t> packed, std::size_t size, std::vector<std::uint8_t>& out);

inline constexpr std::size_t kMaxCityBytes = 32u * 1024 * 1024;

inline void put(Writer& w, const Checkpoint& c) {
    w.str(c.scene).put(c.hash).put(c.week).put(c.first_week).put(c.tick).put(c.limit).put(c.seq).put(c.check)
        .put(c.planning).put(c.paused).put(c.speed);
}
inline void get(Reader& r, Checkpoint& c) {
    c.scene = r.str(80);
    c.hash = r.get<std::uint64_t>();
    c.week = r.get<std::uint32_t>();
    c.first_week = r.get<std::uint32_t>();
    c.tick = r.get<std::uint64_t>();
    c.limit = r.get<std::uint64_t>();
    c.seq = r.get<std::uint32_t>();
    c.check = r.get<std::uint32_t>();
    c.planning = r.get<bool>();
    c.paused = r.get<bool>();
    c.speed = r.get<std::int32_t>();
}

}  // namespace goc::game::mp
