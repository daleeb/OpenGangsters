// The internet's game list, against a pretend lobby server with its own clock, delays and faults.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "game/mp/online_list.h"
#include "net/json.h"
#include "net/web.h"
#include "test_framework.h"

using namespace goc::game::mp;
using goc::net::Json;
using goc::net::WebEvent;
using goc::net::WebRequest;
using State = OnlineList::State;
using CodeState = OnlineList::CodeState;

namespace {

std::string uuid(int n) {
    char b[40];
    std::snprintf(b, sizeof(b), "%08x-0000-4000-8000-000000000000", n);
    return b;
}

struct Room {
    std::string name = "Night game", build = "1.5", map = "ZIG ZAG";
    int players = 1, seats = 4, timer = 0;
    bool locked = false, listed = true;
    int revision = 1;
};
std::string row(const std::string& id, const Room& r) {
    using goc::net::json_quote;
    return "{\"room_id\":" + json_quote(id) + ",\"name\":" + json_quote(r.name) + ",\"build\":" + json_quote(r.build) +
           ",\"map\":" + json_quote(r.map) + ",\"players\":" + std::to_string(r.players) + ",\"seats\":" +
           std::to_string(r.seats) + ",\"planning_seconds\":" + std::to_string(r.timer) + ",\"joinable\":" +
           (r.players < r.seats ? "true" : "false") + ",\"locked\":" + (r.locked ? "true" : "false") +
           ",\"revision\":" + std::to_string(r.revision) + "}";
}

// The server: what lobby/migrations does with rooms, and what Supabase sends about it.
struct Lobby {
    std::uint64_t now = 1000;
    std::multimap<std::uint64_t, std::function<void()>> due;
    std::map<std::string, Room> rooms;
    std::mt19937 rng{5};
    int least = 20, most = 20;                     // one way, ms
    int lag = 0;                                   // more for the socket
    int http_status = 200;                         // 0 = no answer at all
    std::string find_answer = "[{\"status\":\"unknown\"}]";
    bool refuse_socket = false, refuse_join = false, no_table = false, deaf = false;
    int lists = 0, sockets = 0, joins = 0, beats = 0;
    std::vector<WebRequest> requests;
    std::vector<std::string> paths;

    struct Client {
        std::vector<WebEvent> inbox;
        int socket = 0;
        bool subscribed = false;
        std::uint64_t last = 0;                    // one socket's messages stay in order
    };
    std::set<std::shared_ptr<Client>> clients;

