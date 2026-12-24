#include "net/net_session.h"

#include <algorithm>
#include <array>
#include <utility>

namespace goc::net {
namespace {

// The first byte of every message.
enum class Frame : std::uint8_t { greeting = 1, payload = 2 };

constexpr std::array<std::uint8_t, 7> kGreeting = {
    static_cast<std::uint8_t>(Frame::greeting), 'O', 'G', 'M', 'P',
    static_cast<std::uint8_t>(kLinkVersion & 0xFF), static_cast<std::uint8_t>(kLinkVersion >> 8)};
constexpr std::size_t kMagicEnd = 5;

}  // namespace

const char* end_reason_text(EndReason r) {
    switch (r) {
        case EndReason::none:          return "";
        case EndReason::left:          return "The other player left.";
        case EndReason::host_closed:   return "The host closed the game.";
        case EndReason::cancelled:     return "Joining was cancelled.";
        case EndReason::full:          return "The game is full.";
        case EndReason::wrong_version: return "The other player has a different version.";
        case EndReason::bad_data:      return "The connection sent data that makes no sense.";
        case EndReason::no_answer:     return "No game answered at that address.";
        case EndReason::lost:          return "The connection was lost.";
        case EndReason::kicked:        return "The host removed you from the game.";
        case EndReason::no_route:      return "Your router or the host's does not let this connection through.";
        case EndReason::failed:
        case EndReason::count_:        break;
    }
    return "The connection failed.";
}

NetSession::NetSession(std::unique_ptr<Transport> transport) : transport_(std::move(transport)) {}

NetSession::~NetSession() { leave(); }

bool NetSession::host(const HostSettings& settings, std::string& error) {
    if (state_ != State::idle) { error = "A game is already open."; return false; }
    if (!transport_) { error = "This build has no multiplayer."; return false; }
    if (settings.max_guests < 1) { error = "A game needs at least one guest."; return false; }
    if (!transport_->listen(settings.port, settings.this_pc_only, error)) return false;
    max_guests_ = settings.max_guests;
    events_.clear();
    state_ = State::hosting;
    return true;
}

bool NetSession::join(const std::string& address, std::string& error) {
    if (state_ != State::idle) { error = "A game is already open."; return false; }
    if (!transport_) { error = "This build has no multiplayer."; return false; }
    const PeerId host = transport_->connect(address, error);
    if (!host) return false;
    events_.clear();
    peers_[host] = {};
    state_ = State::joining;
    return true;
}

void NetSession::leave() {
    if (state_ == State::idle) return;
    const EndReason why = state_ == State::hosting ? EndReason::host_closed
                          : state_ == State::joining ? EndReason::cancelled
                                                     : EndReason::left;
    transport_->shutdown(why);
    peers_.clear();
    events_.clear();
    state_ = State::idle;
}

void NetSession::update(std::uint64_t now_ms) {
    if (state_ == State::idle) return;
    std::vector<NetEvent> in;
    transport_->poll(in);
    for (NetEvent& e : in) {
        if (state_ == State::idle) return;   // an earlier event ended the session
        switch (e.kind) {
            case NetEvent::Kind::connected: on_connected(e.peer, now_ms); break;
            case NetEvent::Kind::message:   on_message(e); break;
            case NetEvent::Kind::closed:    on_closed(e); break;
        }
    }
    // Connected but silent: whoever it is, it is not going to greet us.
    std::vector<PeerId> stalled;
    for (const auto& [id, p] : peers_)
        if (!p.admitted && p.deadline && now_ms >= p.deadline) stalled.push_back(id);
    for (const PeerId id : stalled) {
        if (state_ == State::hosting) {
            transport_->close(id, EndReason::bad_data);
            peers_.erase(id);
        } else {
            end_own(id, EndReason::no_answer, EndReason::cancelled);
        }
    }
}

std::vector<NetEvent> NetSession::take_events() { return std::exchange(events_, {}); }

void NetSession::on_connected(PeerId peer, std::uint64_t now_ms) {
    if (state_ == State::hosting) {
        const auto waiting = std::count_if(peers_.begin(), peers_.end(),
                                           [](const auto& p) { return !p.second.admitted; });
        if (static_cast<std::size_t>(waiting) >= kMaxWaiting) {
            transport_->close(peer, EndReason::full);
            return;
        }
        peers_[peer].deadline = now_ms + kGreetingMs;
        return;                              // the guest speaks first
    }
    const auto it = peers_.find(peer);
    if (it == peers_.end()) return;
    it->second.deadline = now_ms + kGreetingMs;
    send_greeting(peer);
}

void NetSession::on_message(NetEvent& e) {
    const auto it = peers_.find(e.peer);
    if (it == peers_.end()) return;          // dropped earlier in this same poll
    Peer& p = it->second;

    EndReason bad = EndReason::none;
    if (p.admitted) {
        if (!e.data.empty() && e.data[0] == static_cast<std::uint8_t>(Frame::payload)) {
            e.data.erase(e.data.begin());
            events_.push_back(std::move(e));
            return;
        }
        bad = EndReason::bad_data;
    } else if (e.data.size() < kGreeting.size() ||
               !std::equal(kGreeting.begin(), kGreeting.begin() + kMagicEnd, e.data.begin())) {
        bad = EndReason::bad_data;
    } else if (!std::equal(kGreeting.begin(), kGreeting.end(), e.data.begin())) {
        bad = EndReason::wrong_version;      // checked before the length: later versions may add to it
    } else if (e.data.size() != kGreeting.size()) {
        bad = EndReason::bad_data;
    } else if (state_ == State::hosting && admitted() >= max_guests_) {
        bad = EndReason::full;
    }

    if (bad == EndReason::none) {
        p.admitted = true;
        if (state_ == State::hosting) send_greeting(e.peer);
        else state_ = State::joined;
        events_.push_back({NetEvent::Kind::connected, e.peer, EndReason::none, {}});
    } else if (state_ == State::hosting) {
        drop(e.peer, bad);
    } else {
        end_own(e.peer, bad, bad);
    }
}

void NetSession::on_closed(const NetEvent& e) {
    const auto it = peers_.find(e.peer);
    if (it == peers_.end()) return;
    if (state_ != State::hosting) {
        end_own(e.peer, e.reason, EndReason::none);
        return;
    }
    const bool known = it->second.admitted;
    peers_.erase(it);
    if (known) events_.push_back({NetEvent::Kind::closed, e.peer, e.reason, {}});
}

void NetSession::drop(PeerId peer, EndReason reason) {
    const auto it = peers_.find(peer);
    if (it == peers_.end()) return;
    if (state_ != State::hosting) { leave(); return; }
    const bool known = it->second.admitted;
    transport_->close(peer, reason);
    peers_.erase(it);
    if (known) events_.push_back({NetEvent::Kind::closed, peer, reason, {}});
}

// A guest's only connection is over, so the session is too.
void NetSession::end_own(PeerId peer, EndReason reason, EndReason tell) {
    transport_->shutdown(tell);
    peers_.clear();
    state_ = State::idle;
    events_.push_back({NetEvent::Kind::closed, peer, reason, {}});
}

void NetSession::send_greeting(PeerId peer) { transport_->send(peer, kGreeting); }

bool NetSession::send(PeerId peer, std::span<const std::uint8_t> data) {
    const auto it = peers_.find(peer);
    if (it == peers_.end() || !it->second.admitted || data.size() > kMaxPayload) return false;
    std::vector<std::uint8_t> framed;
    framed.reserve(data.size() + 1);
    framed.push_back(static_cast<std::uint8_t>(Frame::payload));
    framed.insert(framed.end(), data.begin(), data.end());
    return transport_->send(peer, framed);
}

void NetSession::send_all(std::span<const std::uint8_t> data) {
    for (const PeerId id : peers()) send(id, data);
}

std::vector<PeerId> NetSession::peers() const {
    std::vector<PeerId> out;
    for (const auto& [id, p] : peers_)
        if (p.admitted) out.push_back(id);
    return out;
}

int NetSession::admitted() const {
    return static_cast<int>(std::count_if(peers_.begin(), peers_.end(),
                                          [](const auto& p) { return p.second.admitted; }));
}

}  // namespace goc::net
