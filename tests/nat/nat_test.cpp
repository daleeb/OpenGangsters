// One PC behind a pretend router (see CMakeLists.txt). It hosts or joins through the go-between,
// which is nat_test.py: "S <who> <call> <hex>" on stdout and stdin are signals.
//   nat_test host|guest <own ip> <router's public ip or -> <kind of router> <stun>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include <steam/isteamnetworkingutils.h>
#include <steamnetworkingsockets_mock.h>

#include "net/net_session.h"

using namespace goc::net;

int main(int argc, char** argv) {
    if (argc < 6) return 2;
    const std::string role = argv[1], own = argv[2], router = argv[3], kind = argv[4], stun = argv[5];
    TEST_mocknetwork_config_t net;
    TEST_mocknetwork_interface_t nic;
    nic.m_ip.ParseString(own.c_str());
    if (router != "-") {
        TEST_mocknetwork_gateway_t g;
        g.m_public_ip.ParseString(router.c_str());
        using Nat = TEST_mocknetwork_nat_type;
        g.m_natType = kind == "open" ? Nat::FullCone : kind == "address" ? Nat::RestrictedCone
                      : kind == "port" ? Nat::PortRestrictedCone : Nat::Symmetric;
        net.m_vecGateways.push_back(g);
        nic.m_iGateway = 0;
    }
    net.m_vecInterfaces.push_back(nic);
    TEST_mocknetwork_init(net);

    std::mutex mutex;
    std::vector<Signal> mail;
    std::atomic<bool> over{false};
    std::thread reader([&] {
        for (std::string line; std::getline(std::cin, line);) {
            std::istringstream in(line);
            std::string s, who, hex;
            Signal m;
            if (!(in >> s >> who >> m.call >> hex) || s != "S") continue;
            m.who = who == "-" ? "" : who;
            for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
                m.data.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
            const std::lock_guard lock(mutex);
            mail.push_back(std::move(m));
        }
        over = true;                                       // the go-between is done with us
    });
    TransportTimeouts t;
    t.through_ms = 12000;
    NetSession session(make_gns_transport(t, stun));
    std::string why;
    const bool ok = role == "host" ? session.host({32000, 3, false}, why)   // on its one pretend adapter
                                   : session.join("@room", why);
    if (!ok) std::printf("X %s\n", why.c_str());
    if (argc > 6) {                                        // for looking into a pair that fails
        SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_LogLevel_P2PRendezvous,
                                                          k_ESteamNetworkingSocketsDebugOutputType_Verbose);
        SteamNetworkingUtils()->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Verbose,
                                                       [](ESteamNetworkingSocketsDebugOutputType, const char* t) {
                                                           std::fprintf(stderr, "%s\n", t);
                                                       });
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (ok && !over) {
        const auto now = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        session.update(now + 1);
        std::vector<Signal> out;
        session.transport()->take_signals(out);
        for (const Signal& s : out) {
            std::printf("S %s %u ", s.who.empty() ? "-" : s.who.c_str(), s.call);
            for (const auto b : s.data) std::printf("%02x", b);
            std::printf("\n");
        }
        for (const std::string& w : session.transport()->take_settled()) std::printf("D %s\n", w.c_str());
        {
            const std::lock_guard lock(mutex);
            for (const Signal& s : mail) session.transport()->give_signal(s);
            mail.clear();
        }
        for (const NetEvent& e : session.take_events()) {
            if (e.kind == NetEvent::Kind::connected) {
                std::printf("C %llu\n", static_cast<unsigned long long>(now));
                if (role == "guest") session.send(e.peer, std::vector<std::uint8_t>(200000, 7));
            } else if (e.kind == NetEvent::Kind::message) {
                bool good = e.data.size() == 200000;
                for (const auto b : e.data) good = good && b == 7;
                std::printf("M %d\n", good ? 1 : 0);
            } else {
                std::printf("E %s\n", end_reason_text(e.reason));
            }
        }
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    session.leave();
    std::fflush(stdout);
    std::quick_exit(0);                                    // the reader may still wait for a line
}