    std::uint64_t delay() { return static_cast<std::uint64_t>(std::uniform_int_distribution<int>(least, most)(rng)); }
    void later(std::uint64_t at, std::function<void()> f) { due.emplace(at, std::move(f)); }
    void text(const std::shared_ptr<Client>& c, std::string t, WebEvent::Kind kind = WebEvent::Kind::socket_text) {
        c->last = std::max(c->last, now + delay() + static_cast<std::uint64_t>(lag));
        later(c->last, [c, id = c->socket, kind, t = std::move(t)] {
            if (c->socket == id) c->inbox.push_back({kind, id, 0, t});
        });
    }
    void change(const char* type, const std::string& id, const Room& r) {
        const std::string rec = std::string(type) == "DELETE" ? "\"old_record\":{\"room_id\":\"" + id + "\"}"
                                                              : "\"record\":" + row(id, r);
        for (const auto& c : clients)
            if (c->subscribed)
                text(c, std::string("{\"topic\":\"realtime:opengangsters-listings\",\"event\":\"postgres_changes\",\"ref\":null,"
                                    "\"payload\":{\"ids\":[1],\"data\":{\"schema\":\"opengangsters\",\"table\":\"listings\","
                                    "\"type\":\"") + type + "\"," + rec + "}}}");
    }
    void set(const std::string& id, const std::function<void(Room&)>& f) {
        const auto it = rooms.find(id);
        if (it == rooms.end()) {
            Room r;
            f(r);
            r.revision = 1;
            rooms[id] = r;
            if (r.listed) change("INSERT", id, r);
            return;
        }
        const bool was = it->second.listed;
        const int rev = it->second.revision;
        f(it->second);
        it->second.revision = rev + 1;
        if (was && it->second.listed) change("UPDATE", id, it->second);
        else if (was) change("DELETE", id, it->second);
        else if (it->second.listed) change("INSERT", id, it->second);
    }
    void close(const std::string& id) {
        const auto it = rooms.find(id);
        if (it == rooms.end()) return;
        if (it->second.listed) change("DELETE", id, it->second);
        rooms.erase(it);
    }
    void cut() {
        for (const auto& c : clients)
            if (c->socket) {
                c->subscribed = false;
                text(c, "", WebEvent::Kind::socket_closed);
            }
    }
    std::string list() const {
        std::string s = "[";
        for (const auto& [id, r] : rooms)
            if (r.listed) s += (s.size() > 1 ? "," : "") + row(id, r);
        return s + "]";
    }
    void run() {
        while (!due.empty() && due.begin()->first <= now) {
            const auto f = due.begin()->second;
            due.erase(due.begin());
            f();
        }
    }
};

class FakeWeb final : public goc::net::Web {
public:
    explicit FakeWeb(Lobby& l) : l_(l) { l_.clients.insert(c_); }
    ~FakeWeb() override { l_.clients.erase(c_); }
    void request(int id, WebRequest r) override {
        l_.requests.push_back(r);
        const bool code = !r.body.empty();
        if (!code) ++l_.lists;
        // The answer is what the table held when the question arrived.
        l_.later(l_.now + l_.delay(), [this, &l = l_, c = c_, id, code] {
            const std::string body = l.http_status != 200 ? "{\"message\":\"no\"}" : code ? l.find_answer : l.list();
            l.later(l.now + l.delay(), [c, id, body, s = l.http_status] {
                c->inbox.push_back({WebEvent::Kind::reply, id, s, s ? body : ""});
            });
        });
    }
    void open_socket(int id, std::string path) override {
        close_socket();
        ++l_.sockets;
        l_.paths.push_back(path);
        c_->socket = id;
        c_->last = 0;
        l_.text(c_, "", l_.refuse_socket ? WebEvent::Kind::socket_closed : WebEvent::Kind::socket_open);
    }
    void send_text(std::string text) override {
        Json m;
        if (l_.deaf || !goc::net::parse_json(text, m)) return;
        const std::string ref = m["ref"].text;
        if (m["event"].text == "heartbeat") {
            ++l_.beats;
            l_.text(c_, "{\"topic\":\"phoenix\",\"event\":\"phx_reply\",\"payload\":{\"status\":\"ok\",\"response\":{}},\"ref\":\"" + ref + "\"}");
            return;
        }
        if (m["event"].text != "phx_join") return;
        ++l_.joins;
        const Json& want = m["payload"]["config"]["postgres_changes"];
        EXPECT(want.items.size() == 1 && want.items[0]["schema"].text == "opengangsters" && want.items[0]["table"].text == "listings");
        const std::string topic = goc::net::json_quote(m["topic"].text);
        l_.text(c_, "{\"topic\":" + topic + ",\"event\":\"phx_reply\",\"payload\":{\"status\":\"" + (l_.refuse_join ? "error" : "ok") +
                        "\",\"response\":{}},\"ref\":\"" + ref + "\"}");
        if (l_.refuse_join) return;
        // The subscription starts a moment after the join is accepted.
        l_.later(l_.now + 3 * l_.delay(), [&l = l_, c = c_, id = c_->socket, topic] {
            if (c->socket != id) return;
            c->subscribed = !l.no_table;
            l.text(c, "{\"topic\":" + topic + ",\"event\":\"system\",\"payload\":{\"extension\":\"postgres_changes\",\"status\":\"" +
                          (l.no_table ? "error" : "ok") + "\",\"message\":\"Subscribed to PostgreSQL\",\"channel\":\"x\"},\"ref\":null}");
        });
    }
    void close_socket() override {
        c_->socket = 0;
        c_->subscribed = false;
        std::erase_if(c_->inbox, [](const WebEvent& e) { return e.kind != WebEvent::Kind::reply; });
    }
    void poll(std::vector<WebEvent>& out) override {
        out.insert(out.end(), c_->inbox.begin(), c_->inbox.end());
        c_->inbox.clear();
    }

private:
    Lobby& l_;
    std::shared_ptr<Lobby::Client> c_ = std::make_shared<Lobby::Client>();
};

struct Player {
    Lobby& l;
    OnlineList list{[this] { return std::make_unique<FakeWeb>(l); }, "sb_publishable_test"};
    explicit Player(Lobby& lobby) : l(lobby) {}
    void run(int ms) {
        for (int t = 0; t < ms; t += 10) {
            l.now += 10;
            l.run();
            list.update(l.now);
        }
    }
    bool until(State s, int ms) {
        for (int t = 0; t < ms; t += 10) {
            run(10);
            if (list.state() == s) return true;
        }
        return false;
    }
    const OnlineGame* game(const std::string& id) const {
        for (const OnlineGame& g : list.games())
            if (g.id == id) return &g;
        return nullptr;
    }
    // Exactly the server's public rows.
    bool right() const {
        std::size_t n = 0;
        for (const auto& [id, r] : l.rooms) {
            if (!r.listed) continue;
            ++n;
            const OnlineGame* g = game(id);
            if (!g || g->revision != r.revision || g->players != r.players || g->name != r.name) return false;
        }
        return list.games().size() == n;
    }
};

}  // namespace

