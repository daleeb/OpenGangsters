// The Multiplayer page and the lobby, driven by clicks over the pretend network; and finding
// games on the local network, over real sockets on this PC alone.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/menu_catalog.h"
#include "game/mods.h"
#include "game/mp/mp_front.h"
#include "game/page_transitions.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/match_panel.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "game/ui/screen.h"
#include "game/ui/status_plate.h"
#include "game/ui/fb_rgba.h"
#include "game/ui/ui_cues.h"
#include "game/update_check.h"
#include "game/world_queries.h"
#include "net/auth.h"
#include "net/json.h"
#include "net/lan_discovery.h"
#include "net/memory_transport.h"
#include "net/web.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"
#include "util/png.h"

using namespace goc::game;
using goc::game::mp::MpFront;
using goc::game::mp::MpGame;
using goc::game::mp::SeatKind;
using goc::net::LanGame;
using Phase = MpGame::Phase;
namespace fs = std::filesystem;
namespace id = goc::game::ui::menu_id;

namespace {

struct Quiet final : ui::UiCues {
    int invalid = 0;
    void play(ui::UiCue c) override { invalid += c == ui::UiCue::Invalid; }
};

goc::platform::AudioSystem& audio() {
    static goc::platform::AudioSystem a;
    return a;
}

bool have_game = false;
AppAssets& shared_assets(const goc::platform::Vfs& vfs) {
    static AppAssets a;
    static const bool ok = a.load(vfs);
    have_game = ok;
    return a;
}
// The lobby's pages work without the game's files; its cities and a match do not.
#define NEED_CITIES() \
    if (!have_game) { std::printf("  (no install - the rest is skipped)\n"); return; }

// A lobby server that answers at once and has no live updates (test_online_list.cpp has those).
struct Internet {
    std::string list = "[]", code = "[]";
    bool hold_replies = false;
    long status = 200;
    int asked = 0;

    // Hosting and joining, as lobby/migrations/0003 does it, for one game and its guests.
    struct Room {
        std::string name, build, map, code;
        int players = 1, seats = 4;
        bool listed = false, locked = false, started = false, there = false;
    } room;
    struct Post { int id; std::string to, from, data; };
    std::vector<Post> post;
    int guests = 0, tickets = 0, codes = 0;
    std::string log;                                          // everything that was ever sent here
    void show() {
        const std::string row = "{\"room_id\":\"" + kRoom + "\",\"name\":\"" + room.name + "\",\"map\":\"" + room.map + "\",\"build\":\"" +
                                room.build + "\",\"players\":" + std::to_string(room.players) + ",\"seats\":" + std::to_string(room.seats) +
                                ",\"planning_seconds\":0,\"joinable\":" + (room.players < room.seats ? "true" : "false") + ",\"locked\":" +
                                (room.locked ? "true" : "false") + ",\"revision\":1}";
        list = room.there && room.listed && !room.started ? "[" + row + "]" : "[]";
        code = room.there && !room.code.empty() ? "[{\"status\":\"open\"," + row.substr(1) + "]" : "[{\"status\":\"unknown\"}]";
    }
    std::string mail(const goc::net::Json& b, const std::string& me) {
        for (const auto& s : b["send"].items) post.push_back({static_cast<int>(post.size()) + 1, s["to"].text.empty() ? "host" : s["to"].text, me, s["data"].text});
        std::string out;
        for (const Post& p : post)
            if (p.to == me && p.id > std::atoi(b["after"].text.c_str()))
                out += (out.empty() ? "" : ",") + std::string("{\"id\":") + std::to_string(p.id) + ",\"from\":\"" + p.from + "\",\"data\":\"" + p.data + "\"}";
        return ",\"signals\":[" + out + "]";
    }
    std::string lobby(const std::string& body) {
        goc::net::Json b;
        log += body;
        if (!goc::net::parse_json(body, b)) return "{\"status\":\"bad\"}";
        const std::string a = b["action"].text;
        const auto facts = [&](const goc::net::Json& f) {
            if (!f["map"].text.empty()) room.map = f["map"].text;
            if (f["players"].is(goc::net::Json::Kind::number)) room.players = static_cast<int>(f["players"].integer());
            if (f["listed"].is(goc::net::Json::Kind::boolean)) room.listed = f["listed"].truth();
            if (f["locked"].is(goc::net::Json::Kind::boolean)) room.locked = f["locked"].truth();
            if (f["started"].is(goc::net::Json::Kind::boolean)) room.started = f["started"].truth();
        };
        std::string answer = "{\"status\":\"ok\"";
        if (a == "open") {
            room = {};
            room.there = true;
            room.name = b["name"].text;
            room.build = b["build"].text;
            facts(b);
            answer += ",\"room\":\"" + kRoom + "\",\"token\":\"" + std::string(64, 'a') + "\"";
        } else if (a == "close") {
            room = {};
        } else if (a == "join") {
            const bool by_code = !b["code"].text.empty();
            if (!room.there || (by_code ? b["code"].text != room.code : !room.listed)) return "{\"status\":\"unknown\"}";
            if (!b["back"].truth() && room.started) return "{\"status\":\"started\"}";
            if (!b["back"].truth() && room.players >= room.seats) return "{\"status\":\"full\"}";
            ++tickets;
            const std::string n = std::to_string(++guests);
            answer += ",\"room\":\"" + kRoom + "\",\"guest\":\"g" + n + "\",\"ticket\":\"" + std::string(63, 'b') + n + "\"";
        } else if (a == "guest") {
            answer += mail(b, "g" + b["ticket"].text.substr(63));
        } else {
            if (!room.there) return "{\"status\":\"unknown\"}";
            facts(b["set"]);
            if (b["code"].text == "none") room.code.clear();
            if (b["code"].text == "new") {
                room.code = "ABCDEFGH1" + std::to_string(++codes);
                answer += ",\"code\":\"" + room.code + "\"";
            }
            answer += mail(b, "host");
        }
        show();
        return answer + "}";
    }
    static inline const std::string kRoom = "00000001-0000-4000-8000-000000000000";
};
class InternetWeb final : public goc::net::Web {
public:
    explicit InternetWeb(Internet& i) : i_(i) {}
    void request(int rid, goc::net::WebRequest r) override {
        ++i_.asked;
        const bool ours = r.path == "/functions/v1/lobby";
        out_.push_back({goc::net::WebEvent::Kind::reply, rid, i_.status,
                        ours ? i_.lobby(r.body) : r.body.empty() ? i_.list : i_.code});
    }
    void open_socket(int sid, std::string) override { out_.push_back({goc::net::WebEvent::Kind::socket_closed, sid, 0, {}}); }
    void send_text(std::string) override {}
    void close_socket() override {}
    void poll(std::vector<goc::net::WebEvent>& out) override {
        if (i_.hold_replies) return;
        out.insert(out.end(), out_.begin(), out_.end());
        out_.clear();
    }

private:
    Internet& i_;
    std::vector<goc::net::WebEvent> out_;
};

struct Lan {
    Internet internet;
    std::shared_ptr<goc::net::MemoryNet> net = std::make_shared<goc::net::MemoryNet>();
    std::uint16_t lan_port;
    Lan() {
        // A port of this test's own: other tests, and a real game, may run beside it.
        static std::uint16_t next = 0;
        lan_port = static_cast<std::uint16_t>(
            32100 + (std::chrono::steady_clock::now().time_since_epoch().count() / 1000 % 20000) + next++);
        forget();
    }
    ~Lan() { forget(); }
    // The settings of this test's PCs. What another test chose, the last city for one, is not theirs.
    static fs::path ini() { return goctest::temp_fixture_dir("goc_mp15_lobby").string() + ".ini"; }
    static void forget() {
        std::error_code ec;
        fs::remove(ini(), ec);
    }
};

// One PC sitting at the menu, and the app's part of a frame.
struct Pc {
    Lan& lan;
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    AppAssets& assets = shared_assets(vfs);
    AppConfig cfg;
    Settings settings{Lan::ini()};
    goc::core::World world;
    SimCommands cmd{world};
    AppContext ctx{cfg, vfs, assets, settings, world, world, cmd};
    Session session{ctx};
    Quiet cues;
    MenuCatalog catalog{vfs, "Scene1"};
    PageTransitions transitions;
    DisplayModes display;
    std::vector<HofRecord> hof;
    int hof_highlight = -1;
    ui::MenuScreen menu{ctx, catalog, transitions, display, audio(), cues, hof, hof_highlight};
    MpFront front;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    std::string notice;

