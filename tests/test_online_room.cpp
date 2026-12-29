// Hosting and joining through the online lobby. The first tests play the server
// themselves, with its faults; the last one, given a server, talks to the real SQL.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "game/mp/online_room.h"
#include "net/memory_transport.h"
#include "net/net_session.h"
#include "test_framework.h"

using namespace goc::game::mp;
using namespace goc::net;
using State = OnlineRoom::State;

namespace {

const std::string kRoom = "00000001-0000-4000-8000-000000000000", kSecret(64, '5'), kTicket(64, '7');

struct Server {
    std::vector<WebRequest> asked;
    std::function<std::string(const std::string& action, const Json& body)> answer;
    long status = 200;
    bool silent = false;                                 // takes the question and never answers
    std::vector<Json> heard(const std::string& action) const {
        std::vector<Json> out;
        for (const WebRequest& r : asked) {
            Json j;
            EXPECT(parse_json(r.body, j));
            if (j["action"].text == action) out.push_back(j);
        }
        return out;
    }
};
class ServerWeb final : public Web {
public:
    explicit ServerWeb(Server& s) : s_(s) {}
    void request(int id, WebRequest r) override {
        Json j;
        EXPECT(r.path == "/functions/v1/lobby" && parse_json(r.body, j));
        s_.asked.push_back(r);
        if (s_.silent) return;
        out_.push_back({WebEvent::Kind::reply, id, s_.status,
                        s_.status == 200 && s_.answer ? s_.answer(j["action"].text, j) : std::string{}});
    }
    void open_socket(int, std::string) override {}
    void send_text(std::string) override {}
    void close_socket() override {}
    void poll(std::vector<WebEvent>& out) override {
        out.insert(out.end(), out_.begin(), out_.end());
        out_.clear();
    }

private:
    Server& s_;
    std::vector<WebEvent> out_;
};

struct Rig {
    Server server;
    OnlineRoom room{[this] { return std::make_unique<ServerWeb>(server); }, "sb_publishable_test"};
    std::uint64_t now = 1000;
    Transport* link = nullptr;
    bool calling = false;
    Rig() {
        server.answer = [](const std::string& action, const Json& b) -> std::string {
            if (action == "open") return "{\"status\":\"ok\",\"room\":\"" + kRoom + "\",\"token\":\"" + kSecret + "\"}";
            if (action == "join")
                return "{\"status\":\"ok\",\"room\":\"" + kRoom + "\",\"guest\":\"g\",\"ticket\":\"" + kTicket + "\"}";
            return std::string("{\"status\":\"ok\",\"signals\":[]") + (b["code"].text == "new" ? ",\"code\":\"ABCDE12345\"}" : "}");
        };
    }
    void run(std::uint64_t ms) {
        for (const std::uint64_t end = now + ms; now < end;) {
            now += 20;
            room.update(now, link, calling);
        }
    }
};
RoomFacts facts() { return {true, false, false, "New city", 1, 4, 0}; }

}  // namespace