GOC_TEST(mp15_09_json_is_read_whole_or_refused) {
    Json j;
    EXPECT(goc::net::parse_json(R"( {"a":[1,-2.5e1,true,null,"x\"\\\u00e9\ud83d\ude00"],"b":{"c":false}} )", j));
    EXPECT(j["a"].items.size() == 5 && j["a"].items[0].integer() == 1 && j["a"].items[1].integer() == -25);
    EXPECT(j["a"].items[4].text == "x\"\\\xC3\xA9\xF0\x9F\x98\x80" && !j["b"]["c"].truth(true) && j["no"]["way"].is(Json::Kind::null));
    EXPECT(goc::net::parse_json("[" + goc::net::json_quote("a\n\"\\\x01z") + "]", j) && j.items[0].text == "a\n\"\\\x01z");
    for (const char* bad : {"", "{", "[1,]", "{\"a\"}", "{\"a\":1,}", "01", "1.", "+1", "nul", "\"a", "\"\\x\"", "\"\\ud800\"",
                            "[1] 2", "\"a\nb\"", "1e999", "{a:1}", "[1 2]", "-"})
        EXPECT(!goc::net::parse_json(bad, j) && j.is(Json::Kind::null));
    EXPECT(!goc::net::parse_json(std::string(100000, '['), j));
    // A real answer cut or bent anywhere never reads past its end.
    const std::string whole = "[" + row(uuid(1), {}) + "]";
    for (std::size_t n = 0; n < whole.size(); ++n) EXPECT(!goc::net::parse_json(whole.substr(0, n), j));
    std::mt19937 rng(3);
    for (int i = 0; i < 20000; ++i) {
        std::string s = whole;
        for (int k = 0; k < 3; ++k) s[rng() % s.size()] = static_cast<char>(rng());
        if (goc::net::parse_json(s, j) && !j.items.empty())
            if (const auto g = read_online_game(j.items[0]))
                EXPECT(g->players >= 1 && g->players <= g->seats && g->seats <= 4 && g->name.size() <= 48 && g->id.size() == 36);
    }
}

GOC_TEST(mp15_09_rows_from_strangers_are_checked) {
    Json j;
    const auto read = [&](const std::string& id, const Room& r) {
        EXPECT(goc::net::parse_json(row(id, r), j));
        return read_online_game(j);
    };
    Room r;
    r.name = "G\xC3\xB6tz \xD0\x9D\xF0\x9F\x98\x80\x07!";
    EXPECT(read(uuid(1), r)->name == "G\xF6tz ??!");
    r.name = "\x01\x02 ";
    EXPECT(!read(uuid(1), r));
    EXPECT(!read("not-an-id", {}) && !read(uuid(1) + "0", {}));
    for (const auto& f : std::vector<std::function<void(Room&)>>{
             [](Room& x) { x.players = 0; }, [](Room& x) { x.players = 5; }, [](Room& x) { x.seats = 9; }, [](Room& x) { x.seats = 1; },
             [](Room& x) { x.timer = -1; }, [](Room& x) { x.revision = 0; }, [](Room& x) { x.build = ""; }, [](Room& x) { x.map = ""; }}) {
        Room bad;
        f(bad);
        EXPECT(!read(uuid(1), bad));
    }
}

