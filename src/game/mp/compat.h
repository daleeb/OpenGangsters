// Whether two PCs run the same game. A match only works when both run the same build with the
// same rules and the same game data, so the host compares these before it gives a player a seat.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "game/mp/wire.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game::mp {

// The messages of protocol.h. Raise it whenever one of them changes.
inline constexpr std::uint16_t kProtocol = 2;

struct Compat {
    struct File {
        std::string name;
        std::uint64_t hash = 0;   // 0 = not there
    };
    std::uint16_t protocol = kProtocol;
    std::string build;            // the program's version
    std::uint32_t rules = 0;      // the save format: it moves with every change to the simulation
    std::vector<File> files;      // the game data the simulation reads
};

// This PC's own. Reads about 20 small files, so take it once.
Compat local_compat(const platform::Vfs& vfs);
// Empty when `guest` may play with `host`; otherwise why not, for the guest to read.
std::string compat_problem(const Compat& host, const Compat& guest);
// One game data file ("Scenarios\\Scene1.dat"), 0 = not there.
std::uint64_t data_file_hash(const platform::Vfs& vfs, const std::string& name);
// The city file `city` of MatchRules is read from; "" for a new city.
std::string city_file(const std::string& city);

void put(Writer& w, const Compat& c);
void get(Reader& r, Compat& c);

}  // namespace goc::game::mp
