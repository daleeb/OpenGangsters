// Finding games on the local network. A host listens for a short question on its own UDP
// port and answers with what the join page shows; a guest asks the whole network every second or so.
// Answers are hints only: joining goes through NetSession like any typed address.
//
// The host answers private and loopback addresses only, with a message no longer than it needs and at
// a bounded rate, so it is of no use for anything but this.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace goc::net {

inline constexpr std::uint16_t kLanPort = 31999;

struct LanGame {
    std::string address;       // "192.168.1.20:31998", ready for NetSession::join
    std::uint64_t id = 0;      // one hosted game: the same over every address it answers from
    std::string name, city, version;
    int players = 0, seats = 0;
    bool started = false;
};

// One UDP socket, closed until opened. Shared by both sides.
class LanSocket {
public:
    LanSocket() = default;
    ~LanSocket() { close(); }
    LanSocket(const LanSocket&) = delete;
    LanSocket& operator=(const LanSocket&) = delete;
    // port 0 = any free one. this_pc_only: 127.0.0.1 alone.
    bool open(std::uint16_t port, bool this_pc_only);
    void close();
    bool is_open() const { return fd_ != -1; }
    void send(std::uint32_t ip, std::uint16_t port, const std::vector<std::uint8_t>& data);
    // One waiting packet, or false. ip in host byte order.
    bool receive(std::uint32_t& ip, std::uint16_t& port, std::vector<std::uint8_t>& data);

private:
    std::intptr_t fd_ = -1;
};

class LanBeacon {
public:
    // False when another program has the port: the game can still be joined by address.
    bool open(bool this_pc_only, std::uint16_t lan_port = kLanPort);
    void close() { socket_.close(); }
    // `game.address` is ignored: the guest sees where the answer comes from. `port` = the game's.
    void set(const LanGame& game, std::uint16_t port) { game_ = game; port_ = port; }
    void update(std::uint64_t now_ms);

    static constexpr double kAnswersPerSecond = 20.0;

private:
    LanSocket socket_;
    LanGame game_;
    std::uint16_t port_ = 0;
    double tokens_ = kAnswersPerSecond;
    std::uint64_t at_ = 0;
};

class LanFinder {
public:
    bool open(bool this_pc_only, std::uint16_t lan_port = kLanPort);
    void close();
    bool is_open() const { return socket_.is_open(); }
    void update(std::uint64_t now_ms);
    // The games that answered in the last few seconds, in a steady order.
    const std::vector<LanGame>& games() const { return games_; }

    static constexpr std::uint64_t kAskMs = 1200, kKeepMs = 4000;
    static constexpr std::size_t kMost = 32;

private:
    LanSocket socket_;
    bool this_pc_only_ = false;
    std::uint16_t lan_port_ = kLanPort;
    std::uint32_t question_ = 0;
    std::uint64_t ask_at_ = 0;
    std::vector<LanGame> games_;
    std::vector<std::uint64_t> seen_;
};

// This PC's address on its network ("192.168.1.20"), "" when it has none. Sends nothing.
std::string lan_address();

// The packets, for tests.
std::vector<std::uint8_t> lan_question(std::uint32_t question);
bool read_lan_question(const std::vector<std::uint8_t>& b, std::uint32_t& question);
std::vector<std::uint8_t> lan_answer(std::uint32_t question, const LanGame& g, std::uint16_t port);
bool read_lan_answer(const std::vector<std::uint8_t>& b, std::uint32_t question, LanGame& g, std::uint16_t& port);
bool lan_private_address(std::uint32_t ip);

}  // namespace goc::net