    explicit Pc(Lan& l, const char* first, const char* last)
        : lan(l), front({true, goc::net::kDefaultPort, l.lan_port,
                         [&l] { return std::make_unique<goc::net::MemoryTransport>(l.net); },
                         [this] { return mp::local_compat(vfs); },
                         [&l] { return std::make_unique<InternetWeb>(l.internet); }, "test"}) {
        cfg.game_root = GOC_GAME_ROOT;
        menu.attach_multiplayer(front);
        menu.state.first = first;
        menu.state.last = last;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    }
    void frame(goc::platform::InputFrame in = {}) {
        transitions.tick(1.0 / 60.0);
        if (transitions.at_black()) {
            if (auto swap = transitions.take_pending()) swap();
            transitions.begin_in(5, 0);
        }
        transitions.filter_input(in);
        front.update(lan.net->now_ms);
        if (auto n = front.take_notice(); !n.empty()) notice = n;
        if (front.game())
            if (auto s = front.game()->take_setup()) {
                std::string why;
                if (session.start_match(*s, front.game()->seat(), why)) front.game()->city_built(world, cmd);
                else front.game()->city_failed(why);
            }
        FrameContext fc{fb, cam, 2, sel};
        menu.tick(1.0 / 60.0);
        menu.layout(fc);
        menu.update(fc, in);
    }
    const ui::MenuWidget* widget(int wid) const {
        for (const auto& w : menu.items())
            if (w.id == wid) return &w;
        return nullptr;
    }
    bool live(int wid) const { return widget(wid) && widget(wid)->enabled; }
    MenuPage page() const { return menu.state.page; }
    const mp::Lobby& lobby() { return front.game()->lobby(); }
};

void pass(Lan& lan, std::vector<Pc*> pcs, int frames) {
    for (int i = 0; i < frames; ++i) {
        lan.net->advance(16);
        for (Pc* p : pcs) p->frame();
    }
}
template <class F> bool until(Lan& lan, std::vector<Pc*> pcs, F done, int frames = 400) {
    for (int i = 0; i < frames; ++i) {
        pass(lan, pcs, 1);
        if (done()) return true;
        // Real sockets carry the search for games: give them real time.
        if (i % 4 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
bool click(Lan& lan, Pc& p, std::vector<Pc*> all, int wid) {
    if (!until(lan, all, [&] { return !p.transitions.active(); }) || !p.live(wid)) return false;
    goc::platform::InputFrame in;
    const ui::WidgetRect r = p.widget(wid)->rect;
    in.clicked = true;
    in.click_x = in.mouse_x = static_cast<float>(r.x) + static_cast<float>(r.w) / 2;
    in.click_y = in.mouse_y = static_cast<float>(r.y) + static_cast<float>(r.h) / 2;
    p.frame(in);
    pass(lan, all, 8);
    return until(lan, all, [&] { return !p.transitions.active(); });
}

// Both on the same lobby, the guest through the list of found games.
bool meet(Lan& lan, Pc& host, Pc& guest) {
    const std::vector<Pc*> all{&host, &guest};
    pass(lan, all, 1);
    return click(lan, host, all, id::kIdMultiplayer) && host.page() == MenuPage::Multiplayer &&
           click(lan, host, all, id::kIdMpHost) &&
           until(lan, all, [&] { return host.page() == MenuPage::Lobby; }) &&
           click(lan, guest, all, id::kIdMultiplayer) &&
           until(lan, all, [&] { return guest.live(id::kIdListBase); }) &&
           click(lan, guest, all, id::kIdListBase) && click(lan, guest, all, id::kIdPagePrimary) &&
           until(lan, all, [&] { return guest.page() == MenuPage::Lobby && guest.front.phase() == Phase::lobby; });
}


// Somebody did not come back and the match stands still: closing the question must not lose it.
GOC_TEST(mp15_19_the_question_about_a_missing_player_cannot_be_lost) {
    using goc::game::ui::LeaveBox;
    LeaveBox box;
    const auto esc = [&] {
        goc::platform::InputFrame in;
        in.escape = true;
        return box.input(in, 1024, 768);
    };
    box.open_missing("Bo");
    EXPECT(box.missing() && esc() == LeaveBox::Choice::wait && !box.active() && !box.missing());
    box.open(true, false);
    EXPECT(!box.missing() && esc() == LeaveBox::Choice::none && !box.active());
    box.open_missing("Bo");
    const auto r = box.row_rect(1, 1024, 768);
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = static_cast<float>(r.x + 4);
    in.click_y = static_cast<float>(r.y + 4);
    EXPECT(box.input(in, 1024, 768) == LeaveBox::Choice::go_on && !box.active());
}

// A long match message is broken at a word, so the plate never cuts it off.
GOC_TEST(mp15_19_a_long_notice_takes_two_lines) {
    using goc::game::ui::plate_lines;
    EXPECT(plate_lines("Louie is back.") == "Louie is back.");
    EXPECT(plate_lines("Your gang is beaten.\nYou can watch the others play, or quit.") ==
           "Your gang is beaten.\nYou can watch the others play, or quit.");
    const std::string name(24, 'W');   // the longest there is
    EXPECT(plate_lines(name + " has lost the connection.") == name + " has lost the connection.");
    for (const std::string& t : {name + "'s city came out different from the host's, so the match cannot start.",
                                 "Waiting for " + name + ", " + name + ", " + name + ".",
                                 std::string("The connection to the host was lost.\nYou can open it again: Saved Matches, week 100.")}) {
        const std::string p = plate_lines(t);
        const std::size_t nl = p.find('\n');
        EXPECT(nl != std::string::npos && nl <= 52 && p.size() - nl - 1 <= 52);
        EXPECT(p.size() == t.size());
    }
}

}  // namespace

GOC_TEST(mp15_07_search_packets_are_checked) {
    using namespace goc::net;
    std::uint32_t q = 0;
    EXPECT(read_lan_question(lan_question(77), q) && q == 77);
    LanGame g;
    g.id = 0x1122334455667788ull;
    g.name = std::string(80, 'n');
    g.city = "ZIG\x01 ZAG";
    g.version = "1.5";
    g.players = 2;
    g.seats = 4;
    const auto a = lan_answer(5, g, 31998);
    LanGame o;
    std::uint16_t port = 0;
    EXPECT(read_lan_answer(a, 5, o, port));
    EXPECT(o.id == g.id && port == 31998 && o.players == 2 && o.seats == 4 && !o.started);
    EXPECT(o.name == std::string(40, 'n') && o.city == "ZIG ZAG" && o.version == "1.5");
    EXPECT(!read_lan_answer(a, 6, o, port));   // an answer to somebody else's question
    // Cut short, too long or bent anywhere in the head: refused or read within bounds, never past it.
    for (std::size_t n = 0; n < a.size(); ++n)
        EXPECT(!read_lan_answer(std::vector<std::uint8_t>(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(n)), 5, o, port));
    auto longer = a;
    longer.push_back(0);
    EXPECT(!read_lan_answer(longer, 5, o, port));
    for (std::size_t i = 0; i < a.size(); ++i)
        for (int v = 0; v < 256; ++v) {
            auto b = a;
            b[i] = static_cast<std::uint8_t>(v);
            if (read_lan_answer(b, 5, o, port)) EXPECT(o.name.size() <= 40 && o.players <= o.seats && port != 0);
        }
    EXPECT(lan_private_address(0xC0A80105u) && lan_private_address(0x7F000001u) && lan_private_address(0x0A000001u));
    EXPECT(!lan_private_address(0x08080808u) && !lan_private_address(0xAC200001u));
}

GOC_TEST(mp15_07_a_host_is_found_on_this_pc_and_forgotten_when_it_closes) {
    Lan ports;
    goc::net::LanBeacon beacon;
    goc::net::LanFinder finder;
    EXPECT(beacon.open(true, ports.lan_port));
    goc::net::LanBeacon second;
    EXPECT(!second.open(true, ports.lan_port));
    LanGame g;
    g.id = 9;
    g.name = "Friday night";
    g.players = 1;
    g.seats = 4;
    beacon.set(g, 31998);
    EXPECT(finder.open(true, ports.lan_port));
    std::uint64_t t = 1;
    const auto run = [&](int steps) {
        for (int i = 0; i < steps; ++i) {
            t += 50;
            finder.update(t);
            beacon.update(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    run(60);
    EXPECT_EQ(finder.games().size(), 1u);
    EXPECT(finder.games()[0].address == "127.0.0.1:31998" && finder.games()[0].name == "Friday night");
    beacon.close();
    run(100);
    EXPECT(finder.games().empty());
}

GOC_TEST(mp15_07_a_flood_of_questions_gets_a_bounded_answer) {
    Lan ports;
    goc::net::LanBeacon beacon;
    EXPECT(beacon.open(true, ports.lan_port));
    beacon.set({}, 31998);
    goc::net::LanSocket s;
    EXPECT(s.open(0, true));
    beacon.update(1000);
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    std::vector<std::uint8_t> b;
    int answers = 0;
    for (int round = 0; round < 10; ++round) {
        for (int i = 0; i < 50; ++i) s.send(0x7F000001u, ports.lan_port, goc::net::lan_question(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        beacon.update(1000);   // no time passes for the beacon
        while (s.receive(ip, port, b)) ++answers;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    while (s.receive(ip, port, b)) ++answers;
    EXPECT(answers > 0 && answers <= 20);
}

GOC_TEST(mp15_07_two_players_meet_and_start_from_the_menu) {
    Lan lan;
    Pc host(lan, "Anna", "Hart"), guest(lan, "Bert", "Stone");
    const std::vector<Pc*> all{&host, &guest};
    EXPECT(meet(lan, host, guest));
    EXPECT_EQ(guest.lobby().seats.size(), 4u);
    EXPECT(guest.lobby().seats[0].name == "Anna Hart" && guest.lobby().seats[1].name == "Bert Stone");
    // The same favourite colour: the guest got another, and the host's is not on offer.
    EXPECT(guest.lobby().seats[0].colour != guest.lobby().seats[1].colour);
    EXPECT(!guest.live(id::kIdMpColour0 + guest.lobby().seats[0].colour));
    EXPECT(click(lan, guest, all, id::kIdMpColour0 + 3));
    EXPECT_EQ(host.lobby().seats[1].colour, 3);
    // Only the host has the settings.
    EXPECT(host.live(id::kIdMpEcoNext) && !guest.widget(id::kIdMpEcoNext) && !guest.widget(id::kIdMpSeat0 + 2));

    EXPECT(!host.live(id::kIdPagePrimary));       // the guest is not ready
    EXPECT(click(lan, guest, all, id::kIdPagePrimary));
    EXPECT(host.live(id::kIdPagePrimary));
    NEED_CITIES();
    // Every setting the host turns takes the readiness back.
    for (const int w : std::vector<int>{id::kIdMpEcoNext, id::kIdMpAiPrev, id::kIdMpGoalNext, id::kIdMpSeat0 + 2, id::kIdMpCityNext}) {
        const mp::Lobby before = guest.lobby();
        if (!guest.front.game()->ready()) EXPECT(click(lan, guest, all, id::kIdPagePrimary));
        EXPECT(guest.front.game()->ready());
        EXPECT(click(lan, host, all, w));
        EXPECT(!guest.front.game()->ready() && !host.live(id::kIdPagePrimary));
        EXPECT(guest.lobby().rules_revision != before.rules_revision);
        EXPECT(guest.lobby().rules == host.lobby().rules);
    }
    EXPECT(guest.lobby().seats[2].kind == SeatKind::ai);
    // One step past "New city": the original's first multiplayer city, whose economy is its own.
    EXPECT(guest.lobby().rules.city == "mp:Scene1" && guest.lobby().rules.city_name == "A WALK IN THE PARK");
    EXPECT(!host.live(id::kIdMpEcoNext) && !host.live(id::kIdMpGoalNext) && host.live(id::kIdMpCityPrev));

    EXPECT(click(lan, guest, all, id::kIdPagePrimary));
    EXPECT(click(lan, host, all, id::kIdPagePrimary));
    EXPECT(until(lan, all, [&] { return host.front.match() && guest.front.match(); }));
    EXPECT(host.world.local_gang() == 0 && guest.world.local_gang() == 1);
    EXPECT(host.world.planning() && guest.world.planning());
    EXPECT_EQ(host.world.gangs()[1].colour_index, 3);

    // The host goes: the guest is told. A single-player game afterwards is one again.
    host.front.leave();
    EXPECT(until(lan, all, [&] { return !guest.front.match(); }));
    EXPECT(!guest.notice.empty());
    EXPECT(guest.session.start_pick("Scene1", 1, 1, "L. Drake").started);
    EXPECT(!guest.world.multiplayer() && guest.world.local_gang() == 0);
}

GOC_TEST(mp15_07_leaving_and_being_removed_lead_back) {
    Lan lan;
    Pc host(lan, "Anna", "Hart"), guest(lan, "Bert", "Stone");
    const std::vector<Pc*> all{&host, &guest};
    EXPECT(meet(lan, host, guest));
    EXPECT(click(lan, host, all, id::kIdMpSeat0 + 1));   // Remove
    EXPECT(until(lan, all, [&] { return guest.page() == MenuPage::Multiplayer; }));
    EXPECT(guest.notice.find("removed") != std::string::npos);
    EXPECT(host.lobby().seats[1].kind == SeatKind::open);
    // By address this time, and out again by his own choice.
    EXPECT(until(lan, all, [&] { return !guest.transitions.active(); }));
    guest.menu.state.mp_address = "192.168.1.5";         // our own port when none is given
    EXPECT(click(lan, guest, all, id::kIdMpJoinAddress));
    EXPECT(until(lan, all, [&] { return guest.page() == MenuPage::Lobby; }));
    EXPECT(click(lan, guest, all, id::kIdPageCancel));
    EXPECT(guest.page() == MenuPage::Multiplayer && guest.front.phase() == Phase::idle);
    EXPECT(until(lan, all, [&] { return host.lobby().seats[1].kind == SeatKind::open; }));
    // The host closes the lobby; the way back to the main page.
    EXPECT(click(lan, host, all, id::kIdPageCancel));
    EXPECT(host.page() == MenuPage::Multiplayer && host.front.phase() == Phase::idle);
    EXPECT(click(lan, host, all, id::kIdPageCancel));
    EXPECT(host.page() == MenuPage::Main);
}

GOC_TEST(mp15_07_a_join_can_be_cancelled_and_a_dead_address_says_so) {
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&p};
    pass(lan, all, 1);
    EXPECT(click(lan, p, all, id::kIdMultiplayer));
    EXPECT(!p.live(id::kIdMpJoinAddress));               // nothing typed yet
    // Typed into the field: digits, dots and a colon only.
    EXPECT(click(lan, p, all, id::kIdEditMpAddress));
    goc::platform::InputFrame in;
    in.text = "10.0.0.9 xyz:4";
    p.frame(in);
    EXPECT(p.menu.state.mp_address == "10.0.0.9:4");
    EXPECT(p.front.game() == nullptr);                   // no network before it is asked for
    EXPECT(click(lan, p, all, id::kIdMpJoinAddress));
    EXPECT(p.front.phase() == Phase::joining && !p.live(id::kIdMpHost));
    EXPECT(click(lan, p, all, id::kIdPageCancel));
    EXPECT(p.front.phase() == Phase::idle && p.page() == MenuPage::Multiplayer && p.live(id::kIdMpHost));
    EXPECT(click(lan, p, all, id::kIdMpJoinAddress));
    EXPECT(until(lan, all, [&] { return !p.notice.empty(); }, 2000));
    EXPECT(p.front.phase() == Phase::idle && p.page() == MenuPage::Multiplayer);
}

// The original's ten multiplayer cities, from its own list, open for every seat. The four gangs start
// with the same money; six cities also give nobody a lieutenant, so an empty gang page is the city's.
GOC_TEST(mp15_07_the_original_multiplayer_cities_open_for_every_seat) {
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    NEED_CITIES();
    EXPECT_EQ(p.catalog.mp_entries.size(), 10u);
    int without_lieutenants = 0;
    for (const auto& e : p.catalog.mp_entries) {
        EXPECT(p.session.start_pick("mp:" + e, 1, 1, "").started);
        EXPECT(p.world.set_human_gangs(15) && p.world.gangs().size() >= 4);
        std::size_t tabs = 0;
        for (int g = 0; g < 4; ++g) {
            p.world.set_local_gang(g);
            const auto& gang = p.world.gangs()[static_cast<std::size_t>(g)];
            EXPECT(gang.hq_col >= 0 && gang.cash == p.world.gangs()[0].cash);
            tabs += gang_roster(p.world).size();
        }
        without_lieutenants += tabs == 0;
    }
    EXPECT_EQ(without_lieutenants, 6);
}

GOC_TEST(mp15_09_the_internet_games_page) {
    Lan lan;
    Internet& net = lan.internet;
    const std::string mine = update_check::built_in_version();
    const auto game = [&](int n, const std::string& name, const std::string& city, const std::string& build, int players, bool locked) {
        return "{\"room_id\":\"0000000" + std::to_string(n) + "-0000-4000-8000-000000000000\",\"name\":\"" + name + "\",\"map\":\"" + city +
               "\",\"build\":\"" + build + "\",\"players\":" + std::to_string(players) + ",\"seats\":4,\"planning_seconds\":120,\"joinable\":" +
               (players < 4 ? "true" : "false") + ",\"locked\":" + (locked ? "true" : "false") + ",\"revision\":1}";
    };
    const std::string a = game(1, "Anna", "ZIG ZAG", mine, 2, true), b = game(2, "Bert", "New city", mine, 4, false),
                      c = game(3, "Carl", "ZIG ZAG", "0.1", 1, false), d = game(4, "Dora", "New city", mine, 1, false);
    net.list = "[" + b + "," + c + "," + d + "," + a + "]";
    Pc pc(lan, "Ann", "Host");
    const std::vector<Pc*> all{&pc};
    pass(lan, all, 1);
    EXPECT(click(lan, pc, all, id::kIdMultiplayer) && pc.live(id::kIdMpInternet));
    pass(lan, all, 100);
    EXPECT(net.asked == 0);                                         // the Multiplayer page alone contacts nobody
    EXPECT(click(lan, pc, all, id::kIdMpInternet) && pc.page() == MenuPage::Online && net.asked == 1);
    const auto names = [&] {
        std::string s;
        for (const auto& w : pc.menu.items())
            if (w.text_row) s += w.label + " ";
        return s;
    };
    EXPECT(names() == "Anna Dora Bert Carl ");                       // those one can join first
    EXPECT(pc.widget(id::kIdListBase)->cells.size() == 6 && pc.widget(id::kIdListBase + 1)->cells.size() == 5);   // the padlock
    EXPECT(!pc.live(id::kIdPagePrimary));
    EXPECT(click(lan, pc, all, id::kIdListBase + 2) && !pc.live(id::kIdPagePrimary));      // full
    EXPECT(click(lan, pc, all, id::kIdListBase + 3) && !pc.live(id::kIdPagePrimary));      // another version
    EXPECT(click(lan, pc, all, id::kIdListBase + 1) && pc.live(id::kIdPagePrimary));

    EXPECT(click(lan, pc, all, id::kIdMpNoPassword) && names() == "Dora Bert Carl ");
    EXPECT(pc.menu.state.sel == 0);                                  // the chosen game, not the chosen line
    EXPECT(click(lan, pc, all, id::kIdMpOnlyMine) && names() == "Dora Bert ");
    EXPECT(click(lan, pc, all, id::kIdMpOnlyOpen) && names() == "Dora ");
    EXPECT(click(lan, pc, all, id::kIdMpNoPassword) && click(lan, pc, all, id::kIdMpOnlyMine) && click(lan, pc, all, id::kIdMpOnlyOpen));
    const auto type = [&](int field, const char* text) {
        EXPECT(click(lan, pc, all, field));
        goc::platform::InputFrame in;
        in.text = text;
        pc.frame(in);
        pass(lan, all, 2);
    };
    type(id::kIdEditSearch, "zig");
    EXPECT(names() == "Anna Carl " && pc.menu.state.sel == -1 && pc.live(id::kIdPagePrimary));
    pc.menu.state.mp_filter.search.clear();

    net.list = "[" + b + "]";                                        // a manual refresh
    EXPECT(click(lan, pc, all, id::kIdMpRefresh) && until(lan, all, [&] { return names() == "Bert "; }));
    EXPECT(!pc.live(id::kIdPagePrimary));                            // the chosen game is gone
    net.list = "[";
    for (int i = 0; i < 9; ++i) net.list += game(i, "Game " + std::to_string(i), "X", mine, 1, false) + ",";
    for (int i = 0; i < 9; ++i) net.list += "{\"room_id\":\"1" + game(i, "More " + std::to_string(i), "X", mine, 1, false).substr(13) + (i < 8 ? "," : "]");
    pass(lan, all, 200);
    EXPECT(click(lan, pc, all, id::kIdMpRefresh) && until(lan, all, [&] { return pc.front.online().games().size() == 18; }));
    EXPECT(pc.live(id::kIdScrollDown) && !pc.live(id::kIdScrollUp));
    for (int i = 0; i < 8; ++i) EXPECT(click(lan, pc, all, id::kIdScrollDown));
    EXPECT(!pc.live(id::kIdScrollDown) && names().ends_with("More 8 "));

    // Join by Code.
    EXPECT(!pc.live(id::kIdMpFindCode));
    type(id::kIdEditCode, "abcde-fghjk_%");
    EXPECT(pc.menu.state.mp_code == "abcde-fghjk");
    using CodeState = mp::OnlineList::CodeState;
    for (const auto& [answer, want] : {std::pair{"open", CodeState::open}, {"full", CodeState::full}, {"started", CodeState::started},
                                       {"expired", CodeState::expired}, {"unknown", CodeState::unknown}}) {
        net.code = std::string("[{\"status\":\"") + answer + "\"," + a.substr(1) + "]";
        EXPECT(click(lan, pc, all, id::kIdMpFindCode) && pc.front.online().code_state() == want);
    }
    // Editing the code while waiting cancels the old lookup, even if that game is open.
    const auto before = net.log.size();
    net.code = "[{\"status\":\"open\"," + a.substr(1) + "]";
    net.hold_replies = true;
    EXPECT(click(lan, pc, all, id::kIdMpFindCode) && pc.front.online().code_state() == CodeState::asking);
    type(id::kIdEditCode, "X");
    net.hold_replies = false;
    pass(lan, all, 3);
    EXPECT(pc.front.online().code_state() == CodeState::none && pc.front.phase() == Phase::idle);
    EXPECT_EQ(net.log.size(), before);

    // The server is gone: the list stays for a while, and the page says so.
    net.status = 0;
    pass(lan, all, 200);
    EXPECT(click(lan, pc, all, id::kIdMpRefresh) && until(lan, all, [&] { return pc.front.online().state() == mp::OnlineList::State::offline; }));
    EXPECT(pc.front.online().games().size() == 18);

    net.status = 200;
    net.hold_replies = true;
    pc.menu.state.mp_code = "abcde-fghjk";
    EXPECT(click(lan, pc, all, id::kIdMpFindCode) && pc.front.online().code_state() == CodeState::asking);
    EXPECT(click(lan, pc, all, id::kIdPageCancel) && pc.page() == MenuPage::Multiplayer);
    net.hold_replies = false;
    const int asked = net.asked;
    pass(lan, all, 3000);
    EXPECT(net.asked == asked && pc.front.online().code_state() == CodeState::none);
}

// Hosting for the internet, and coming in from the list, with a code, and with a password.
GOC_TEST(mp15_10_hosting_and_joining_through_the_internet_pages) {
    Lan lan;
    Internet& net = lan.internet;
    Pc h(lan, "Anna", "Hart"), g(lan, "Bert", "Stone"), third(lan, "Carl", "Reed");
    const std::vector<Pc*> all{&h, &g, &third};
    using Reach = MpFront::Reach;
    const auto type = [&](Pc& p, int field, const char* text) {
        EXPECT(click(lan, p, all, field));
        goc::platform::InputFrame in;
        in.text = text;
        p.frame(in);
        pass(lan, all, 2);
    };
    const auto to_online = [&](Pc& p) {
        return click(lan, p, all, id::kIdMultiplayer) && click(lan, p, all, id::kIdMpInternet) && p.page() == MenuPage::Online;
    };
    pass(lan, all, 1);
    EXPECT(click(lan, h, all, id::kIdMultiplayer) && click(lan, h, all, id::kIdMpHost) &&
           until(lan, all, [&] { return h.page() == MenuPage::Lobby; }));
    pass(lan, all, 300);
    EXPECT(net.asked == 0 && h.front.reach() == Reach::off);         // the internet hears of nothing by itself
    EXPECT(click(lan, h, all, id::kIdMpReach) && h.front.reach() == Reach::listed);
    EXPECT(until(lan, all, [&] { return net.room.there && net.room.listed; }));
    type(h, id::kIdEditMpPassword, "Speakeasy");
    EXPECT(click(lan, h, all, id::kIdEditMpChat) && until(lan, all, [&] { return net.room.locked; }));

    // From the list; the host asks for the password.
    EXPECT(to_online(g) && until(lan, all, [&] { return g.live(id::kIdListBase); }));
    EXPECT(click(lan, g, all, id::kIdListBase) && click(lan, g, all, id::kIdPagePrimary));
    EXPECT(until(lan, all, [&] { return g.live(id::kIdEditMpAsk); }, 1500));
    EXPECT(g.front.phase() == Phase::idle);
    type(g, id::kIdEditMpAsk, "speakeasy");
    EXPECT(click(lan, g, all, id::kIdPagePrimary) && until(lan, all, [&] { return g.live(id::kIdEditMpAsk); }, 1500));
    // A build without multiplayer has no cryptography, so no password is ever right there.
    std::uint8_t probe[1];
    if (!goc::net::random_bytes(probe)) { std::printf("  (no cryptography - the rest is skipped)\n"); return; }
    type(g, id::kIdEditMpAsk, "Speakeasy");
    EXPECT(click(lan, g, all, id::kIdPagePrimary) && until(lan, all, [&] { return g.page() == MenuPage::Lobby; }, 1500));
    EXPECT(until(lan, all, [&] { return net.room.players == 2; }) && net.tickets == 3);
    EXPECT(net.log.find("peakeasy") == std::string::npos);           // the lobby never hears the password

    // By code: no line in the list, and only the newest code opens.
    EXPECT(click(lan, h, all, id::kIdMpReach) && h.front.reach() == Reach::by_code);
    EXPECT(until(lan, all, [&] { return !h.front.room().code().empty(); }) && !net.room.listed);
    const std::string old = h.front.room().code();
    EXPECT(click(lan, h, all, id::kIdMpNewCode) && until(lan, all, [&] { return h.front.room().code() != old && !h.front.room().code().empty(); }));
    type(h, id::kIdEditMpPassword, "\b");
    h.menu.state.mp_password.clear();
    EXPECT(click(lan, h, all, id::kIdEditMpChat) && until(lan, all, [&] { return !net.room.locked; }));
    EXPECT(to_online(third) && !third.live(id::kIdListBase));
    type(third, id::kIdEditCode, h.front.room().code().c_str());
    EXPECT(click(lan, third, all, id::kIdMpFindCode) && until(lan, all, [&] { return third.page() == MenuPage::Lobby; }, 1500));
    EXPECT(until(lan, all, [&] { return h.lobby().seats[2].name == "Carl Reed" && net.room.players == 3; }));

    // The lobby is down for a while. The players who are in notice nothing, and it is made good.
    net.status = 0;
    EXPECT(click(lan, h, all, id::kIdMpSeat0 + 3) && until(lan, all, [&] { return h.front.room().state() == mp::OnlineRoom::State::failing; }, 1500));
    pass(lan, all, 3000);
    EXPECT(g.page() == MenuPage::Lobby && third.page() == MenuPage::Lobby && third.lobby().seats[3].kind == SeatKind::ai);
    net.status = 200;
    EXPECT(until(lan, all, [&] { return h.front.room().state() == mp::OnlineRoom::State::open; }, 5000));

    // Off: the lobby forgets the game, and the players who are in stay.
    EXPECT(click(lan, h, all, id::kIdMpReach) && h.front.reach() == Reach::off && until(lan, all, [&] { return !net.room.there; }));
    pass(lan, all, 200);
    EXPECT(g.page() == MenuPage::Lobby && third.page() == MenuPage::Lobby);
    // And on again, then the host leaves: no line stays behind.
    EXPECT(click(lan, h, all, id::kIdMpReach) && until(lan, all, [&] { return net.room.there; }));
    EXPECT(click(lan, h, all, id::kIdPageCancel) && !net.room.there);
    EXPECT(until(lan, all, [&] { return g.page() == MenuPage::Multiplayer && third.page() == MenuPage::Multiplayer; }));
}

namespace {

// CG16_SHOTS=<folder> keeps a 640x480 picture of the screen, to look at what fits.
void picture(Pc& p, const std::string& name) {
    char dir[512]{};
    std::size_t len = 0;
    if (getenv_s(&len, dir, sizeof dir, "CG16_SHOTS") != 0 || len == 0) return;
    p.fb.px.assign(p.fb.px.size(), goc::assets::Rgba{0, 0, 0, 255});
    FrameContext fc{p.fb, p.cam, 2, p.sel};
    p.menu.draw(fc);
    const std::vector<std::uint8_t> rgba = ui::fb_to_rgba(p.fb, true);
    EXPECT(goc::util::write_png_rgba((fs::path(dir) / (name + ".png")).string(), p.fb.w, p.fb.h, rgba));
}

goc::core::CustomGame changed_game(bool every) {
    goc::core::CustomRules r;
    if (every)
        for (const goc::core::RuleDef& d : goc::core::rule_defs()) r.set(d.id, d.stock == d.hi ? d.lo : d.hi);
    else
        for (const auto& [rule, value] : {std::pair{goc::core::Rule::Money, 20000}, std::pair{goc::core::Rule::Police, 100},
                                          std::pair{goc::core::Rule::Gangs, 2}, std::pair{goc::core::Rule::Economy, 150}})
            r.set(rule, value);
    r.set_amount("Restaurant", 200);
    return {r, {}};
}

}  // namespace

// The lobby says that the game is custom, to host and guest alike, and lists what is changed;
// the lists of games mark it.
GOC_TEST(cg16_mp_the_lobby_shows_the_custom_game) {
    Lan lan;
    Pc host(lan, "Anna", "Hart"), guest(lan, "Bert", "Stone");
    const std::vector<Pc*> all{&host, &guest};
    NEED_CITIES();
    // What the settings page leaves in the menu's state is what gets hosted.
    host.menu.state.mp_custom = changed_game(false);
    pass(lan, all, 1);
    EXPECT(click(lan, host, all, id::kIdMultiplayer) && click(lan, host, all, id::kIdMpHost));
    EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    EXPECT(click(lan, guest, all, id::kIdMultiplayer));
    EXPECT(until(lan, all, [&] { return guest.live(id::kIdListBase) && !guest.front.games().empty(); }));
    if (guest.front.games().empty()) return;
    std::printf("  the list shows '%s'\n", guest.front.games()[0].city.c_str());
    EXPECT(guest.front.games()[0].city.ends_with(mp::kCustomMark));
    EXPECT(click(lan, guest, all, id::kIdListBase));
    picture(guest, "cg16_lan_list");
    EXPECT(click(lan, guest, all, id::kIdPagePrimary));
    EXPECT(until(lan, all, [&] { return guest.page() == MenuPage::Lobby && guest.front.phase() == Phase::lobby; }));

    EXPECT(guest.lobby().rules == host.lobby().rules && guest.lobby().rules.custom());
    EXPECT_EQ(mp::custom_lines(guest.lobby().rules).size(), 5u);
    EXPECT(host.live(id::kIdMpCustomChange) && !guest.widget(id::kIdMpCustomChange));
    EXPECT(host.live(id::kIdMpCustomView) && guest.live(id::kIdMpCustomView));
    // The settings decide these; the city is still the host's to choose.
    EXPECT(!host.live(id::kIdMpEcoNext) && !host.live(id::kIdMpAiNext) && !host.live(id::kIdMpGoalNext));
    EXPECT(host.live(id::kIdMpCityNext));
    picture(host, "cg16_lobby_host");
    picture(guest, "cg16_lobby_guest");

    // The internet list is told through the city's name.
    EXPECT(click(lan, host, all, id::kIdMpReach));
    EXPECT(until(lan, all, [&] { return lan.internet.room.there && !lan.internet.room.map.empty(); }));
    std::printf("  the internet lobby is told '%s'\n", lan.internet.room.map.c_str());
    EXPECT(lan.internet.room.map.ends_with(mp::kCustomMark));

    // A change takes the guest's readiness back, like every other setting; a long mod name is cut.
    EXPECT(click(lan, guest, all, id::kIdPagePrimary) && guest.front.game()->ready());
    goc::core::CustomGame every = changed_game(true);
    every.files = {{"Hoods.txt", "1\r\n"}};
    EXPECT(host.menu.mp_set_custom(every, "A mod with a rather long name that goes on and on"));
    EXPECT(until(lan, all, [&] { return guest.lobby().rules == host.lobby().rules; }));
    EXPECT(!guest.front.game()->ready());
    picture(host, "cg16_lobby_host_mod");

    // The guest's list: every line of it, over as many pages as it takes.
    const std::vector<std::string> lines = mp::custom_lines(guest.lobby().rules);
    EXPECT_EQ(lines.size(), goc::core::rule_defs().size() + 1);
    EXPECT(click(lan, guest, all, id::kIdMpCustomView) && guest.live(id::kIdMpCustomClose));
    EXPECT(!guest.widget(id::kIdMpColour0) && guest.live(id::kIdPageCancel));
    picture(guest, "cg16_view_1");
    if (lines.size() > 40) {
        EXPECT(click(lan, guest, all, id::kIdMpCustomMore));
        picture(guest, "cg16_view_2");
    }
    EXPECT(click(lan, guest, all, id::kIdMpCustomClose) && guest.live(id::kIdPagePrimary));
    // Every line is read whole at 640x480.
    if (const auto* font = guest.assets.ui_font ? &*guest.assets.ui_font : nullptr) {
        int widest = 0;
        std::string longest;
        for (const std::string& line : lines)
            if (font->text_width(line, 1.0f) > widest) widest = font->text_width(line, 1.0f), longest = line;
        std::printf("  widest line %d of 264 px: %s\n", widest, longest.c_str());
        EXPECT(widest <= 264);
    }

    // More than a match can carry is refused and nothing changes.
    goc::core::CustomGame huge = every;
    huge.files = {{"Hoods.txt", std::string(mp::kMaxModFileBytes + 1, 'x')}};
    const mp::MatchRules before = host.lobby().rules;
    const int invalid = host.cues.invalid;
    EXPECT(!host.menu.mp_set_custom(huge, "Huge"));
    EXPECT(host.lobby().rules == before && host.cues.invalid == invalid + 1);

    // Nothing changed is a normal match again.
    EXPECT(host.menu.mp_set_custom(goc::core::CustomGame{}, ""));
    EXPECT(until(lan, all, [&] { return !guest.lobby().rules.custom(); }));
    EXPECT(!host.widget(id::kIdMpCustomView) && !guest.widget(id::kIdMpCustomView) && !host.menu.state.mp_custom);
    picture(host, "cg16_lobby_normal");
}

// The page opens with what the lobby has: the host's Game Options, and what he has chosen in it since.
GOC_TEST(cg16_mp_the_page_starts_from_the_lobbys_choices) {
    Lan lan;
    Pc host(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&host};
    NEED_CITIES();
    using goc::core::Rule;
    using goc::core::RulePage;
    ui::MenuState& m = host.menu.state;
    m.opt_fix_bugs = true;
    m.money = 9000;
    m.hoods = 8;
    m.businesses = 4;
    m.economy = 1;
    m.opponents = 2;
    m.gametype = 1;
    m.sg_territory = 230;
    m.sg_wealth = 250000;
    m.sg_power = 60;
    pass(lan, all, 1);
    EXPECT(click(lan, host, all, id::kIdMultiplayer) && click(lan, host, all, id::kIdMpHost));
    EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    EXPECT(click(lan, host, all, id::kIdMpEcoNext));   // and in the lobby: a strong economy
    EXPECT_EQ(host.lobby().rules.economy, 2);
    const auto open_page = [&] {
        EXPECT(click(lan, host, all, id::kIdMpCustomChange));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::CustomGame; }));
    };
    const auto leave_by = [&](int button) {
        EXPECT(click(lan, host, all, button));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    };
    const auto is = [&](Rule r, int value) { return host.menu.setup().rules.get(r) == value; };
    const auto as_chosen = [&] {
        return is(Rule::Economy, 120) && is(Rule::Attitude, 2) && is(Rule::Money, 9000) && is(Rule::Hoods, 8) &&
               is(Rule::Businesses, 4) && is(Rule::Goal, 1) && is(Rule::GoalBlocks, 230) && is(Rule::FixOriginalBugs, 1);
    };
    open_page();
    EXPECT(as_chosen());
    // Used as it is: still an ordinary match.
    const mp::MatchRules before = host.lobby().rules;
    leave_by(id::kIdPagePrimary);
    EXPECT(host.lobby().rules == before && !before.custom());

    // One more setting turned: the others stay with it.
    open_page();
    EXPECT(click(lan, host, all, id::kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(click(lan, host, all, id::kIdSetupNext0));
    leave_by(id::kIdPagePrimary);
    EXPECT(host.lobby().rules.custom());
    open_page();
    EXPECT(as_chosen() && !is(Rule::Police, goc::core::rule_def(Rule::Police).stock));
    // A preset is about the game's balance; it leaves the bug fixes on.
    EXPECT(click(lan, host, all, id::kIdSetupPresetNext) && is(Rule::FixOriginalBugs, 1) && is(Rule::Police, 400));

    // Everything as in the original: an ordinary match, and the lobby's own choices say the same.
    EXPECT(!host.live(id::kIdSetupTab0 + ui::CustomSetup::kEggs));   // the Easter Eggs are for a game alone
    for (int t = 0; t < ui::CustomSetup::kEggs; ++t) {
        EXPECT(click(lan, host, all, id::kIdSetupTab0 + t));
        if (host.live(id::kIdRestoreDefaults)) EXPECT(click(lan, host, all, id::kIdRestoreDefaults));
    }
    EXPECT(!host.menu.setup().rules.changed());
    leave_by(id::kIdPagePrimary);
    const mp::MatchRules& r = host.lobby().rules;
    EXPECT(!r.custom() && r.economy == 1 && r.ai == 1 && r.money == 6000 && r.hoods == 6 && r.businesses == 1);
    EXPECT(r.gametype == 0 && !r.fix_original_bugs);
    EXPECT(r.sg_territory == 100 && r.sg_wealth == 100000 && r.sg_power == 20);
    open_page();
    EXPECT(!host.menu.setup().rules.changed());
    leave_by(id::kIdPageCancel);
}

// Settings made while the lobby has a ready-made city say nothing about its money, men and rivals. When the host
// turns to a new city after that, those are his own choices again, and not the original's.
GOC_TEST(cg16_mp_a_new_city_after_a_ready_made_one) {
    Lan lan;
    Pc host(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&host};
    NEED_CITIES();
    using goc::core::Rule;
    using goc::core::RulePage;
    ui::MenuState& m = host.menu.state;
    m.money = 9000;
    m.hoods = 8;
    m.opponents = 2;
    m.opt_fix_bugs = false;
    pass(lan, all, 1);
    EXPECT(click(lan, host, all, id::kIdMultiplayer) && click(lan, host, all, id::kIdMpHost));
    EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    const auto change = [&](RulePage tab, int button) {
        EXPECT(click(lan, host, all, id::kIdMpCustomChange));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::CustomGame; }));
        EXPECT(click(lan, host, all, id::kIdSetupTab0 + static_cast<int>(tab)));
        EXPECT(click(lan, host, all, button));
        EXPECT(click(lan, host, all, id::kIdPagePrimary));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    };
    const auto setting = [&](Rule r) {
        const auto game = host.lobby().rules.custom_game();
        return game ? game->rules.get(r) : -1;
    };
    EXPECT(click(lan, host, all, id::kIdMpCityNext));
    EXPECT(!host.lobby().rules.new_city());
    change(RulePage::Law, id::kIdSetupNext0);
    const int police = setting(Rule::Police);
    EXPECT(police > 400 && setting(Rule::Money) == goc::core::rule_def(Rule::Money).stock);
    EXPECT(click(lan, host, all, id::kIdMpCityPrev));
    EXPECT(host.lobby().rules.new_city());
    EXPECT_EQ(setting(Rule::Police), police);
    EXPECT(setting(Rule::Money) == 9000 && setting(Rule::Hoods) == 8 && setting(Rule::Attitude) == 2);
    EXPECT_EQ(setting(Rule::FixOriginalBugs), 0);
    // The original's money, chosen for a new city, stays when he looks at a ready-made one and comes back.
    change(RulePage::You, id::kIdRestoreDefaults);
    EXPECT(click(lan, host, all, id::kIdMpCityNext) && click(lan, host, all, id::kIdMpCityPrev));
    EXPECT(host.lobby().rules.new_city() && setting(Rule::Money) == 6000 && setting(Rule::Attitude) == 2);
}

// A host who tries out his own mod: the next match has its files as they are then.
GOC_TEST(cg16_mp_the_next_match_reads_the_mod_again) {
    Lan lan;
    Pc host(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&host};
    NEED_CITIES();
    const fs::path mods = goctest::temp_fixture_dir("cg16_lobby_mods");
    std::error_code ec;
    fs::remove_all(mods, ec);
    std::string problem;
    EXPECT(make_mod(mods, "Mine", GOC_GAME_ROOT, &problem));
    const auto all_files = load_mod(mods, "Mine", &problem);
    EXPECT(all_files && all_files->size() > 1);
    if (!all_files) { std::printf("  %s\n", problem.c_str()); return; }
    host.menu.mod_folder = mods.string();
    host.menu.state.mp_custom = goc::core::CustomGame{{}, *all_files};
    host.menu.state.mp_custom_mod = "Mine";
    const auto host_one = [&] {
        EXPECT(click(lan, host, all, id::kIdMpHost));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    };
    const auto leave = [&] {
        EXPECT(click(lan, host, all, id::kIdPageCancel));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Multiplayer; }));
    };
    pass(lan, all, 1);
    EXPECT(click(lan, host, all, id::kIdMultiplayer));
    host_one();
    EXPECT(host.lobby().rules.files == *all_files);
    leave();
    // One of its files is taken away again.
    std::vector<fs::path> texts;
    for (const auto& e : fs::recursive_directory_iterator(mods / "Mine", ec))
        if (e.path().filename() == "Hoods.txt") texts.push_back(e.path());
    EXPECT_EQ(texts.size(), std::size_t{1});
    for (const fs::path& p : texts) fs::remove(p, ec);
    host_one();
    EXPECT_EQ(host.lobby().rules.files.size(), all_files->size() - 1);
    EXPECT(host.lobby().rules.mod == "Mine");
    leave();
    // The folder is gone: the original's tables, and the host is told.
    fs::remove_all(mods, ec);
    host_one();
    EXPECT(!host.lobby().rules.custom() && !host.menu.state.mp_custom);
    EXPECT(host.menu.state.status_t > 0.0 && !host.menu.state.status.empty());
    leave();
}

// The host changes a match's settings on the New Custom Game page, opened from the lobby.
GOC_TEST(cg16_mp_the_host_changes_the_settings_in_the_lobby) {
    Lan lan;
    Pc host(lan, "Anna", "Hart"), guest(lan, "Bert", "Stone");
    const std::vector<Pc*> all{&host, &guest};
    NEED_CITIES();
    using goc::core::Rule;
    using goc::core::RulePage;
    pass(lan, all, 1);
    EXPECT(click(lan, host, all, id::kIdMultiplayer) && click(lan, host, all, id::kIdMpHost));
    EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
    EXPECT(click(lan, guest, all, id::kIdMultiplayer));
    EXPECT(until(lan, all, [&] { return guest.live(id::kIdListBase) && !guest.front.games().empty(); }));
    if (guest.front.games().empty()) return;
    EXPECT(click(lan, guest, all, id::kIdListBase) && click(lan, guest, all, id::kIdPagePrimary));
    EXPECT(until(lan, all, [&] { return guest.page() == MenuPage::Lobby && guest.front.phase() == Phase::lobby; }));
    EXPECT(!host.lobby().rules.custom());
    EXPECT(!guest.widget(id::kIdMpCustomChange));

    const auto open_page = [&] {
        EXPECT(click(lan, host, all, id::kIdMpCustomChange));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::CustomGame; }));
        EXPECT(host.menu.setup().match);
    };
    const auto leave_by = [&](int button) {
        EXPECT(click(lan, host, all, button));
        EXPECT(until(lan, all, [&] { return host.page() == MenuPage::Lobby; }));
        EXPECT(!host.menu.setup().match);
        pass(lan, all, 10);
        EXPECT(guest.lobby().rules == host.lobby().rules);
    };
    const auto row_of = [&](RulePage page, Rule rule) {
        const auto rows = host.menu.setup().rows(static_cast<int>(page));
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].kind == ui::SetupRow::Kind::Rule && rows[i].rule == rule) return static_cast<int>(i);
        return -1;
    };
    const auto more = [&](RulePage page, Rule rule) {   // one press on the setting's right arrow
        EXPECT(click(lan, host, all, id::kIdSetupTab0 + static_cast<int>(page)));
        const int row = row_of(page, rule);
        EXPECT(row >= 0 && row < ui::MenuScreen::kSetupRows);
        EXPECT(click(lan, host, all, id::kIdSetupNext0 + std::max(0, row)));
    };

    // Only the lobby picks the city, and everybody has a leader of his own already.
    open_page();
    for (const auto& r : host.menu.setup().rows(static_cast<int>(RulePage::City))) EXPECT(r.kind == ui::SetupRow::Kind::Rule);
    EXPECT(click(lan, host, all, id::kIdSetupTab0 + static_cast<int>(RulePage::You)) && !host.widget(id::kIdChangeDetails));
    // Turned and used: both PCs have it, and the guest says again that he is ready.
    EXPECT(click(lan, guest, all, id::kIdPagePrimary) && guest.front.game()->ready());
    more(RulePage::Law, Rule::Police);
    picture(host, "cg16_match_settings");
    const int police = host.menu.setup().rules.get(Rule::Police);
    EXPECT(police != goc::core::rule_def(Rule::Police).stock);
    leave_by(id::kIdPagePrimary);
    EXPECT(guest.lobby().rules.custom() && !guest.front.game()->ready());
    const auto lines = mp::custom_lines(guest.lobby().rules);
    EXPECT_EQ(lines.size(), std::size_t{1});
    if (!lines.empty()) EXPECT(lines[0].ends_with(": " + std::to_string(police)));
    // The page's own settings, for a game alone, are as they were.
    EXPECT(!host.menu.setup().rules.changed());

    // Back leaves the match as it is; the page opens with what the match has.
    const mp::MatchRules before = host.lobby().rules;
    open_page();
    EXPECT_EQ(host.menu.setup().rules.get(Rule::Police), police);
    more(RulePage::Law, Rule::Police);
    leave_by(id::kIdPageCancel);
    EXPECT(host.lobby().rules == before);

    // Everything back to the original's: a normal match again.
    open_page();
    EXPECT(click(lan, host, all, id::kIdSetupTab0 + static_cast<int>(RulePage::Law)));
    EXPECT(click(lan, host, all, id::kIdRestoreDefaults));
    leave_by(id::kIdPagePrimary);
    EXPECT(!guest.lobby().rules.custom() && !host.menu.state.mp_custom);

    // One of the original's own cities keeps its size and its gangs.
    for (int i = 0; i < 12 && host.lobby().rules.new_city(); ++i) EXPECT(click(lan, host, all, id::kIdMpCityNext));
    EXPECT(!host.lobby().rules.new_city());
    open_page();
    for (const auto& r : host.menu.setup().rows(static_cast<int>(RulePage::City)))
        EXPECT_EQ(r.live, !goc::core::rule_needs_new_city(r.rule));
    leave_by(id::kIdPageCancel);
}

