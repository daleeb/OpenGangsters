// Transport over Valve's GameNetworkingSockets: UDP, encrypted, reliable and
// in order. The library runs only while a transport has a game open. Without a login
// service the encryption stops eavesdroppers but does not prove who the other side is.
#include "net/auth.h"
#include "net/transport.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#if GOC_MULTIPLAYER
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingcustomsignaling.h>
#include <steam/steamnetworkingsockets.h>

namespace goc::net {
namespace {

class GnsTransport;

// The library's status callback is a plain function; it finds its transport here.
std::vector<GnsTransport*>& open_transports() {
    static std::vector<GnsTransport*> v;
    return v;
}

constexpr int kReasonBase = k_ESteamNetConnectionEnd_App_Min;

// Signals leave the library on its own thread, also for a moment after their transport has gone.
struct Outbox {
    std::mutex mutex;
    std::vector<Signal> signals;
};
class Courier final : public ISteamNetworkingConnectionSignaling {
public:
    Courier(std::shared_ptr<Outbox> box, std::string who, std::uint32_t call)
        : box_(std::move(box)), who_(std::move(who)), call_(call) {}
    bool SendSignal(HSteamNetConnection, const SteamNetConnectionInfo_t&, const void* data, int size) override {
        const auto* p = static_cast<const std::uint8_t*>(data);
        const std::lock_guard lock(box_->mutex);
        if (box_->signals.size() < 256) box_->signals.push_back({who_, call_, {p, p + size}});
        return true;
    }
    void Release() override { delete this; }

private:
    std::shared_ptr<Outbox> box_;
    std::string who_;
    std::uint32_t call_;
};

class GnsTransport final : public Transport {
public:
    GnsTransport(TransportTimeouts t, std::string stun) : timeouts_(t), stun_(std::move(stun)) {}
    ~GnsTransport() override { shutdown(EndReason::left); }

    bool listen(std::uint16_t port, bool this_pc_only, std::string& error) override {
        if (listen_ != k_HSteamListenSocket_Invalid) { error = "This game is already hosting."; return false; }
        if (port == 0) { error = "Choose a port from 1 to 65535."; return false; }
        if (!open(error)) return false;
        SteamNetworkingIPAddr addr{};
        addr.Clear();
        if (this_pc_only) addr.SetIPv4(0x7F000001u, port);
        else addr.m_port = port;             // every address of this PC
        const auto opt = options();
        listen_ = SteamNetworkingSockets()->CreateListenSocketIP(addr, static_cast<int>(opt.size()), opt.data());
        if (listen_ == k_HSteamListenSocket_Invalid) {
            error = "Port " + std::to_string(port) + " could not be opened. Another program may be using it.";
            shutdown(EndReason::none);
            return false;
        }
        return true;
    }

    PeerId connect(const std::string& address, std::string& error) override {
        if (!address.empty() && address[0] == kThroughLobby) return connect_through(error);
        SteamNetworkingIPAddr addr{};
        if (!addr.ParseString(address.c_str()) || addr.m_port == 0) {
            error = "Enter an address like 192.168.1.20:" + std::to_string(kDefaultPort) + ".";
            return 0;
        }
        if (!open(error)) return 0;
        const auto opt = options();
        const HSteamNetConnection h =
            SteamNetworkingSockets()->ConnectByIPAddress(addr, static_cast<int>(opt.size()), opt.data());
        if (h == k_HSteamNetConnection_Invalid) {
            error = "The connection could not be started.";
            if (conns_.empty() && listen_ == k_HSteamListenSocket_Invalid) shutdown(EndReason::none);
            return 0;
        }
        return add(h);
    }

    void poll(std::vector<NetEvent>& out) override {
        if (!open_) return;
        SteamNetworkingSockets()->RunCallbacks();   // may queue for other transports too
        // A caller's first words may be here before the library has reported the connection: they wait for it.
        for (const auto& [id, c] : conns_)
            if (c.connected) read(id, c.handle);
        out.insert(out.end(), std::make_move_iterator(queue_.begin()), std::make_move_iterator(queue_.end()));
        queue_.clear();
    }

    bool send(PeerId peer, std::span<const std::uint8_t> data) override {
        const auto it = conns_.find(peer);
        if (it == conns_.end() || data.size() > kMaxMessage) return false;
        return SteamNetworkingSockets()->SendMessageToConnection(
                   it->second.handle, data.data(), static_cast<uint32>(data.size()),
                   k_nSteamNetworkingSend_ReliableNoNagle, nullptr) == k_EResultOK;
    }

    void close(PeerId peer, EndReason reason) override {
        const auto it = conns_.find(peer);
        if (it == conns_.end()) return;
        SteamNetworkingSockets()->CloseConnection(it->second.handle, kReasonBase + static_cast<int>(reason),
                                                  nullptr, /*bEnableLinger=*/true);
        conns_.erase(it);
        std::erase_if(queue_, [&](const NetEvent& e) { return e.peer == peer; });
    }

