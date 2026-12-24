#include "net/lan_discovery.h"

#include <algorithm>
#include <random>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socklen = socklen_t;
#endif

namespace goc::net {

namespace {

constexpr std::uint32_t kAsk = 0x51434F47;      // "GOCQ"
constexpr std::uint32_t kAnswer = 0x52434F47;   // "GOCR"
constexpr std::uint8_t kVersion = 1;
constexpr std::size_t kMostText = 40, kMostPacket = 200;
constexpr std::uint32_t kLoopback = 0x7F000001u, kEveryone = 0xFFFFFFFFu;

#ifdef _WIN32
bool sockets_ready() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
}
void close_socket(std::intptr_t s) { closesocket(static_cast<SOCKET>(s)); }
#else
bool sockets_ready() { return true; }
void close_socket(std::intptr_t s) { ::close(static_cast<int>(s)); }
#endif

sockaddr_in address(std::uint32_t ip, std::uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    return a;
}

std::string text(std::uint32_t ip) {
    return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255) + "." +
           std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255);
}

template <class T> void put(std::vector<std::uint8_t>& b, T v) {
    for (std::size_t i = 0; i < sizeof(T); ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void put(std::vector<std::uint8_t>& b, const std::string& s) {
    const std::size_t n = std::min(s.size(), kMostText);
    b.push_back(static_cast<std::uint8_t>(n));
    b.insert(b.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
}

struct In {
    const std::vector<std::uint8_t>& b;
    std::size_t at = 0;
    bool ok = true;
    template <class T> T num() {
        T v{};
        if (b.size() - at < sizeof(T)) { ok = false; return v; }
        for (std::size_t i = 0; i < sizeof(T); ++i) v = static_cast<T>(v | static_cast<T>(T{b[at + i]} << (8 * i)));
        at += sizeof(T);
        return v;
    }
    std::string str() {
        const std::size_t n = num<std::uint8_t>();
        if (!ok || n > kMostText || b.size() - at < n) { ok = false; return {}; }
        std::string s;
        for (std::size_t i = 0; i < n; ++i)
            if (b[at + i] >= 32 && b[at + i] != 127) s.push_back(static_cast<char>(b[at + i]));
        at += n;
        return s;
    }
};

}  // namespace

bool LanSocket::open(std::uint16_t port, bool this_pc_only) {
    close();
    if (!sockets_ready()) return false;
    const auto s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if (s == INVALID_SOCKET) return false;
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
    const BOOL yes = TRUE;
#else
    if (s < 0) return false;
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    const int yes = 1;
#endif
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof yes);
    const sockaddr_in a = address(this_pc_only ? kLoopback : 0u, port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
        close_socket(static_cast<std::intptr_t>(s));
        return false;
    }
    fd_ = static_cast<std::intptr_t>(s);
    return true;
}

void LanSocket::close() {
    if (fd_ != -1) close_socket(fd_);
    fd_ = -1;
}

void LanSocket::send(std::uint32_t ip, std::uint16_t port, const std::vector<std::uint8_t>& data) {
    if (fd_ == -1) return;
    const sockaddr_in a = address(ip, port);
#ifdef _WIN32
    sendto(static_cast<SOCKET>(fd_), reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()),
           0, reinterpret_cast<const sockaddr*>(&a), sizeof a);
#else
    (void)!sendto(static_cast<int>(fd_), data.data(), data.size(), 0, reinterpret_cast<const sockaddr*>(&a),
                  sizeof a);
#endif
}

bool LanSocket::receive(std::uint32_t& ip, std::uint16_t& port, std::vector<std::uint8_t>& data) {
    if (fd_ == -1) return false;
    data.resize(kMostPacket + 1);
    // Windows reports an earlier answer nobody took, or a packet too long, as an error of this call:
    // step over a few of them.
    for (int tries = 0; tries < 16; ++tries) {
        sockaddr_in from{};
        socklen len = sizeof from;
#ifdef _WIN32
        const int n = recvfrom(static_cast<SOCKET>(fd_), reinterpret_cast<char*>(data.data()),
                               static_cast<int>(data.size()), 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n < 0) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) return false;
            continue;
        }
#else
        const auto n = recvfrom(static_cast<int>(fd_), data.data(), data.size(), 0,
                                reinterpret_cast<sockaddr*>(&from), &len);
        if (n < 0) return false;
#endif
        ip = ntohl(from.sin_addr.s_addr);
        port = ntohs(from.sin_port);
        data.resize(static_cast<std::size_t>(n));
        return true;
    }
    return false;
}