// MP-01: the host's field never shows a planning time that is not the match's without saying so.
GOC_TEST(review_the_planning_time_shown_is_the_matchs) {
    Lan lan;
    Pc host(lan, "Ann", "One"), guest(lan, "Bo", "Two");
    if (!host.assets.ui_font) { std::puts("  (skipped: no install)"); return; }
    const std::vector<Pc*> all{&host, &guest};
    EXPECT(meet(lan, host, guest));
    for (int i = 0; i < 12 && !host.widget(id::kIdEditMpMinutes); ++i) EXPECT(click(lan, host, all, id::kIdMpTimePrev));
    EXPECT(host.widget(id::kIdEditMpMinutes) != nullptr);
    EXPECT(click(lan, guest, all, id::kIdPagePrimary));   // ready
    EXPECT(until(lan, all, [&] { return host.live(id::kIdPagePrimary); }));
    EXPECT_EQ(host.lobby().rules.planning_seconds, 20 * 60);
    EXPECT(click(lan, host, all, id::kIdEditMpMinutes));
    host.menu.state.caret_pos = static_cast<int>(host.menu.state.mp_minutes.size());
    const auto type = [&](const char* text) {
        goc::platform::InputFrame in;
        in.text = text;
        in.backspace = !*text;
        host.frame(in);
        pass(lan, all, 2);
    };
    type("");
    EXPECT(host.menu.state.mp_minutes == "2" && host.lobby().rules.planning_seconds == 2 * 60);
    type("");
    EXPECT(host.menu.state.mp_minutes.empty() && host.lobby().rules.planning_seconds == 2 * 60);
    EXPECT(!host.live(id::kIdPagePrimary));   // the match's 2 is not on the page
    type("0");
    EXPECT(!host.live(id::kIdPagePrimary));
    EXPECT(click(lan, host, all, id::kIdEditMpChat));   // left: the match's is
    EXPECT(host.menu.state.mp_minutes == "2" && host.lobby().rules.planning_seconds == 2 * 60);
    pass(lan, all, 20);
    EXPECT(click(lan, guest, all, id::kIdPagePrimary));   // a change of the rules asks him again
    EXPECT(until(lan, all, [&] { return host.live(id::kIdPagePrimary); }) || guest.front.game()->ready() == false);
}