GOC_TEST(mp15_10_a_hosted_game_at_the_lobby) {
    Rig r;
    r.run(1000);
    r.room.change(facts());
    EXPECT(r.server.asked.empty() && r.room.state() == State::off);      // nothing before the host says so
    r.room.host("G\xF6tz' \"game\"\x01", "1.5.0", facts());
    r.run(3000);
    EXPECT(r.room.state() == State::open && r.room.code().empty());
    const auto open = r.server.heard("open");
    EXPECT(open.size() == 1 && open[0]["name"].text == "G\xC3\xB6tz' \"game\"" && open[0]["listed"].truth() &&
           open[0]["map"].text == "New city" && open[0]["seats"].integer() == 4);
    for (const WebRequest& q : r.server.asked) {
        EXPECT(q.path.find(kSecret) == std::string::npos && q.path.find('?') == std::string::npos);
        for (const auto& [k, v] : q.headers) EXPECT(v.find(kSecret) == std::string::npos);
    }

    // A change is told at once, and once.
    r.server.asked.clear();
    RoomFacts f = facts();
    f.players = 3;
    f.locked = true;
    r.room.change(f);
    r.run(600);
    r.room.change(f);
    r.run(10000);
    int sets = 0;
    for (const Json& h : r.server.heard("host")) {
        sets += h["set"].is(Json::Kind::object);
        EXPECT(h["room"].text == kRoom && h["token"].text == kSecret);
    }
    EXPECT(sets == 1 && r.server.heard("host")[0]["set"]["players"].integer() == 3);

    r.room.want_code(true);
    r.run(1000);
    EXPECT(r.room.code() == "ABCDE12345");
    r.run(9000);
    int codes = 0;
    for (const Json& h : r.server.heard("host")) codes += h["code"].text == "new";
    EXPECT_EQ(codes, 1);
    r.room.want_code(false);
    r.run(1000);
    EXPECT(r.room.code().empty() && r.server.heard("host").back()["code"].text == "none");

    // How often he asks: counts on it.
    r.server.asked.clear();
    r.run(3600'000);
    const auto lobby = r.server.asked.size();
    f.started = true;
    r.room.change(f);
    r.run(2000);
    r.server.asked.clear();
    r.run(3600'000);
    const auto match = r.server.asked.size();
    std::printf("  requests in an hour: %zu in the lobby, %zu in a match\n", lobby, match);
    EXPECT(lobby <= 900 && match <= 90);
    r.room.expect_calls(true);
    r.server.asked.clear();
    r.run(60'000);
    EXPECT(r.server.asked.size() >= 28 && r.server.asked.size() <= 31);

    r.room.close();
    r.run(100);
    EXPECT(r.server.heard("close").size() == 1 && r.room.state() == State::off);
    r.server.asked.clear();
    r.run(200'000);
    EXPECT(r.server.asked.empty());
}

// B46: a host who closes the program says so before it ends, also when the answer to his "open" is still on its way.
GOC_TEST(b46_the_lobby_hears_that_the_program_ends) {
    {
        Rig r;
        r.room.host("g", "1.5.0", facts());
        r.run(3000);
        r.room.close();
        r.room.finish(1000);
        EXPECT_EQ(r.server.heard("close").size(), 1u);
    }
    {
        Rig r;
        r.room.host("g", "1.5.0", facts());
        for (int i = 0; i < 100 && r.server.heard("open").empty(); ++i) r.run(20);
        r.room.close();
        r.room.finish(1000);
        const auto closed = r.server.heard("close");
        EXPECT(closed.size() == 1 && closed[0]["token"].text == kSecret);
    }
    Rig r;   // a lobby that does not answer holds the program up for no longer than asked
    r.room.host("g", "1.5.0", facts());
    r.run(3000);
    r.server.silent = true;
    r.room.close();
    const auto t0 = std::chrono::steady_clock::now();
    r.room.finish(50);
    EXPECT(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));
}

GOC_TEST(mp15_10_changes_while_the_room_opens_reach_the_lobby) {
    Rig r;
    RoomFacts f = facts();
    r.room.host("Game", "1.5.0", f);
    r.run(20);   // the opening request has gone out, its reply is still on the way
    f.listed = false;
    f.locked = true;
    f.players = 2;
    r.room.change(f);
    r.room.want_code(true);
    r.run(1000);
    const auto updates = r.server.heard("host");
    EXPECT(updates.size() == 1 && updates[0]["set"].is(Json::Kind::object) &&
           !updates[0]["set"]["listed"].truth() && updates[0]["set"]["locked"].truth() &&
           updates[0]["set"]["players"].integer() == 2 && !r.room.code().empty());
}

GOC_TEST(mp15_12_when_the_lobby_fails) {
    Rig r;
    r.server.status = 0;
    r.room.host("Game", "1.5.0", facts());
    r.run(3600'000);
    std::printf("  an hour without a lobby: %zu requests\n", r.server.asked.size());
    EXPECT(r.room.state() == State::failing && r.server.asked.size() > 20 && r.server.asked.size() < 90);
    r.server.status = 200;
    r.run(61'000);
    EXPECT(r.room.state() == State::open);
    // A change that fell into a gap is said again.
    r.server.status = 502;
    RoomFacts f = facts();
    f.players = 2;
    r.room.change(f);
    r.room.want_code(true);
    r.run(20'000);
    EXPECT(r.room.state() == State::failing);
    r.server.status = 200;
    r.server.asked.clear();
    r.run(61'000);
    EXPECT(r.room.state() == State::open && r.server.heard("host")[0]["set"]["players"].integer() == 2 && !r.room.code().empty());

    // The PC slept and the lobby swept the game away: it goes up again, with a code if it had one.
    const auto usual = r.server.answer;
    r.server.answer = [](const std::string&, const Json&) { return std::string("{\"status\":\"unknown\"}"); };
    r.run(5000);
    r.server.asked.clear();
    r.server.answer = usual;
    r.run(70'000);
    EXPECT(r.room.state() == State::open && r.server.heard("open").size() == 1 && r.room.code() == "ABCDE12345");
    EXPECT_EQ(r.server.heard("open")[0]["players"].integer(), 2);

    // No answer ever, nonsense, and a game closed before the lobby had answered.
    r.server.silent = true;
    r.run(10'000);
    r.server.silent = false;
    r.run(100'000);
    EXPECT(r.room.state() == State::open);
    for (const char* text : {"", "[", "[]", "null", "{}", "{\"status\":7}", "{\"status\":\"ok\",\"signals\":{\"a\":1}}",
                             "{\"status\":\"ok\",\"signals\":[{\"id\":-1},{\"id\":\"x\"},{\"id\":5,\"data\":\"zz\",\"from\":\"g\"}]}"}) {
        r.server.answer = [text](const std::string&, const Json&) { return std::string(text); };
        r.run(10'000);
    }
    r.server.answer = usual;
    r.run(61'000);
    EXPECT(r.room.state() == State::open);
    Rig s;
    s.room.host("Game", "1.5.0", facts());
    s.room.update(s.now += 20, nullptr, false);                      // asked, and not read yet
    s.room.close();
    s.run(100);
    EXPECT(s.server.heard("close").size() == 1 && s.server.heard("close")[0]["token"].text == kSecret);
    OnlineRoom none([] { return std::unique_ptr<Web>(); }, "key"), off([] { return std::unique_ptr<Web>(); }, "");
    none.host("Game", "1", facts());
    none.update(1, nullptr, false);
    EXPECT(!none.available() && none.state() == State::off && !off.available());
}

GOC_TEST(mp15_11_a_guest_has_one_ticket_for_each_call) {
    Rig r;
    auto net = std::make_shared<MemoryNet>();
    MemoryTransport phone(net);
    r.link = &phone;
    std::string why;
    std::vector<NetEvent> events;
    const auto call = [&] {
        r.calling = true;
        EXPECT(phone.connect("@" + kRoom, why) != 0);
    };
    r.room.enter(kRoom, "");
    r.run(500);
    EXPECT(r.server.asked.empty());                                  // he asks when he calls
    call();
    r.run(5000);
    EXPECT(r.server.heard("join").size() == 1 && r.server.heard("join")[0]["room"].text == kRoom && !r.server.heard("join")[0]["back"].truth());
    const auto talk = r.server.heard("guest");
    int sent = 0;
    for (const Json& t : talk) {
        EXPECT(t["ticket"].text == kTicket);
        sent += static_cast<int>(t["send"].items.size());
    }
    EXPECT(sent == 1 && talk.size() >= 4 && talk.size() <= 6);
    r.calling = false;                                               // through
    r.run(5000);
    EXPECT(r.server.heard("guest").back()["done"].truth());
    r.server.asked.clear();
    r.run(60'000);
    EXPECT(r.server.asked.empty());
    // The connection breaks in the match: a new call, a new ticket.
    r.room.coming_back(true);
    call();
    r.run(2000);
    EXPECT(r.server.heard("join").size() == 1 && r.server.heard("join")[0]["back"].truth());
    // What the lobby says when he cannot come in, as a new guest.
    for (const char* s : {"full", "started", "expired", "unknown", "slow", "busy"}) {
        r.server.answer = [s](const std::string&, const Json&) { return "{\"status\":\"" + std::string(s) + "\"}"; };
        r.room.enter(kRoom, "ABCDE12345");
        call();
        r.run(2000);
        const std::string p = r.room.take_problem();
        EXPECT(!p.empty() && r.room.take_problem().empty());
        EXPECT(r.server.heard("join").back()["code"].text == "ABCDE12345");
        const auto n = r.server.asked.size();
        r.run(20'000);
        EXPECT_EQ(r.server.asked.size(), n);
    }
}

// The real SQL and the Edge Function's code behind the real web connection; the routers are pretend ones.
// GOC_LOBBY_KEY = the installed project's publishable key, when GOC_LOBBY_SERVER is that project.
GOC_TEST(mp15_11_real_web_two_players_meet) {
    std::string at, key = "test";
#ifdef _MSC_VER
    char buf[128];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), "GOC_LOBBY_SERVER") == 0 && len != 0) at = buf;
    if (getenv_s(&len, buf, sizeof(buf), "GOC_LOBBY_KEY") == 0 && len != 0) key = buf;
#else
    if (const char* v = std::getenv("GOC_LOBBY_SERVER")) at = v;
    if (const char* v = std::getenv("GOC_LOBBY_KEY")) key = v;
#endif
    WebServer s;
    if (at.empty() || !parse_web_server(at, s) || s.secure == (key == "test") || !make_web(s, "OpenGangsters-test")) return;
    const auto web = [&] { return make_web(s, "OpenGangsters-test"); };
    struct Side {
        MemoryTransport* wire;
        NetSession net;
        OnlineRoom room;
        std::vector<NetEvent> events;
        Side(const std::shared_ptr<MemoryNet>& n, const OnlineRoom::MakeWeb& w, const std::string& k)
            : wire(new MemoryTransport(n)), net(std::unique_ptr<Transport>(wire)), room(w, k) {}
    };
    auto net = std::make_shared<MemoryNet>();
    Side host(net, web, key), a(net, web, key), b(net, web, key);
    const auto run = [&](const std::function<bool()>& done, int ms = 12000) {
        for (int t = 0; t < ms; t += 5) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            net->advance(5);
            for (Side* p : {&host, &a, &b}) {
                p->net.update(net->now_ms);
                for (auto& e : p->net.take_events()) p->events.push_back(std::move(e));
                p->room.update(net->now_ms, p->net.transport(), p->net.state() == NetSession::State::joining);
            }
            if (done()) return true;
        }
        return false;
    };
    std::string why;
    EXPECT(host.net.host({}, why));
    RoomFacts f = facts();
    f.listed = false;
    host.room.host("Louie's", "1.5.0", f);
    host.room.want_code(true);
    EXPECT(run([&] { return host.room.code().size() == 10; }));
    a.room.enter("", host.room.code());
    EXPECT(a.net.join("@x", why) && run([&] { return a.net.state() == NetSession::State::joined; }));
    // Without the code the room does not exist for a stranger; he needs to be told only once.
    b.room.enter("00000000-0000-4000-8000-000000000000", "");
    EXPECT(b.net.join("@x", why));
    std::string p;
    EXPECT(run([&] { p = b.room.take_problem(); return !p.empty(); }) && p == "The game is no longer there.");
    b.net.leave();
    // The host takes the game away: the code goes nowhere.
    const std::string code = host.room.code();
    host.room.close();
    (void)run([] { return false; }, 500);
    b.room.enter("", code);
    EXPECT(b.net.join("@x", why) && run([&] { p = b.room.take_problem(); return !p.empty(); }));
    EXPECT(p == "The game is no longer there.");
    // The two who had met do not need the lobby.
    EXPECT(a.net.state() == NetSession::State::joined && host.net.peers().size() == 1);
}
