#include "net/memory_transport.h"

#include <charconv>
#include <utility>

namespace goc::net {

bool MemoryTransport::listen(std::uint16_t port, bool, std::string& error) {
    if (port_ || net_->listeners.contains(port)) { error = "That port is in use."; return false; }
    port_ = port;
    net_->listeners[port] = this;
    return true;
}

PeerId MemoryTransport::connect(const std::string& address, std::string& error) {
    if (!address.empty() && address[0] == kThroughLobby) {
        const PeerId id = next_++;
        links_[id] = {nullptr, 0, net_->now_ms + static_cast<std::uint64_t>(timeouts_.through_ms), true};
        const auto number = static_cast<std::uint8_t>(net_->calls.size() + 1);
        net_->calls[number] = {this, id};
        signals_.push_back({{}, ++calls_, {number}});
        return id;
    }
    std::uint16_t port = 0;
    const char* end = address.data() + address.size();
    const std::size_t colon = address.rfind(':');
    const auto r = std::from_chars(address.data() + (colon == std::string::npos ? 0 : colon + 1), end, port);
    if (r.ec != std::errc{} || r.ptr != end || port == 0) { error = "That is not an address."; return 0; }
    const PeerId id = next_++;
    const auto it = net_->listeners.find(port);
    if (it == net_->listeners.end() || cut_ || it->second->cut_) {
        links_[id] = {nullptr, 0, net_->now_ms + static_cast<std::uint64_t>(timeouts_.connect_ms)};
        return id;
    }
    MemoryTransport& host = *it->second;
    const PeerId there = host.next_++;
    links_[id] = {&host, there, 0};
    host.links_[there] = {this, id, 0};
    host.deliver(there, {NetEvent::Kind::connected, there, EndReason::none, {}});
    deliver(id, {NetEvent::Kind::connected, id, EndReason::none, {}});
    return id;
}

void MemoryTransport::take_signals(std::vector<Signal>& out) {
    out.insert(out.end(), signals_.begin(), signals_.end());
    signals_.clear();
}

// The host hears a call and answers; the caller's line is open once the answer is back.
void MemoryTransport::give_signal(const Signal& s) {
    const auto it = s.data.size() == 1 ? net_->calls.find(s.data[0]) : net_->calls.end();
    if (it == net_->calls.end()) return;
    auto [caller, id] = it->second;
    if (!s.who.empty()) {
        if (port_ && called_.insert(s.who).second) signals_.push_back({s.who, 0, s.data});
        return;
    }
    const auto link = links_.find(id);
    if (caller != this || link == links_.end() || link->second.other || net_->no_way || net_->listeners.empty()) return;
    MemoryTransport& host = *net_->listeners.begin()->second;
    const PeerId there = host.next_++;
    link->second = {&host, there, 0};
    host.links_[there] = {this, id, 0};
    for (const std::string& w : host.called_) host.settled_.push_back(w);
    host.deliver(there, {NetEvent::Kind::connected, there, EndReason::none, {}});
    deliver(id, {NetEvent::Kind::connected, id, EndReason::none, {}});
}

void MemoryTransport::deliver(PeerId to, NetEvent e) {
    e.peer = to;
    inbox_.push_back({net_->now_ms + static_cast<std::uint64_t>(net_->latency_ms), std::move(e)});
}

bool MemoryTransport::silent(const Link& l) const {
    const auto cut_long = [&](const MemoryTransport& t) {
        return t.cut_ && net_->now_ms - t.cut_since_ >= static_cast<std::uint64_t>(timeouts_.silence_ms);
    };
    return cut_long(*this) || (l.other && cut_long(*l.other));
}

void MemoryTransport::poll(std::vector<NetEvent>& out) {
    // The latency is the same for everyone, so arrival order is sending order.
    std::deque<Due> later;
    for (Due& d : inbox_) {
        const auto it = links_.find(d.event.peer);
        if (it == links_.end()) continue;    // closed on this side: nothing more from it
        const Link& l = it->second;
        if (d.at > net_->now_ms || cut_ || (l.other && l.other->cut_)) {
            later.push_back(std::move(d));
            continue;
        }
        if (d.event.kind == NetEvent::Kind::closed) links_.erase(it);
        out.push_back(std::move(d.event));
    }
    inbox_ = std::move(later);

    for (auto it = links_.begin(); it != links_.end();) {
        const Link& l = it->second;
        const bool nobody = l.give_up && net_->now_ms >= l.give_up;
        if (nobody || silent(l)) {
            out.push_back({NetEvent::Kind::closed, it->first,
                           nobody ? l.through ? EndReason::no_route : EndReason::no_answer : EndReason::lost, {}});
            it = links_.erase(it);
        } else {
            ++it;
        }
    }
}

bool MemoryTransport::send(PeerId peer, std::span<const std::uint8_t> data) {
    const auto it = links_.find(peer);
    if (it == links_.end() || !it->second.other || data.size() > kMaxMessage) return false;
    it->second.other->deliver(it->second.other_id,
                              {NetEvent::Kind::message, 0, EndReason::none, {data.begin(), data.end()}});
    return true;
}

void MemoryTransport::close(PeerId peer, EndReason reason) {
    const auto it = links_.find(peer);
    if (it == links_.end()) return;
    if (MemoryTransport* other = it->second.other) {
        const PeerId there = it->second.other_id;
        other->deliver(there, {NetEvent::Kind::closed, there, reason, {}});
        const auto back = other->links_.find(there);
        if (back != other->links_.end()) back->second.other = nullptr;
    }
    links_.erase(it);
}

void MemoryTransport::shutdown(EndReason reason) {
    while (!links_.empty()) close(links_.begin()->first, reason);
    inbox_.clear();
    signals_.clear();
    settled_.clear();
    called_.clear();
    if (port_) net_->listeners.erase(port_);
    port_ = 0;
}

void MemoryTransport::set_cut(bool cut) {
    if (cut && !cut_) cut_since_ = net_->now_ms;
    cut_ = cut;
}

}  // namespace goc::net