// B34: with no sound there is no narration to wait for, so the Overview has its buttons at once.
GOC_TEST(b34_the_overview_can_be_left_without_sound) {
    struct RestoreSound {
        bool enabled = audio().sfx_enabled();
        ~RestoreSound() { audio().set_sfx_enabled(enabled); }
    } restore;
    audio().set_sfx_enabled(false);
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&p};
    NEED_CITIES();
    pass(lan, all, 1);
    EXPECT(click(lan, p, all, id::kIdTutorial) && p.page() == MenuPage::Tutorials);
    EXPECT(click(lan, p, all, id::kIdOverview) && p.page() == MenuPage::Briefing);
    EXPECT(p.live(id::kIdBriefNext) && p.live(id::kIdPageCancel));
    EXPECT(click(lan, p, all, id::kIdBriefNext) && p.page() == MenuPage::Briefing);
    EXPECT(click(lan, p, all, id::kIdPageCancel) && p.page() != MenuPage::Briefing);
}

// B36: the Delete key takes the letter behind the caret away, as in every Windows text field.
GOC_TEST(b36_the_delete_key_in_a_menu_field) {
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&p};
    NEED_CITIES();
    pass(lan, all, 1);
    EXPECT(click(lan, p, all, id::kIdNewGame) && click(lan, p, all, id::kIdChangeDetails));
    EXPECT(click(lan, p, all, id::kIdEditFirst));
    using goc::platform::Key;
    const auto keys = [&](std::vector<Key> k) {
        goc::platform::InputFrame in;
        in.keys = std::move(k);
        p.frame(in);
    };
    keys({Key::Home});
    keys({Key::Delete});
    EXPECT_EQ(p.menu.state.first, std::string("nna"));
    keys({Key::End});
    keys({Key::Delete});   // nothing behind it
    EXPECT_EQ(p.menu.state.first, std::string("nna"));
}

