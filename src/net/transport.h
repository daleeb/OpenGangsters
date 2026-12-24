// The one seam between the game and a network library. A Transport moves
// whole messages, reliably and in order, between this PC and numbered peers. The
// real one is GnsTransport; MemoryTransport stands in for it in tests.
//
// Nothing touches the network until listen() or connect(), so single-player stays
// offline. Use every transport of a process from one thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace goc::net {

using PeerId = std::uint32_t;   // 0 = nobody; never reused while a transport lives

inline constexpr std::uint16_t kDefaultPort = 31998;
// The largest message either way. Anything bigger is sent in parts by its owner.
inline constexpr std::size_t kMaxMessage = 256 * 1024;

// Why a connection ended. The values travel between PCs: add at the end only.
enum class EndReason : std::uint8_t {
    none = 0,
    left,            // the other player left
    host_closed,     // the host stopped hosting
    cancelled,       // the joining player gave up
    full,            // no free seat
    wrong_version,   // the two builds speak different link versions
    bad_data,        // the other side sent something it should not have
    no_answer,       // nobody answered at that address
    lost,            // an open connection went silent
    failed,          // anything else the network library reports
    kicked,          // the host removed this player
    no_route,        // the two PCs could not find a way through their routers
    count_
};
const char* end_reason_text(EndReason r);

struct NetEvent {
    enum class Kind : std::uint8_t { connected, closed, message };
    Kind kind{};
    PeerId peer = 0;
    EndReason reason = EndReason::none;   // closed only
    std::vector<std::uint8_t> data;       // message only
};

struct TransportTimeouts {
    int connect_ms = 10000;   // give up on an address that never answers
    int silence_ms = 15000;   // an open connection with no sign of life is lost
    int through_ms = 30000;   // as connect_ms, through the go-between
};

// Two PCs behind routers find each other with a few short messages through a go-between (the
// online lobby). The transport makes and reads them; how they travel is its owner's business.
struct Signal {
    std::string who;                      // host: the guest it is from or for; guest: empty
    std::uint32_t call = 0;               // guest: which connect() it belongs to; a new one starts afresh
    std::vector<std::uint8_t> data;
};
// connect() with this in front goes through the go-between; the rest of the address is the owner's.
inline constexpr char kThroughLobby = '@';

class Transport {
public:
    virtual ~Transport() = default;
    // this_pc_only: accept players on this computer alone (tests).
    virtual bool listen(std::uint16_t port, bool this_pc_only, std::string& error) = 0;
    // "1.2.3.4:port" or "[v6]:port". Returns the peer the answer will come from, 0 on error.
    virtual PeerId connect(const std::string& address, std::string& error) = 0;
    virtual void poll(std::vector<NetEvent>& out) = 0;
    virtual bool send(PeerId peer, std::span<const std::uint8_t> data) = 0;
    // Ends one connection after what was already sent. No closed event comes back.
    virtual void close(PeerId peer, EndReason reason) = 0;
    // Ends everything at once and drops unread events. The transport can then be used again.
    virtual void shutdown(EndReason reason) = 0;

    // Signals to pass on, and one that came. A host answers each guest's first call only: a second one
    // needs a new name.
    virtual void take_signals(std::vector<Signal>&) {}
    virtual void give_signal(const Signal&) {}
    // Host: the guests whose call is over, one way or the other. They need no more signals.
    virtual std::vector<std::string> take_settled() { return {}; }
};

// The GameNetworkingSockets transport, or null in a build without multiplayer.
// stun: servers that tell a PC its address on the internet, "host:port,host:port"; asked only when
// connecting through the go-between.
std::unique_ptr<Transport> make_gns_transport(TransportTimeouts t = {}, std::string stun = {});
// True while the network library is running (never in single-player).
bool gns_running();

}  // namespace goc::net
