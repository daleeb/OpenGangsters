// Hosting, joining and every way a connection can end. The same checks run over
// the in-memory network and over GameNetworkingSockets on this PC's loopback address.
#include <chrono>
#include <functional>
#include <thread>

#include "net/memory_transport.h"
#include "net/net_session.h"
#include "test_framework.h"

#if GOC_MULTIPLAYER
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>
#endif

using namespace goc::net;

namespace {

using Bytes = std::vector<std::uint8_t>;
using Kind = NetEvent::Kind;

// A network the checks can drive: make transports, let time pass, unplug.
struct Rig {
    virtual ~Rig() = default;
    virtual std::unique_ptr<Transport> make() = 0;
    virtual void pass(int ms) = 0;
    virtual std::uint64_t now() const = 0;
    virtual std::string address(std::uint16_t port) const = 0;
    virtual void unplug(bool cut) = 0;      // cuts the transport made first (the host)
};

struct MemoryRig final : Rig {
    std::shared_ptr<MemoryNet> net = std::make_shared<MemoryNet>();
    MemoryTransport* first = nullptr;
    std::unique_ptr<Transport> make() override {
        auto t = std::make_unique<MemoryTransport>(net);
        if (!first) first = t.get();
        return t;
    }
    void pass(int ms) override { net->advance(ms); }
    std::uint64_t now() const override { return net->now_ms; }
    std::string address(std::uint16_t port) const override { return std::to_string(port); }
    void unplug(bool cut) override { first->set_cut(cut); }
};

#if GOC_MULTIPLAYER
struct GnsRig final : Rig {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~GnsRig() override { if (gns_running()) unplug(false); }
    std::unique_ptr<Transport> make() override { return make_gns_transport({1000, 2000}); }
    void pass(int ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms > 5 ? 5 : ms)); }
    std::uint64_t now() const override {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
    }
    std::string address(std::uint16_t port) const override { return "127.0.0.1:" + std::to_string(port); }
    void unplug(bool cut) override {        // the whole library: there is one loopback cable
        SteamNetworkingUtils()->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Send,
                                                          cut ? 100.0f : 0.0f);
    }
};
#endif

struct Player {
    explicit Player(Rig& r) : s(r.make()) {}
    NetSession s;
    std::vector<NetEvent> got;
    int count(Kind k) const {
        int n = 0;
        for (const auto& e : got) n += e.kind == k;
        return n;
    }
    EndReason ended() const {
        for (const auto& e : got) if (e.kind == Kind::closed) return e.reason;
        return EndReason::none;
    }
};

// Runs everyone until it is true, or the limit passes.
bool until(Rig& r, std::vector<Player*> all, const std::function<bool()>& done, int limit_ms = 20000) {
    const std::uint64_t end = r.now() + static_cast<std::uint64_t>(limit_ms);
    for (;;) {
        for (Player* p : all) {
            p->s.update(r.now());
            for (auto& e : p->s.take_events()) p->got.push_back(std::move(e));
        }
        if (done()) return true;
        if (r.now() >= end) return false;
        r.pass(10);
    }
}

// Several suites may run at once on one PC: take the first free port of our own range.
std::uint16_t host_on_free_port(NetSession& s, int guests) {
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = getpid();
#endif
    std::string error;
    for (int i = 0; i < 50; ++i) {
        const auto port = static_cast<std::uint16_t>(20000 + (pid / 4 * 50 + i) % 20000);
        if (s.host({port, guests, true}, error)) return port;
    }
    std::printf("  no port: %s\n", error.c_str());
    return 0;
}

bool join_up(Rig& r, Player& host, Player& guest, std::uint16_t port) {
    std::string error;
    guest.got.clear();
    host.got.clear();
    if (!guest.s.join(r.address(port), error)) { std::printf("  join: %s\n", error.c_str()); return false; }
    return until(r, {&host, &guest}, [&] { return host.count(Kind::connected) == 1 &&
                                                  guest.s.state() == NetSession::State::joined; });
}

void talk(Rig& r) {
    Player host(r), guest(r);
    const std::uint16_t port = host_on_free_port(host.s, 1);
    EXPECT(port != 0);
    EXPECT(join_up(r, host, guest, port));
    if (host.s.peers().size() != 1 || guest.s.peers().size() != 1) { EXPECT(false); return; }

    // Many small messages and one of the largest size arrive whole and in order, both ways.
    Bytes big(NetSession::kMaxPayload);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 31 + (i >> 8));
    bool sent = true;
    for (int i = 0; i < 200; ++i) {
        const Bytes m = {static_cast<std::uint8_t>(i), 7};
        sent = sent && guest.s.send(guest.s.peers()[0], m) && host.s.send(host.s.peers()[0], m);
    }
    sent = sent && guest.s.send(guest.s.peers()[0], big) && host.s.send(host.s.peers()[0], big);
    EXPECT(sent);
    EXPECT(until(r, {&host, &guest}, [&] { return host.count(Kind::message) == 201 && guest.count(Kind::message) == 201; }));
    for (const Player* p : {&host, &guest}) {
        int next = 0;
        bool ordered = true, whole = false;
        for (const auto& e : p->got) {
            if (e.kind != Kind::message) continue;
            if (next < 200) ordered = ordered && e.data == Bytes{static_cast<std::uint8_t>(next), 7};
            else whole = e.data == big;
            ++next;
        }
        EXPECT(ordered);
        EXPECT(whole);
    }
    big.push_back(0);
    EXPECT(!guest.s.send(guest.s.peers()[0], big));     // one byte too many
    EXPECT(!guest.s.send(9999, Bytes{1}));              // nobody there
    EXPECT(guest.s.state() == NetSession::State::joined);
}