// B38: what the page holds for your own next game is there again after a match was set up on it.
GOC_TEST(b38_my_own_settings_come_back_after_hosting) {
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    const std::vector<Pc*> all{&p};
    NEED_CITIES();
    using goc::core::Rule;
    const int law = id::kIdSetupTab0 + static_cast<int>(goc::core::RulePage::Law);
    const auto police = [&] { return p.menu.setup().rules.get(Rule::Police); };
    const auto to_my_own = [&] {
        for (int i = 0; i < 30 && p.menu.setup().preset_name() != "My Own"; ++i)
            if (!click(lan, p, all, id::kIdSetupPresetNext)) return false;
        return p.menu.setup().preset_name() == "My Own";
    };
    pass(lan, all, 1);
    EXPECT(click(lan, p, all, id::kIdNewCustomGame) && click(lan, p, all, law) && click(lan, p, all, id::kIdSetupNext0));
    const int mine = police();
    EXPECT(mine != goc::core::rule_def(Rule::Police).stock && p.menu.setup().preset_name() == "My Own");
    EXPECT(click(lan, p, all, id::kIdSetupPresetNext) && p.menu.setup().preset_name() != "My Own");
    EXPECT(click(lan, p, all, id::kIdPageCancel) && p.page() == MenuPage::Main);
    // The same in a lobby, with another number.
    EXPECT(click(lan, p, all, id::kIdMultiplayer) && click(lan, p, all, id::kIdMpHost));
    EXPECT(until(lan, all, [&] { return p.page() == MenuPage::Lobby; }));
    EXPECT(click(lan, p, all, id::kIdMpCustomChange));
    EXPECT(until(lan, all, [&] { return p.page() == MenuPage::CustomGame; }));
    EXPECT(click(lan, p, all, law));
    for (int i = 0; i < 3; ++i) EXPECT(click(lan, p, all, id::kIdSetupNext0));
    EXPECT(police() != mine);
    EXPECT(click(lan, p, all, id::kIdSetupPresetNext) && click(lan, p, all, id::kIdPageCancel));
    EXPECT(until(lan, all, [&] { return p.page() == MenuPage::Lobby; }));
    for (int i = 0; i < 3 && p.page() != MenuPage::Main; ++i) EXPECT(click(lan, p, all, id::kIdPageCancel));
    EXPECT(p.page() == MenuPage::Main);
    EXPECT(click(lan, p, all, id::kIdNewCustomGame) && to_my_own());
    std::printf("  the police of My Own: %d before, %d after\n", mine, police());
    EXPECT_EQ(police(), mine);
}

// B47: a session's name of which nobody sees anything is no name: the player's own stands in, on this PC and on the internet.
GOC_TEST(b47_a_name_of_spaces_is_no_name) {
    Lan lan;
    Pc p(lan, "Anna", "Hart");
    NEED_CITIES();
    std::string error;
    mp::PlayerInfo me;
    me.name = "Anna Hart";
    mp::MatchRules rules;
    rules.city = "mp:Scene1";
    int hosted = 0;
    for (const char* name : {"", "   ", "\t \xA0\xAD", "Friday"}) {
        EXPECT(p.front.host(name, me, rules, error));
        EXPECT_EQ(p.front.session_name(), std::string(hosted == 3 ? "Friday" : "Anna Hart's game"));
        ++hosted;
        p.front.leave();
    }
    if (!error.empty()) std::printf("  %s\n", error.c_str());
}