    void take_signals(std::vector<Signal>& out) override {
        const std::lock_guard lock(box_->mutex);
        out.insert(out.end(), std::make_move_iterator(box_->signals.begin()), std::make_move_iterator(box_->signals.end()));
        box_->signals.clear();
    }

    void give_signal(const Signal& s) override {
        if (!open_ || (!s.who.empty() && listen_ == k_HSteamListenSocket_Invalid)) return;
        Hearing h(*this, s.who);
        SteamNetworkingSockets()->ReceivedP2PCustomSignal(s.data.data(), static_cast<int>(s.data.size()), &h);
    }

    std::vector<std::string> take_settled() override { return std::exchange(settled_, {}); }

    void shutdown(EndReason reason) override {
        if (!open_) return;
        ISteamNetworkingSockets* lib = SteamNetworkingSockets();
        // No linger: the goodbye goes out now, before the library may stop below.
        for (const auto& [id, c] : conns_)
            lib->CloseConnection(c.handle, kReasonBase + static_cast<int>(reason), nullptr, false);
        conns_.clear();
        queue_.clear();
        settled_.clear();
        called_.clear();
        // A goodbye may still go out through the old box; what is in it now is nobody's any more.
        box_ = std::make_shared<Outbox>();
        if (listen_ != k_HSteamListenSocket_Invalid) lib->CloseListenSocket(listen_);
        listen_ = k_HSteamListenSocket_Invalid;
        open_ = false;
        std::erase(open_transports(), this);
        if (open_transports().empty()) GameNetworkingSockets_Kill();
    }

private:
    struct Conn {
        HSteamNetConnection handle = k_HSteamNetConnection_Invalid;
        bool ours = false;        // we called it; a caller of ours is announced once connected
        bool connected = false;
        std::string who{};        // it came through the go-between, from this guest
        bool through = false;     // we called through the go-between
    };

    // Reads one signal. The library asks it only about a call it does not know yet.
    struct Hearing final : ISteamNetworkingSignalingRecvContext {
        Hearing(GnsTransport& t, const std::string& who) : t_(t), who_(who) {}
        ISteamNetworkingConnectionSignaling* OnConnectRequest(HSteamNetConnection h, const SteamNetworkingIdentity&,
                                                              int) override {
            // A guest calls nobody's number but the host's, and there only once.
            if (who_.empty() || !t_.called_.insert(who_).second) return nullptr;
            const auto opt = t_.options(true);
            for (const auto& o : opt) SteamNetworkingUtils()->SetConfigValueStruct(o, k_ESteamNetworkingConfig_Connection, h);
            if (SteamNetworkingSockets()->AcceptConnection(h) != k_EResultOK) return nullptr;
            t_.conns_[t_.add(h, false)].who = who_;
            return new Courier(t_.box_, who_, 0);
        }
        void SendRejectionSignal(const SteamNetworkingIdentity&, const void*, int) override {}
        GnsTransport& t_;
        const std::string& who_;
    };

    PeerId connect_through(std::string& error) {
        if (!open(error)) return 0;
        const auto opt = options(true);
        const HSteamNetConnection h = SteamNetworkingSockets()->ConnectP2PCustomSignaling(
            new Courier(box_, {}, ++calls_), nullptr, 0, static_cast<int>(opt.size()), opt.data());
        if (h == k_HSteamNetConnection_Invalid) {
            error = "The connection could not be started.";
            if (conns_.empty() && listen_ == k_HSteamListenSocket_Invalid) shutdown(EndReason::none);
            return 0;
        }
        const PeerId id = add(h);
        conns_[id].through = true;
        return id;
    }

    bool open(std::string& error) {
        if (open_) return true;
        if (open_transports().empty()) {
            SteamDatagramErrMsg msg = {};
            // A name of its own for each run: calls through the go-between must be told apart.
            SteamNetworkingIdentity me{};
            Key16 name{};
            if (!random_bytes(name) || !me.SetGenericBytes(name.data(), name.size())) {
                error = "Networking could not start.";
                return false;
            }
            if (!GameNetworkingSockets_Init(&me, msg)) {
                error = std::string("Networking could not start: ") + msg;
                return false;
            }
        }
        open_transports().push_back(this);
        open_ = true;
        return true;
    }