void ends(Rig& r) {
    Player host(r), guest(r), second(r);
    std::string error;
    std::uint16_t port = host_on_free_port(host.s, 1);
    EXPECT(port != 0);
    EXPECT(!host.s.host({port, 1, true}, error));       // already hosting
    EXPECT(!second.s.host({port, 1, true}, error));     // the port is taken
    EXPECT(second.s.state() == NetSession::State::idle);
    EXPECT(!second.s.join("not an address", error));
    EXPECT(second.s.state() == NetSession::State::idle);

    // One seat: the second guest is told the game is full, and the first is not disturbed.
    EXPECT(join_up(r, host, guest, port));
    EXPECT(second.s.join(r.address(port), error));
    EXPECT(until(r, {&host, &guest, &second}, [&] { return second.s.state() == NetSession::State::idle; }));
    EXPECT(second.ended() == EndReason::full);
    EXPECT(host.count(Kind::connected) == 1 && host.count(Kind::closed) == 0);

    // The guest leaves: the host hears it and the seat is free again.
    guest.s.leave();
    EXPECT(until(r, {&host, &guest}, [&] { return host.count(Kind::closed) == 1; }));
    EXPECT(host.ended() == EndReason::left);
    EXPECT(join_up(r, host, second, port));

    // Removed by the host.
    host.s.drop(host.s.peers().at(0), EndReason::kicked);
    EXPECT(until(r, {&host, &second}, [&] { return second.s.state() == NetSession::State::idle; }));
    EXPECT(second.ended() == EndReason::kicked);

    // The host closes the game, then hosts and is joined again, on the same port, twice over.
    for (int round = 0; round < 2; ++round) {
        EXPECT(join_up(r, host, guest, port));
        host.s.leave();
        EXPECT(host.s.state() == NetSession::State::idle);
        EXPECT(until(r, {&host, &guest}, [&] { return guest.s.state() == NetSession::State::idle; }));
        EXPECT(guest.ended() == EndReason::host_closed);
        EXPECT(host.s.host({port, 1, true}, error));
    }

    // Cancel: at once, and then a moment into the attempt. No event, no ghost guest at the host.
    for (const int wait : {0, 1}) {
        host.got.clear();
        guest.got.clear();
        EXPECT(guest.s.join(r.address(port), error));
        for (int i = 0; i < wait; ++i) until(r, {&host, &guest}, [] { return true; });
        guest.s.leave();
        EXPECT(guest.s.state() == NetSession::State::idle);
        until(r, {&host, &guest}, [] { return false; }, 200);
        EXPECT(guest.got.empty());
        EXPECT(host.s.peers().empty());
    }
    EXPECT(join_up(r, host, guest, port));               // and the seat still works
    guest.s.leave();
    host.s.leave();

    // Nobody hosts there now.
    guest.got.clear();
    EXPECT(guest.s.join(r.address(port), error));
    EXPECT(until(r, {&guest}, [&] { return guest.s.state() == NetSession::State::idle; }));
    EXPECT(guest.ended() == EndReason::no_answer);
}

void silence(Rig& r) {
    Player host(r), guest(r);
    const std::uint16_t port = host_on_free_port(host.s, 1);
    EXPECT(port != 0);
    EXPECT(join_up(r, host, guest, port));

    // A short break loses nothing.
    r.unplug(true);
    EXPECT(guest.s.send(guest.s.peers().at(0), Bytes{42}));
    until(r, {&host, &guest}, [] { return false; }, 300);
    EXPECT(host.count(Kind::message) == 0);
    r.unplug(false);
    EXPECT(until(r, {&host, &guest}, [&] { return host.count(Kind::message) == 1; }));
    EXPECT(host.count(Kind::closed) == 0 && guest.count(Kind::closed) == 0);

    // A long one ends it on both sides.
    r.unplug(true);
    EXPECT(until(r, {&host, &guest}, [&] { return host.count(Kind::closed) && guest.count(Kind::closed); }, 40000));
    EXPECT(host.ended() == EndReason::lost);
    EXPECT(guest.ended() == EndReason::lost);
    EXPECT(guest.s.state() == NetSession::State::idle);
    EXPECT(host.s.state() == NetSession::State::hosting && host.s.peers().empty());
    r.unplug(false);
    EXPECT(join_up(r, host, guest, port));               // back in without a restart
}

}  // namespace