GOC_TEST(mp15_09_the_list_follows_every_change) {
    Lobby l;
    l.set(uuid(1), [](Room& r) { r.name = "First"; });
    Player p(l);
    p.run(5000);
    EXPECT(l.requests.empty() && l.sockets == 0 && p.list.state() == State::off);   // nothing before it is asked for
    p.list.browse(true);
    EXPECT(p.until(State::live, 3000) && p.right());
    EXPECT_EQ(l.lists, 2);
    for (const auto& [k, v] : l.requests[0].headers) EXPECT(k != "apikey" || v == "sb_publishable_test");
    const int lists = l.lists;

    l.set(uuid(2), [](Room& r) { r.name = "Second"; r.locked = true; });          // created
    p.run(100);
    EXPECT(p.right() && p.game(uuid(2))->locked);
    l.set(uuid(2), [](Room& r) { r.players = 4; });                                 // changed: full
    p.run(100);
    EXPECT(p.right() && !p.game(uuid(2))->joinable);
    l.set(uuid(1), [](Room& r) { r.listed = false; });                              // started or hidden
    p.run(100);
    EXPECT(p.right() && !p.game(uuid(1)));
    l.set(uuid(1), [](Room& r) { r.listed = true; });                               // shown again
    p.run(100);
    EXPECT(p.right() && p.game(uuid(1))->revision == 3);
    l.close(uuid(2));                                                               // closed
    p.run(100);
    EXPECT(p.right() && p.list.games().size() == 1);
    EXPECT(l.lists == lists);                                                       // all of it without asking again
    p.run(60'000);
    EXPECT(l.beats >= 2 && p.list.state() == State::live);

    p.list.browse(false);
    EXPECT(p.list.games().empty() && p.list.state() == State::off);
    for (const auto& c : l.clients) EXPECT(c->socket == 0);
    const std::size_t asked = l.requests.size();
    p.run(300'000);
    EXPECT(l.requests.size() == asked && l.sockets == 1);                           // and nothing after he has left
}

GOC_TEST(mp15_09_changes_during_the_first_answer_are_not_lost) {
    // The change at every moment around the two requests and the subscription.
    for (int at = 0; at < 700; at += 10) {
        Lobby l;
        l.least = 10;
        l.most = 90;
        l.rng.seed(static_cast<unsigned>(at));
        l.set(uuid(1), [](Room&) {});
        l.set(uuid(2), [](Room&) {});
        l.set(uuid(3), [](Room&) {});
        Player p(l);
        p.list.browse(true);
        p.run(at);
        l.set(uuid(1), [](Room& r) { r.players = 2; });
        l.set(uuid(1), [](Room& r) { r.players = 3; });
        l.close(uuid(2));
        l.set(uuid(3), [](Room& r) { r.listed = false; });
        l.set(uuid(3), [](Room& r) { r.listed = true; });
        l.set(uuid(4), [](Room&) {});
        EXPECT(p.until(State::live, 5000));
        p.run(500);
        EXPECT(p.right() && l.lists == 2);
    }
}

GOC_TEST(mp15_09_late_changes_do_not_undo_a_newer_list) {
    Lobby l;
    l.set(uuid(1), [](Room&) {});
    Player p(l);
    p.list.browse(true);
    EXPECT(p.until(State::live, 3000));
    l.lag = 1000;
    for (int players = 2; players <= 4; ++players) {
        l.set(uuid(1), [&](Room& r) { r.players = players; });
        p.run(100);
    }
    p.list.refresh();                                       // the whole list overtakes the three changes
    p.run(100);
    EXPECT(p.right() && p.game(uuid(1))->players == 4);
    for (int i = 0; i < 150; ++i) {
        p.run(10);
        EXPECT(p.right());
    }
}

GOC_TEST(mp15_09_any_order_of_events_ends_right_without_duplicates) {
    for (unsigned seed = 1; seed <= 60; ++seed) {
        Lobby l;
        l.least = 5;
        l.most = 400;
        l.rng.seed(seed);
        std::mt19937 rng(seed * 977);
        Player p(l);
        p.list.browse(true);
        int closed[12] = {};                       // a closed room's id never comes back
        for (int step = 0; step < 300; ++step) {
            const auto slot = rng() % 12;
            const std::string id = uuid(static_cast<int>(slot) + 12 * closed[slot]);
            switch (rng() % 12) {
                case 0:
                    l.close(id);
                    ++closed[slot];
                    break;
                case 1: l.set(id, [](Room& r) { r.listed = !r.listed; }); break;
                case 2: if (rng() % 8 == 0) l.cut(); break;
                case 3: if (rng() % 8 == 0) l.http_status = 500; break;
                case 4: l.http_status = 200; break;
                case 5: if (rng() % 4 == 0) p.list.refresh(); break;
                default: l.set(id, [&](Room& r) { r.players = 1 + static_cast<int>(rng() % 4); }); break;
            }
            for (auto wait = rng() % 30; wait > 0; --wait) {
                std::map<std::string, std::int64_t> before, after;
                for (const OnlineGame& g : p.list.games()) before[g.id] = g.revision;
                p.run(10);
                for (const OnlineGame& g : p.list.games()) {
                    EXPECT(after.emplace(g.id, g.revision).second);                   // never twice
                    EXPECT(!before.contains(g.id) || before[g.id] <= g.revision);     // never back in time
                }
            }
        }
        l.http_status = 200;
        EXPECT(p.until(State::live, 400'000));
        p.run(2000);
        EXPECT(p.right());
    }
}

GOC_TEST(mp15_09_without_live_updates_the_list_is_asked_for_again) {
    for (int fault = 0; fault < 4; ++fault) {
        Lobby l;
        l.refuse_socket = fault == 0;
        l.refuse_join = fault == 1;
        l.no_table = fault == 2;
        l.deaf = fault == 3;
        l.set(uuid(1), [](Room&) {});
        Player p(l);
        p.list.browse(true);
        EXPECT(p.until(State::polling, 1000) && p.right());
        l.set(uuid(2), [](Room&) {});
        p.run(static_cast<int>(OnlineList::kPollMs) + 200);
        EXPECT(p.right() && p.list.state() == State::polling);
        // The player's own refresh, but not as fast as he can click.
        l.set(uuid(3), [](Room&) {});
        const int lists = l.lists;
        p.list.refresh();
        p.run(100);
        EXPECT(p.right() && l.lists == lists + 1);
        for (int i = 0; i < 10; ++i) {
            p.list.refresh();
            p.run(10);
        }
        EXPECT(l.lists == lists + 1);
        p.run(1'200'000);
        EXPECT(l.sockets <= 18 && l.lists < 75);           // twenty minutes of trouble stay cheap
        // It heals by itself.
        l.refuse_socket = l.refuse_join = l.no_table = l.deaf = false;
        EXPECT(p.until(State::live, 130'000) && p.right());
    }
}

GOC_TEST(mp15_09_a_lost_connection_is_noticed_and_the_gap_closed) {
    Lobby l;
    l.set(uuid(1), [](Room&) {});
    l.set(uuid(2), [](Room&) {});
    Player p(l);
    p.list.browse(true);
    EXPECT(p.until(State::live, 3000));
    l.cut();
    p.run(30);
    EXPECT(p.list.state() == State::polling);
    l.close(uuid(1));                                       // nobody tells him
    l.set(uuid(2), [](Room& r) { r.players = 2; });
    EXPECT(p.until(State::live, 10'000) && p.right());
    // A line that dies without a word: the heartbeat finds it.
    l.deaf = true;
    for (const auto& c : l.clients) c->subscribed = false;
    p.run(2 * static_cast<int>(OnlineList::kHeartbeatMs) + 100);
    EXPECT(p.list.state() == State::polling);
    // No internet at all: said so, and the old games go after a while.
    l.http_status = 0;
    l.refuse_socket = true;
    EXPECT(p.until(State::offline, 60'000) && !p.list.games().empty());
    p.run(static_cast<int>(OnlineList::kStaleMs) + 1000);
    EXPECT(p.list.games().empty() && p.list.state() == State::offline);
    l.http_status = 200;
    l.refuse_socket = l.deaf = false;
    EXPECT(p.until(State::live, 300'000) && p.right());
}

GOC_TEST(mp15_09_invite_codes_say_what_became_of_the_game) {
    EXPECT(clean_code(" abcde-fghjk ") == "ABCDEFGHJK" && clean_code("OIL0000000") == "0110000000");
    EXPECT(clean_code("ABCDE").empty() && clean_code("ABCDEFGHJU").empty() && clean_code("ABCDE_FGHJ").empty());
    Lobby l;
    Player p(l);
    p.list.find_code("short");
    EXPECT(p.list.code_state() == CodeState::unknown && l.requests.empty());
    const std::string rest = row(uuid(7), {}).substr(1);
    const std::pair<std::string, CodeState> cases[] = {
        {"[{\"status\":\"open\"," + rest + "]", CodeState::open},       {"[{\"status\":\"full\"," + rest + "]", CodeState::full},
        {"[{\"status\":\"started\"," + rest + "]", CodeState::started}, {"[{\"status\":\"expired\",\"room_id\":null}]", CodeState::expired},
        {"[{\"status\":\"unknown\"}]", CodeState::unknown},             {"[{\"status\":\"open\"}]", CodeState::failed},
        {"[]", CodeState::failed},                                       {"<html>", CodeState::failed}};
    for (const auto& [answer, want] : cases) {
        l.find_answer = answer;
        p.list.find_code("abcde-fghjk");
        EXPECT(p.list.code_state() == CodeState::asking);
        p.run(100);
        EXPECT(p.list.code_state() == want);
        if (want == CodeState::open) EXPECT(p.list.code_game().id == uuid(7));
    }
    EXPECT(l.requests[0].body == "{\"code\":\"ABCDEFGHJK\"}" && l.sockets == 0);
    // Without a key in this build, or without a web connection, nothing is asked.
    OnlineList bare([&] { return std::make_unique<FakeWeb>(l); }, "");
    const std::size_t asked = l.requests.size();
    bare.browse(true);
    bare.find_code("abcde-fghjk");
    bare.update(1);
    EXPECT(!bare.available() && bare.code_state() == CodeState::failed && l.requests.size() == asked);
    OnlineList none([] { return std::unique_ptr<goc::net::Web>(); }, "key");
    none.browse(true);
    none.update(1);
    EXPECT(!none.available() && none.state() == State::off);
}

GOC_TEST(mp15_09_filters_and_order) {
    std::vector<OnlineGame> g;
    const auto add = [&](const char* name, const char* map, const char* build, bool joinable, bool locked) {
        g.push_back({uuid(static_cast<int>(g.size())), name, build, map, joinable ? 1 : 4, 4, 0, joinable, locked, 1});
    };
    add("Zoe", "ZIG ZAG", "1.5", true, false);
    add("anna", "New city", "1.5", true, true);
    add("Bert", "New city", "1.6", true, false);
    add("Carl", "zig zag", "1.5", false, false);
    using V = std::vector<std::size_t>;
    EXPECT(filter_games(g, {}, "1.5") == (V{1, 0, 2, 3}));
    EXPECT(filter_games(g, {"zig", false, false, false}, "1.5") == (V{0, 3}));
    EXPECT(filter_games(g, {"ANN", false, false, false}, "1.5") == (V{1}));
    EXPECT(filter_games(g, {"", true, false, false}, "1.5") == (V{1, 0, 2}));
    EXPECT(filter_games(g, {"", true, true, true}, "1.5") == (V{0}));
}

GOC_TEST(mp15_09_only_a_safe_server_address_is_taken) {
    goc::net::WebServer s;
    EXPECT(goc::net::parse_web_server("https://abc.supabase.co", s) && s.host == "abc.supabase.co" && s.port == 443 && s.secure);
    EXPECT(goc::net::parse_web_server("http://127.0.0.1:8123/", s) && s.port == 8123 && !s.secure);
    for (const char* bad : {"abc.supabase.co", "http://abc.supabase.co", "https://", "https://a/b", "https://a:0", "https://a:x",
                            "https://u@a", "ftp://a", "https://a:99999"})
        EXPECT(!goc::net::parse_web_server(bad, s));
}

// The real web connection against lobby/test/server.mjs, when that runs (GOC_LOBBY_SERVER = its address).
GOC_TEST(mp15_09_real_web_connection_on_this_computer) {
    std::string at;
#ifdef _MSC_VER
    char buf[128];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), "GOC_LOBBY_SERVER") == 0 && len != 0) at = buf;
#else
    if (const char* v = std::getenv("GOC_LOBBY_SERVER")) at = v;
#endif
    goc::net::WebServer s;
    if (at.empty() || !goc::net::parse_web_server(at, s) || s.secure) return;
    const auto server = goc::net::make_web(s, "OpenGangsters-test");
    if (!server) return;
    const auto t0 = std::chrono::steady_clock::now();
    OnlineList list([&] { return goc::net::make_web(s, "OpenGangsters-test"); }, "test");
    std::vector<WebEvent> got;
    const auto until = [&](const std::function<bool()>& done, int ms = 5000) {
        for (int i = 0; i < ms / 5; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            list.update(static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()) + 1);
            if (done()) return true;
        }
        return false;
    };
    const auto test = [&](const char* path, const std::string& body) {
        got.clear();
        server->request(1, {path, {}, body});
        EXPECT(until([&] { server->poll(got); return !got.empty(); }) && got[0].status == 200);
        return got.empty() ? std::string{} : got[0].text;
    };
    const std::string rooms = "opengangsters_private.rooms";
    test("/test/sql", "delete from " + rooms);
    list.browse(true);
    EXPECT(until([&] { return list.state() == State::live; }) && list.games().empty());
    Json made;
    EXPECT(goc::net::parse_json(test("/test/sql", "insert into " + rooms + " (listed, name, build, map, players, seats) values "
                                                  "(true, 'G\xC3\xB6tz', '1.5', 'ZIG ZAG', 1, 4) returning room_id"), made));
    const std::string id = made.items.empty() ? "" : made.items[0]["room_id"].text;
    EXPECT(until([&] { return list.games().size() == 1; }) && list.games()[0].name == "G\xF6tz" && list.games()[0].id == id);
    test("/test/sql", "update " + rooms + " set players = 3");
    EXPECT(until([&] { return list.games().size() == 1 && list.games()[0].players == 3; }));
    test("/test/sql", "update " + rooms + " set started = true");
    EXPECT(until([&] { return list.games().empty(); }));
    test("/test/sql", "update " + rooms + " set started = false");
    EXPECT(until([&] { return list.games().size() == 1; }));
    test("/test/cut", "x");
    EXPECT(until([&] { return list.state() == State::polling; }));
    test("/test/sql", "update " + rooms + " set listed = false");
    EXPECT(until([&] { return list.state() == State::live && list.games().empty(); }, 8000));

    Json code;
    EXPECT(goc::net::parse_json(test("/test/sql", "select opengangsters_private.create_invite('" + id + "') c"), code) && !code.items.empty());
    list.find_code(code.items.empty() ? "" : code.items[0]["c"].text);
    EXPECT(until([&] { return list.code_state() != CodeState::asking; }) && list.code_state() == CodeState::open && list.code_game().players == 3);
    test("/test/sql", "select opengangsters_private.revoke_invites('" + id + "')");
    list.find_code(code.items.empty() ? "" : code.items[0]["c"].text);
    EXPECT(until([&] { return list.code_state() != CodeState::asking; }) && list.code_state() == CodeState::expired);
    // Leaving with everything open, again and again.
    for (int i = 0; i < 20; ++i) {
        list.browse(false);
        list.browse(true);
        until([] { return false; }, i * 5);
    }
    // Nobody at the address.
    const auto nobody = goc::net::make_web({"127.0.0.1", 9, false}, "OpenGangsters-test");
    nobody->request(5, {"/", {}, {}});
    got.clear();
    EXPECT(until([&] { nobody->poll(got); return !got.empty(); }, 9000) && got[0].status == 0 && got[0].id == 5);
}
