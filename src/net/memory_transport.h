// A pretend network inside one process, with its own clock, so tests can
// connect, stall and cut players off without waiting or opening a socket.
// Of an address ("10.0.0.1:31998", "31998") only the port counts.
#pragma once

#include <deque>
#include <map>
#include <set>
#include <utility>

#include "net/transport.h"

namespace goc::net {

class MemoryTransport;

struct MemoryNet {
    std::uint64_t now_ms = 0;
    int latency_ms = 20;
    std::map<std::uint16_t, MemoryTransport*> listeners;
    // Calls through a go-between, by the number their signal carries.
    std::map<std::uint8_t, std::pair<MemoryTransport*, PeerId>> calls;
    bool no_way = false;                    // the routers let nothing through
    void advance(int ms) { now_ms += static_cast<std::uint64_t>(ms); }
};

class MemoryTransport final : public Transport {
public:
    explicit MemoryTransport(std::shared_ptr<MemoryNet> net, TransportTimeouts t = {})
        : net_(std::move(net)), timeouts_(t) {}
    ~MemoryTransport() override { shutdown(EndReason::left); }

    bool listen(std::uint16_t port, bool this_pc_only, std::string& error) override;
    PeerId connect(const std::string& address, std::string& error) override;
    void poll(std::vector<NetEvent>& out) override;
    bool send(PeerId peer, std::span<const std::uint8_t> data) override;
    void close(PeerId peer, EndReason reason) override;
    void shutdown(EndReason reason) override;
    void take_signals(std::vector<Signal>& out) override;
    void give_signal(const Signal& s) override;
    std::vector<std::string> take_settled() override { return std::exchange(settled_, {}); }

    // Unplugs this PC's cable. Plugged back in soon enough, what was sent still arrives.
    void set_cut(bool cut);

private:
    struct Link {
        MemoryTransport* other = nullptr;   // null = nobody at that address, or it has gone
        PeerId other_id = 0;
        std::uint64_t give_up = 0;          // connecting to nobody: when to say so
        bool through = false;
    };
    struct Due { std::uint64_t at; NetEvent event; };
    bool silent(const Link& l) const;
    void deliver(PeerId to, NetEvent e);

    std::shared_ptr<MemoryNet> net_;
    TransportTimeouts timeouts_;
    std::uint16_t port_ = 0;
    PeerId next_ = 1;
    std::map<PeerId, Link> links_;
    std::deque<Due> inbox_;
    std::vector<Signal> signals_;
    std::vector<std::string> settled_;
    std::set<std::string> called_;
    std::uint32_t calls_ = 0;
    bool cut_ = false;
    std::uint64_t cut_since_ = 0;
};

}  // namespace goc::net