    std::vector<SteamNetworkingConfigValue_t> options(bool through = false) const {
        std::vector<SteamNetworkingConfigValue_t> v(7);
        v[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged,
                    reinterpret_cast<void*>(&GnsTransport::on_status));
        v[1].SetInt32(k_ESteamNetworkingConfig_TimeoutInitial, timeouts_.connect_ms);
        if (through) {
            v[1].SetInt32(k_ESteamNetworkingConfig_TimeoutInitial, timeouts_.through_ms);
            SteamNetworkingConfigValue_t o{};
            o.SetInt32(k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable,
                       k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_All);
            v.push_back(o);
            o.SetString(k_ESteamNetworkingConfig_P2P_STUN_ServerList, stun_.c_str());
            v.push_back(o);
        }
        v[2].SetInt32(k_ESteamNetworkingConfig_TimeoutConnected, timeouts_.silence_ms);
        v[3].SetInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 2);   // there is no login service
        v[4].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(kMaxMessage));
        // A custom game's mod files (2 MB) may wait here beside a city that holds them once more.
        v[5].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, static_cast<int32>(kMaxMessage * 16));
        v[6].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, static_cast<int32>(kMaxMessage * 48));
        return v;
    }

    PeerId add(HSteamNetConnection h, bool ours = true) {
        const PeerId id = next_++;
        conns_[id] = {h, ours, false};
        return id;
    }

    void read(PeerId id, HSteamNetConnection h) {
        SteamNetworkingMessage_t* msgs[32];
        for (int n; (n = SteamNetworkingSockets()->ReceiveMessagesOnConnection(h, msgs, 32)) > 0;) {
            for (int i = 0; i < n; ++i) {
                const auto* p = static_cast<const std::uint8_t*>(msgs[i]->m_pData);
                queue_.push_back({NetEvent::Kind::message, id, EndReason::none, {p, p + msgs[i]->m_cbSize}});
                msgs[i]->Release();
            }
        }
    }

    static EndReason reason_of(const SteamNetConnectionInfo_t& info, bool was_connected, bool through) {
        const int code = info.m_eEndReason - kReasonBase;
        if (code > 0 && code < static_cast<int>(EndReason::count_)) return static_cast<EndReason>(code);
        if (was_connected) return EndReason::lost;
        if (through) return EndReason::no_route;
        return info.m_eEndReason == k_ESteamNetConnectionEnd_Misc_Timeout ||
                       info.m_eEndReason == k_ESteamNetConnectionEnd_Remote_Timeout
                   ? EndReason::no_answer
                   : EndReason::failed;
    }

    bool status(const SteamNetConnectionStatusChangedCallback_t& s) {
        auto it = std::find_if(conns_.begin(), conns_.end(),
                               [&](const auto& c) { return c.second.handle == s.m_hConn; });
        if (it == conns_.end()) {
            if (listen_ == k_HSteamListenSocket_Invalid || s.m_info.m_hListenSocket != listen_) return false;
            if (s.m_info.m_eState != k_ESteamNetworkingConnectionState_Connecting) return true;
            if (SteamNetworkingSockets()->AcceptConnection(s.m_hConn) == k_EResultOK) add(s.m_hConn, false);
            else SteamNetworkingSockets()->CloseConnection(s.m_hConn, 0, nullptr, false);
            return true;
        }
        const PeerId id = it->first;
        Conn& c = it->second;
        switch (s.m_info.m_eState) {
            case k_ESteamNetworkingConnectionState_Connected:
                if (!c.connected) queue_.push_back({NetEvent::Kind::connected, id, EndReason::none, {}});
                if (!c.connected && !c.who.empty()) settled_.push_back(c.who);
                c.connected = true;
                break;
            case k_ESteamNetworkingConnectionState_ClosedByPeer:
            case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
                if (c.connected) read(id, c.handle);   // what came before the goodbye still counts
                if (c.connected || c.ours)
                    queue_.push_back({NetEvent::Kind::closed, id, reason_of(s.m_info, c.connected, c.through), {}});
                if (!c.connected && !c.who.empty()) settled_.push_back(c.who);
                SteamNetworkingSockets()->CloseConnection(c.handle, 0, nullptr, false);
                conns_.erase(it);
                break;
            default: break;
        }
        return true;
    }

    static void on_status(SteamNetConnectionStatusChangedCallback_t* s) {
        for (GnsTransport* t : open_transports())
            if (t->status(*s)) return;
    }

    TransportTimeouts timeouts_;
    std::string stun_;
    std::shared_ptr<Outbox> box_ = std::make_shared<Outbox>();
    std::uint32_t calls_ = 0;
    std::set<std::string> called_;        // guests who have used their call
    std::vector<std::string> settled_;
    bool open_ = false;
    HSteamListenSocket listen_ = k_HSteamListenSocket_Invalid;
    PeerId next_ = 1;
    std::map<PeerId, Conn> conns_;
    std::vector<NetEvent> queue_;
};

}  // namespace

std::unique_ptr<Transport> make_gns_transport(TransportTimeouts t, std::string stun) {
    return std::make_unique<GnsTransport>(t, std::move(stun));
}
bool gns_running() { return !open_transports().empty(); }

}  // namespace goc::net

#else

namespace goc::net {
std::unique_ptr<Transport> make_gns_transport(TransportTimeouts, std::string) { return nullptr; }
bool gns_running() { return false; }
}  // namespace goc::net

#endif