bool lan_private_address(std::uint32_t ip) {
    return (ip >> 24) == 127 || (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 ||
           (ip >> 16) == 0xA9FE;
}

std::vector<std::uint8_t> lan_question(std::uint32_t question) {
    std::vector<std::uint8_t> b;
    put(b, kAsk);
    b.push_back(kVersion);
    put(b, question);
    return b;
}
bool read_lan_question(const std::vector<std::uint8_t>& b, std::uint32_t& question) {
    In r{b};
    if (r.num<std::uint32_t>() != kAsk || r.num<std::uint8_t>() != kVersion) return false;
    question = r.num<std::uint32_t>();
    return r.ok && r.at == b.size();
}
std::vector<std::uint8_t> lan_answer(std::uint32_t question, const LanGame& g, std::uint16_t port) {
    std::vector<std::uint8_t> b;
    put(b, kAnswer);
    b.push_back(kVersion);
    put(b, question);
    put(b, port);
    put(b, g.id);
    b.push_back(static_cast<std::uint8_t>(g.players));
    b.push_back(static_cast<std::uint8_t>(g.seats));
    b.push_back(g.started ? 1 : 0);
    put(b, g.name);
    put(b, g.city);
    put(b, g.version);
    return b;
}
bool read_lan_answer(const std::vector<std::uint8_t>& b, std::uint32_t question, LanGame& g, std::uint16_t& port) {
    In r{b};
    if (r.num<std::uint32_t>() != kAnswer || r.num<std::uint8_t>() != kVersion ||
        r.num<std::uint32_t>() != question)
        return false;
    LanGame out;
    port = r.num<std::uint16_t>();
    out.id = r.num<std::uint64_t>();
    out.players = r.num<std::uint8_t>();
    out.seats = r.num<std::uint8_t>();
    out.started = r.num<std::uint8_t>() != 0;
    out.name = r.str();
    out.city = r.str();
    out.version = r.str();
    if (!r.ok || r.at != b.size() || port == 0 || out.seats > 16 || out.players > out.seats) return false;
    g = std::move(out);
    return true;
}

bool LanBeacon::open(bool this_pc_only, std::uint16_t lan_port) { return socket_.open(lan_port, this_pc_only); }

void LanBeacon::update(std::uint64_t now_ms) {
    tokens_ = std::min(kAnswersPerSecond,
                       tokens_ + kAnswersPerSecond * static_cast<double>(now_ms - at_) / 1000.0);
    at_ = now_ms;
    std::uint32_t ip = 0, question = 0;
    std::uint16_t port = 0;
    std::vector<std::uint8_t> b;
    for (int n = 0; n < 64 && socket_.receive(ip, port, b); ++n) {
        if (tokens_ < 1.0 || !lan_private_address(ip) || !read_lan_question(b, question)) continue;
        tokens_ -= 1.0;
        socket_.send(ip, port, lan_answer(question, game_, port_));
    }
}

bool LanFinder::open(bool this_pc_only, std::uint16_t lan_port) {
    this_pc_only_ = this_pc_only;
    lan_port_ = lan_port;
    question_ = std::random_device{}();
    ask_at_ = 0;
    return socket_.open(0, this_pc_only);
}

void LanFinder::close() {
    socket_.close();
    games_.clear();
    seen_.clear();
}

void LanFinder::update(std::uint64_t now_ms) {
    if (!socket_.is_open()) return;
    if (now_ms >= ask_at_) {
        ask_at_ = now_ms + kAskMs;
        const auto q = lan_question(question_);
        socket_.send(kLoopback, lan_port_, q);
        if (!this_pc_only_) socket_.send(kEveryone, lan_port_, q);
    }
    std::uint32_t ip = 0;
    std::uint16_t from = 0, port = 0;
    std::vector<std::uint8_t> b;
    for (int n = 0; n < 64 && socket_.receive(ip, from, b); ++n) {
        LanGame g;
        if (from != lan_port_ || !lan_private_address(ip) || !read_lan_answer(b, question_, g, port)) continue;
        g.address = text(ip) + ":" + std::to_string(port);
        // One game may answer over 127.0.0.1 and over the network: one row.
        const auto it = std::find_if(games_.begin(), games_.end(), [&](const LanGame& o) { return o.id == g.id; });
        if (it != games_.end()) {
            seen_[static_cast<std::size_t>(it - games_.begin())] = now_ms;
            *it = std::move(g);
        } else if (games_.size() < kMost) {
            games_.push_back(std::move(g));
            seen_.push_back(now_ms);
        }
    }
    for (std::size_t i = games_.size(); i-- > 0;)
        if (now_ms - seen_[i] > kKeepMs) {
            games_.erase(games_.begin() + static_cast<std::ptrdiff_t>(i));
            seen_.erase(seen_.begin() + static_cast<std::ptrdiff_t>(i));
        }
}

std::string lan_address() {
    // A UDP "connection" only picks the way out; no packet leaves.
    if (!sockets_ready()) return {};
    const auto s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if (s == INVALID_SOCKET) return {};
#else
    if (s < 0) return {};
#endif
    const sockaddr_in to = address(0xC0000201u, 9);   // 192.0.2.1, reserved for examples
    sockaddr_in me{};
    socklen len = sizeof me;
    const bool ok = connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0 &&
                    getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0;
    close_socket(static_cast<std::intptr_t>(s));
    const std::uint32_t ip = ok ? ntohl(me.sin_addr.s_addr) : 0;
    return lan_private_address(ip) && (ip >> 24) != 127 ? text(ip) : std::string{};
}

}  // namespace goc::net