GOC_TEST(mp15_04_memory_messages_arrive_whole_and_in_order) { MemoryRig r; talk(r); }
GOC_TEST(mp15_04_memory_every_ending_and_hosting_again) { MemoryRig r; ends(r); }
GOC_TEST(mp15_04_memory_short_break_survives_long_one_ends) { MemoryRig r; silence(r); }

// Strangers: connections that are not a game of ours, or do not speak our version.
GOC_TEST(mp15_04_host_refuses_strangers) {
    MemoryRig r;
    Player host(r), guest(r);
    const std::uint16_t port = host_on_free_port(host.s, 3);
    std::string error;
    const auto reply_to = [&](const Bytes& hello) {
        auto raw = r.make();
        const PeerId id = raw->connect(r.address(port), error);
        std::vector<NetEvent> in;
        bool said = hello.empty();
        for (int ms = 0; ms < 15000; ms += 10) {
            r.pass(10);
            until(r, {&host}, [] { return true; });
            raw->poll(in);
            if (!said && !in.empty()) said = raw->send(id, hello);
            for (const auto& e : in) if (e.kind == Kind::closed) return e.reason;
        }
        return EndReason::none;
    };
    EXPECT(reply_to({2, 1, 2, 3}) == EndReason::bad_data);                         // game data before greeting
    EXPECT(reply_to({1, 'O', 'G'}) == EndReason::bad_data);                        // cut short
    EXPECT(reply_to({1, 'H', 'T', 'T', 'P', 1, 0}) == EndReason::bad_data);        // something else
    EXPECT(reply_to({1, 'O', 'G', 'M', 'P', 1, 0, 0}) == EndReason::bad_data);     // too long
    EXPECT(reply_to({1, 'O', 'G', 'M', 'P', 2, 0}) == EndReason::wrong_version);
    EXPECT(reply_to({1, 'O', 'G', 'M', 'P', 2, 0, 9}) == EndReason::wrong_version);  // a later, longer one
    EXPECT(reply_to({}) == EndReason::bad_data);                                   // never says a word
    EXPECT(host.got.empty());                                                      // the game saw none of it

    // Silent callers cannot pile up, and a real guest gets in once they have been cleared.
    std::vector<std::unique_ptr<Transport>> crowd;
    for (int i = 0; i < 20; ++i) {
        crowd.push_back(r.make());
        EXPECT(crowd.back()->connect(r.address(port), error) != 0);
    }
    r.pass(50);
    until(r, {&host}, [] { return true; });
    r.pass(50);
    std::size_t open = 0;
    for (auto& t : crowd) {
        std::vector<NetEvent> in;
        t->poll(in);
        bool closed = false;
        for (const auto& e : in) closed = closed || e.kind == Kind::closed;
        open += !closed;
    }
    EXPECT(open == NetSession::kMaxWaiting);
    r.pass(static_cast<int>(NetSession::kGreetingMs));
    until(r, {&host}, [] { return true; });
    EXPECT(join_up(r, host, guest, port));
}

// A host that answers the call but never the greeting: the guest is not left hanging.
GOC_TEST(mp15_04_guest_gives_up_on_a_silent_host) {
    MemoryRig r;
    auto mute = r.make();
    std::string error;
    EXPECT(mute->listen(500, true, error));
    Player guest(r);
    EXPECT(guest.s.join("500", error));
    EXPECT(until(r, {&guest}, [&] { return guest.s.state() == NetSession::State::idle; }));
    EXPECT(guest.ended() == EndReason::no_answer);
}

#if GOC_MULTIPLAYER
GOC_TEST(mp15_04_gns_messages_arrive_whole_and_in_order) { GnsRig r; talk(r); }
GOC_TEST(mp15_04_gns_every_ending_and_hosting_again) { GnsRig r; ends(r); }
GOC_TEST(mp15_04_gns_short_break_survives_long_one_ends) { GnsRig r; silence(r); }

// Single-player stays offline: the library starts with the first game and stops with the last.
GOC_TEST(mp15_04_gns_runs_only_while_a_game_is_open) {
    EXPECT(!gns_running());
    GnsRig r;
    Player host(r), guest(r);
    until(r, {&host, &guest}, [] { return true; });
    EXPECT(!gns_running());
    std::string error;
    const std::uint16_t port = host_on_free_port(host.s, 1);
    EXPECT(gns_running());
    EXPECT(guest.s.join(r.address(port), error));
    host.s.leave();
    EXPECT(gns_running());
    guest.s.leave();
    EXPECT(!gns_running());
}
#endif
