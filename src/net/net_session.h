// Hosting, joining and leaving, over any Transport. A peer counts as
// connected only after both sides have shown they are OpenGangsters and speak the
// same link version; until then it can send nothing else and is dropped if it stalls.
#pragma once

#include <map>

#include "net/transport.h"

namespace goc::net {

inline constexpr std::uint16_t kLinkVersion = 1;

class NetSession {
public:
    enum class State : std::uint8_t { idle, hosting, joining, joined };

    struct HostSettings {
        std::uint16_t port = kDefaultPort;
        int max_guests = 3;           // the host is the fourth player
        bool this_pc_only = false;
    };

    explicit NetSession(std::unique_ptr<Transport> transport);
    ~NetSession();
    NetSession(const NetSession&) = delete;
    NetSession& operator=(const NetSession&) = delete;

    // Both return false with a reason to show, and change nothing, unless idle.
    bool host(const HostSettings& settings, std::string& error);
    bool join(const std::string& address, std::string& error);
    // Cancels a join, leaves a game or stops hosting; the others are told. Safe when idle.
    void leave();

    // Call every frame with a clock that only goes forward.
    void update(std::uint64_t now_ms);
    // What happened since the last call. When this PC's own game ends (joining failed,
    // the host went away) a closed event says why and the session is idle again.
    std::vector<NetEvent> take_events();

    bool send(PeerId peer, std::span<const std::uint8_t> data);
    void send_all(std::span<const std::uint8_t> data);
    void drop(PeerId peer, EndReason reason);

    State state() const { return state_; }
    Transport* transport() { return transport_.get(); }   // for its signals
    std::vector<PeerId> peers() const;    // admitted peers; a guest sees only the host

    static constexpr std::size_t kMaxPayload = kMaxMessage - 1;
    static constexpr std::uint64_t kGreetingMs = 10000;
    static constexpr std::size_t kMaxWaiting = 8;   // connections yet to greet

private:
    struct Peer {
        bool admitted = false;
        std::uint64_t deadline = 0;   // for its greeting
    };
    void on_connected(PeerId peer, std::uint64_t now_ms);
    void on_message(NetEvent& e);
    void on_closed(const NetEvent& e);
    void send_greeting(PeerId peer);
    void end_own(PeerId peer, EndReason reason, EndReason tell);
    int admitted() const;

    std::unique_ptr<Transport> transport_;
    State state_ = State::idle;
    int max_guests_ = 0;
    std::map<PeerId, Peer> peers_;
    std::vector<NetEvent> events_;
};

}  // namespace goc::net
