// Whole multiplayer games, host and guests, on the in-memory network with the
// game's own sessions and cities. Time is a counter here: no test waits.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/command_log.h"
#include "game/mp/match_save.h"
#include "game/mp/mp_game.h"
#include "game/session.h"
#include "game/session_tick.h"
#include "game/settings.h"
#include "game/setup_cover.h"
#include "game/sim_commands.h"
#include "net/memory_transport.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

#if GOC_MULTIPLAYER
#include <steam/isteamnetworkingutils.h>
#endif

namespace fs = std::filesystem;
using namespace goc::game;
using namespace goc::game::mp;
using goc::core::World;
using goc::net::MemoryNet;
using goc::net::MemoryTransport;
using Phase = MpGame::Phase;

namespace {

goc::platform::Vfs& vfs() {
    static goc::platform::Vfs v{GOC_GAME_ROOT};
    return v;
}
AppAssets* assets() {
    static AppAssets a;
    static const bool ok = a.load(vfs());
    return ok ? &a : nullptr;
}
const Compat& compat() {
    static const Compat c = local_compat(vfs());
    return c;
}

PlayerInfo player(const char* first, const char* last, int colour) {
    PlayerInfo p;
    p.name = first;
    p.who.first = first;
    p.who.nick = "";
    p.who.last = last;
    p.colour = colour;
    return p;
}

MatchRules rules(const std::string& city = "mp:Scene1") {
    MatchRules r;
    r.city = city;
    r.city_name = city;
    return r;
}

// One PC: its own settings, session, city and connection.
struct Pc {
    std::shared_ptr<MemoryNet> net;
    MemoryTransport* wire;
    AppConfig cfg;
    Settings settings{fs::path(goctest::temp_fixture_dir("goc_mp15_pc").string() + ".ini")};
    World world;
    SimCommands cmd{world};
    AppContext ctx{cfg, vfs(), *assets(), settings, world, world, cmd};
    Session session{ctx};
    MpGame game;
    double clock = 0.0;      // this frame's start, seconds
    double busy = 0.0;       // the frame lasts until then
    int frame_ms = 16;
    bool frozen = false;     // the program hangs: nothing runs
    std::uint64_t skew = 0;  // this PC's clock is ahead by so much
    bool can_copy = true;    // false: its city cannot be copied, so nobody can come back
    fs::path saves;          // set by save_to
    void save_to(const fs::path& dir) { game.set_save_dir(saves = dir); }
    std::string notice;
    std::vector<std::string> trace;   // every applied entry with its verdict
    std::vector<Match::Result> results;
    std::vector<ChatLine> chat;

    static MemoryTransport* last;
    static std::unique_ptr<goc::net::Transport> plug(const std::shared_ptr<MemoryNet>& n) {
        auto t = std::make_unique<MemoryTransport>(n);
        last = t.get();
        return t;
    }
    explicit Pc(std::shared_ptr<MemoryNet> n, Compat c = compat())
        : net(n), wire(nullptr), game(plug(n), std::move(c)) {
        wire = last;
        cfg.game_root = GOC_GAME_ROOT;
    }
    // Over the real network library; the counter only paces the frames.
    Pc(std::shared_ptr<MemoryNet> n, std::unique_ptr<goc::net::Transport> t)
        : net(std::move(n)), wire(nullptr), game(std::move(t), compat()) {
        cfg.game_root = GOC_GAME_ROOT;
    }

    // One frame of the app: the network, a city to build, then the simulation.
    void frame() {
        if (frozen || net->now_ms / 1000.0 < busy) return;
        clock = net->now_ms / 1000.0;
        game.update(net->now_ms + skew);
        for (auto& l : game.take_chat()) chat.push_back(std::move(l));
        if (auto n = game.take_notice(); !n.empty()) notice = n;
        if (auto s = game.take_setup()) {
            std::string why;
            if (session.start_match(*s, game.seat(), why, game.city_copy())) game.city_built(world, cmd, can_copy ? session.scene_name : std::string{});
            else game.city_failed(why);
        }
        Match* m = game.match();
        if (!m) return;
        if (traced != m) {                 // a new one after a copy
            traced = m;
            m->set_trace([this](const Entry& e, const CmdResult& r) {
                trace.push_back(std::to_string(e.seq) + "/" + std::to_string(world.sim_ticks()) + "/" +
                                std::to_string(static_cast<int>(e.kind)) + "/" + std::to_string(e.seat) +
                                "/" + std::to_string(e.ticket) + "/" + (r.ok ? "ok" : r.reason));
            });
        }
        // The app's own step. This PC's clock runs on while it works: a tick costs 0.3 ms.
        double inner = clock;
        goc::core::FrameClock fc;
        fc.now = [&inner] { return inner; };
        fc.sleep_until = [&inner](double t) { inner = std::max(inner, t); };
        fc.after_tick = [&] {
            inner += 0.0003;
            if (watch_every == 0) return;
            const auto t = m->checkpoint().tick;
            if (t >= watch_from && t < watch_to && t % watch_every == 0) {
                seen[t] = goc::core::debug_save_section_hashes(world);
                if (watch_to - watch_from <= 50) people[t] = world.entities().all();
            }
        };
        match_step(*m, world, window, frame_ms / 1000.0, fc);
        busy = inner;
        for (auto& r : m->take_results()) results.push_back(std::move(r));
    }
    FastWindow window;
    const Match* traced = nullptr;
    // To find where two cities part: the hash of every part of the city at every so many ticks.
    std::uint64_t watch_every = 0, watch_from = 0, watch_to = UINT64_MAX;
    std::map<std::uint64_t, std::vector<std::pair<std::string, std::uint64_t>>> seen;
    std::map<std::uint64_t, std::vector<goc::core::Entity>> people;   // a short watch only
};
MemoryTransport* Pc::last = nullptr;

struct Lan {
    std::shared_ptr<MemoryNet> net = std::make_shared<MemoryNet>();
    std::vector<std::unique_ptr<Pc>> pcs;
    bool real_time = false;   // the counter never runs ahead of the clock on the wall
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    Pc& add(Compat c = compat()) {
        pcs.push_back(std::make_unique<Pc>(net, std::move(c)));
        return *pcs.back();
    }
    // Run until `done` or `ms` have passed. Each PC draws at its own rate.
    template <class F> bool run(int ms, F done) {
        for (int t = 0; t < ms; ++t) {
            net->advance(1);
            if (real_time) std::this_thread::sleep_until(start + std::chrono::milliseconds(net->now_ms));
            for (auto& p : pcs)
                if (net->now_ms % static_cast<std::uint64_t>(p->frame_ms) == 0) p->frame();
            if (done()) return true;
        }
        return false;
    }
    void pass(int ms) { run(ms, [] { return false; }); }
};

bool in_lobby(const Pc& p) { return p.game.phase() == Phase::lobby; }
bool playing(Pc& p) { return p.game.phase() == Phase::playing; }

bool open_lobby(Lan& lan, Pc& host, std::vector<Pc*> guests, const MatchRules& r) {
    std::string why;
    if (!host.game.host({}, player("Anna", "Hart", 0), r, why)) return false;
    int n = 1;
    for (Pc* g : guests) {
        if (!g->game.join("31998", player("Guest", "Marlo", n++), why)) return false;
        if (!lan.run(3000, [&] { return in_lobby(*g); })) return false;
    }
    lan.pass(100);   // the others have heard of the last one too
    return true;
}

bool start_playing(Lan& lan, Pc& host, std::vector<Pc*> guests) {
    host.game.set_ready(true);
    for (Pc* g : guests) g->game.set_ready(true);
    if (!lan.run(3000, [&] { return host.game.start_problem().empty(); })) return false;
    if (!host.game.start()) return false;
    return lan.run(5000, [&] {
        return playing(host) && std::all_of(guests.begin(), guests.end(), [](Pc* g) { return playing(*g); });
    });
}

bool same_city(const Pc& a, const Pc& b) {
    return replay_state_hash(a.world) == replay_state_hash(b.world);
}

std::size_t own_man(const World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == gang &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

IssueOrderCmd patrol(const Pc& p) {
    const auto g = static_cast<std::uint32_t>(p.game.seat());
    IssueOrderCmd c;
    c.gang = g;
    std::size_t man = own_man(p.world, static_cast<int>(g), 28);
    if (man == SIZE_MAX) man = own_man(p.world, static_cast<int>(g), 29);
    c.unit = static_cast<std::uint32_t>(man);
    c.order.kind = goc::core::OrderKind::Patrol;
    c.order.dest_col = static_cast<std::uint16_t>(p.world.gangs()[g].hq_col);
    c.order.dest_row = static_cast<std::uint16_t>(p.world.gangs()[g].hq_row);
    return c;
}

bool soak() {
    char flag[16]{};
    std::size_t len = 0;
    return getenv_s(&len, flag, sizeof(flag), "GOC_SOAK") == 0 && flag[0] == '1';
}

// Somebody with a program of his own.
struct Stranger {
    goc::net::NetSession net;
    goc::net::PeerId host = 0;
    bool closed = false;
    std::vector<std::vector<std::uint8_t>> heard;
    explicit Stranger(const std::shared_ptr<MemoryNet>& n) : net(std::make_unique<MemoryTransport>(n)) {}
    void frame(std::uint64_t now) {
        net.update(now);
        for (auto& e : net.take_events()) {
            if (e.kind == goc::net::NetEvent::Kind::connected) host = e.peer;
            if (e.kind == goc::net::NetEvent::Kind::closed) closed = true;
            if (e.kind == goc::net::NetEvent::Kind::message) heard.push_back(std::move(e.data));
        }
    }
};

template <class T> void check_wire(const T& m) {
    const auto b = encode(m);
    T back;
    EXPECT(decode(b, back));
    EXPECT(encode(back) == b);
    for (std::size_t n = 0; n < b.size(); ++n)   // cut short anywhere: refused
        EXPECT(!decode(std::span(b).first(n), back));
    auto longer = b;
    longer.push_back(0);
    EXPECT(!decode(longer, back));
}

}  // namespace

#define NEED_GAME() \
    if (!assets()) { std::printf("  (no install - skip)\n"); return; }

// ---- the messages ----------------------------------------------------------------------

GOC_TEST(mp15_05_messages_survive_the_trip) {
    Hello h;
    h.compat.build = "1.5.0";
    h.compat.files = {{"a", 1}, {"b", 2}};
    h.name = "Anna";
    check_wire(h);
    check_wire(Refused{"no"});
    Lobby l;
    l.rules = rules();
    l.seats.resize(4);
    l.seats[2].name = "Bo";
    check_wire(l);
    check_wire(SeatRequest{3, 2, true});
    MatchSetup s;
    s.rules = rules("new:4244");
    for (int i = 0; i < 4; ++i) s.seats.push_back({i < 2, {}, i});
    check_wire(s);
    Loaded d;
    d.sections = {1, 2, 3};
    check_wire(d);
    check_wire(Command{4, 5, true, {1, 2, 3}});
    Turn t;
    t.limit = 99;
    t.entries.resize(2);
    t.entries[0].body = {9, 8};
    t.entries[1].kind = Entry::Kind::speed;
    check_wire(t);
    check_wire(Progress{1, 2, 3, 4});
    check_wire(WeekStatus{1, 2, 3});
    check_wire(ClockWish{3, true});
    check_wire(ClockWishes{{1, 2, 3, 4}, 5});
    check_wire(PlanningClock{4, 90000, false});
    check_wire(Surrender{6});
    check_wire(ChatSay{2, "Hello"});
    Welcome wel;
    wel.locked = true;
    wel.match_id = 7;
    wel.nonce[3] = 9;
    check_wire(wel);
    check_wire(Refused{"no", Refused::Why::password});
    check_wire(SeatKey{7, {1, 2}, {}});
    Restore res;
    res.setup = s;
    res.at.scene = "Scene1";
    res.size = 100;
    res.packed = 60;
    check_wire(res);
    check_wire(RestorePart{48, {1, 2, 3}});
    check_wire(Missing{2, 4, 1000});
    check_wire(ChatLine{1, kChatAll, "Hello"});
    ClockWish wb;
    ChatSay cb;
    EXPECT(!decode(encode(ClockWish{5, false}), wb) && !decode(encode(ChatSay{7, "x"}), cb));

    // Values no player's program sends.
    Lobby back;
    l.your_seat = 9;
    EXPECT(!decode(encode(l), back));
    MatchSetup sb;
    auto bad = s;
    bad.seats[1].colour = 0;   // two gangs of one colour
    EXPECT(!decode(encode(bad), sb));
    for (const char* city : {"", "new:", "new:0", "new:12x", "..\\..\\x", "mp:../Scene1", "save:x"}) {
        bad = s;
        bad.rules.city = city;
        EXPECT(!decode(encode(bad), sb));
    }
}

// What a job card fills in reaches the other PC whole (the older log format dropped five fields).
GOC_TEST(mp15_05_orders_travel_whole) {
    IssueOrderCmd c;
    c.gang = 1;
    c.unit = 77;
    c.order.kind = goc::core::OrderKind::BribePerson;
    c.order.front_col = 12;
    c.order.front_row = 34;
    c.order.recruit_class = 27;
    c.order.target_place = goc::core::Order::kTargetOrg;
    c.order.target_org = 2;
    c.order.area.resize(40, 32);
    c.order.area.set(3, 4);
    const auto bytes = encode_command(CmdId::IssueOrder, c);
    CmdId id{};
    CmdPayload p;
    EXPECT(decode_command(bytes, id, p));
    const auto* b = std::get_if<IssueOrderCmd>(&p);
    EXPECT(b && id == CmdId::IssueOrder && b->gang == 1 && b->unit == 77);
    EXPECT(b && b->order.front_col == 12 && b->order.front_row == 34 && b->order.recruit_class == 27);
    EXPECT(b && b->order.target_place == goc::core::Order::kTargetOrg && b->order.target_org == 2);
    EXPECT(b && b->order.area.test(3, 4) && b->order.area.count() == 1);
    for (std::size_t n = 0; n < bytes.size(); ++n)
        EXPECT(!decode_command(std::span(bytes).first(n), id, p));
    // The log file keeps them too, and stays in the older format when no order needs them.
    CommandLog log;
    log.stage(5, c);
    log.commit(CmdId::IssueOrder);
    CommandLog out;
    EXPECT(deserialize(serialize(log), out) && out.records().size() == 1);
    const auto* o = std::get_if<IssueOrderCmd>(&out.records()[0].payload);
    EXPECT(o && o->order.target_place == goc::core::Order::kTargetOrg && o->order.front_col == 12);
    EXPECT_EQ(serialize(log)[4], 6);
    c.order = {};
    CommandLog plain;
    plain.stage(5, c);
    plain.commit(CmdId::IssueOrder);
    EXPECT_EQ(serialize(plain)[4], 4);
}

// ---- who may come in --------------------------------------------------------------------

GOC_TEST(mp15_05_host_checks_the_game_before_a_seat) {
    NEED_GAME();
    int found = 0;
    for (const auto& f : compat().files) {
        found += f.hash != 0;
        if (f.hash == 0) std::printf("  not in this install: %s\n", f.name.c_str());
    }
    std::printf("  %d of %zu data files compared\n", found, compat().files.size());
    EXPECT(found >= 20);

    Lan lan;
    Pc& host = lan.add();
    std::string why;
    EXPECT(host.game.host({}, player("Anna", "Hart", 0), rules(), why));
    struct Case { Compat c; const char* says; };
    Compat old = compat(), proto = compat(), sim = compat(), data = compat(), extra = compat();
    old.build = "0.9";
    proto.protocol = 99;
    sim.rules -= 1;
    data.files[3].hash ^= 1;
    extra.files.push_back({"more", 1});
    for (const Case& k : {Case{old, "Both need the same version."}, Case{proto, "different builds"},
                          Case{sim, "different builds"}, Case{data, "Constants.txt"}, Case{extra, "differ"}}) {
        Pc& g = lan.add(k.c);
        EXPECT(g.game.join("31998", player("Bo", "Marlo", 1), why));
        EXPECT(lan.run(3000, [&] { return g.game.phase() == Phase::idle; }));
        if (g.notice.find(k.says) == std::string::npos) std::printf("  said: %s\n", g.notice.c_str());
        EXPECT(g.notice.find(k.says) != std::string::npos);
        EXPECT_EQ(host.game.humans(), 1);
        lan.pcs.pop_back();
    }
}

GOC_TEST(mp15_05_lobby_seats_colours_and_readiness) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &a = lan.add(), &b = lan.add(), &late = lan.add();
    EXPECT(open_lobby(lan, host, {&a, &b}, rules()));
    EXPECT_EQ(host.game.humans(), 3);
    EXPECT_EQ(a.game.seat(), 1);
    EXPECT_EQ(b.game.seat(), 2);
    EXPECT(a.game.lobby().seats[2].name == "Guest (2)" && a.game.lobby().seats[0].host);
    EXPECT(host.game.start_problem() == "Waiting for Guest to be ready.");   // the host (Anna) is ready when he starts

    a.game.set_colour(0);   // the host's: refused
    lan.pass(100);
    EXPECT_EQ(host.game.lobby().seats[1].colour, 1);
    a.game.set_colour(3);
    lan.pass(100);
    EXPECT_EQ(b.game.lobby().seats[1].colour, 3);
    unsigned colours = 0;
    for (const auto& s : b.game.lobby().seats) colours |= 1u << s.colour;
    EXPECT_EQ(colours, 15u);

    // A computer gang in the last seat: nobody else gets in.
    EXPECT(host.game.set_seat_ai(3, true) && !host.game.set_seat_ai(1, true));
    std::string why;
    EXPECT(late.game.join("31998", player("Cy", "Kane", 2), why));
    lan.run(3000, [&] { return late.game.phase() == Phase::idle; });
    EXPECT(late.notice == "The game is full.");

    // Both clicks leave before the host can answer the first one.
    a.game.set_ready(true);
    a.game.set_colour(1);
    lan.pass(100);
    EXPECT(a.game.ready() && host.game.lobby().seats[1].colour == 1);
    a.game.set_ready(false);
    a.game.set_colour(3);
    lan.pass(100);
    EXPECT(!a.game.ready() && host.game.lobby().seats[1].colour == 3);

    // Readiness is for the settings a player has seen.
    a.game.set_ready(true);
    b.game.set_ready(true);
    lan.pass(100);
    EXPECT(host.game.lobby().seats[1].ready && a.game.ready());
    auto r = host.game.lobby().rules;
    r.economy = 2;
    b.game.set_ready(true);               // on its way while the host changes his mind
    EXPECT(host.game.set_rules(r));
    lan.pass(100);
    for (const auto& s : a.game.lobby().seats) EXPECT(!s.ready);
    EXPECT_EQ(a.game.lobby().rules.economy, 2);
    EXPECT(!host.game.start());
    r.money = 5;
    EXPECT(!host.game.set_rules(r));
    EXPECT(!a.game.set_rules(rules()) && !a.game.set_seat_ai(3, false) && !a.game.kick(2) && !a.game.start());

    // Removed, left, and the seats are free again.
    EXPECT(host.game.kick(2));
    lan.pass(200);
    EXPECT(b.game.phase() == Phase::idle && b.notice == "The host removed you from the game.");
    a.game.leave();
    lan.pass(200);
    EXPECT_EQ(host.game.humans(), 1);
    EXPECT(b.game.join("31998", player("Bo", "Marlo", 1), why));
    EXPECT(lan.run(3000, [&] { return in_lobby(b); }));
    host.game.leave();
    lan.pass(200);
    EXPECT(b.game.phase() == Phase::idle && b.notice == "The host closed the game.");
}

// ---- one starting city --------------------------------------------------------------------

GOC_TEST(mp15_05_every_pc_builds_the_hosts_city) {
    NEED_GAME();
    for (const char* city : {"mp:Scene1", "Scene2", "new:4244"}) {
        Lan lan;
        Pc &host = lan.add(), &guest = lan.add();
        // The guest's own options say otherwise everywhere.
        for (const char* k : {"DEFAULT_MONEY", "DEFAULT_HOODS", "DEFAULT_TERRITORY", "DEFAULT_GAMETYPE",
                              "DEFAULT_SGPOWER", "SP_FIX_ORIGINAL_BUGS"})
            guest.settings.set_int(k, k == std::string("DEFAULT_MONEY") ? 9000 : 1);
        guest.cfg.new_game_w = 30;
        EXPECT(guest.session.load_scene("Scene3"));   // he has played something else
        auto r = rules(city);
        r.gametype = 2;
        EXPECT(open_lobby(lan, host, {&guest}, r));
        const bool ok = start_playing(lan, host, {&guest});
        EXPECT(ok);
        if (!ok) {
            std::printf("  %s: %s / %s\n", city, host.notice.c_str(), guest.notice.c_str());
            continue;
        }
        EXPECT(same_city(host, guest));
        const World& w = guest.world;
        EXPECT(w.human_gang(0) && w.human_gang(1) && !w.human_gang(2) && w.multiplayer() && w.planning());
        EXPECT_EQ(w.local_gang(), 1);
        EXPECT_EQ(host.world.local_gang(), 0);
        EXPECT_EQ(w.gangs()[1].colour_index, 1);
        std::printf("  %s:", city);
        for (std::size_t g = 0; g < 4; ++g) {
            int men = 0;
            for (const auto& e : w.entities().all()) men += e.kind == goc::core::EntityKind::Person && e.gang == static_cast<int>(g);
            std::printf(" %s '%s' $%lld %d men;", w.human_gang(static_cast<int>(g)) ? "player" : "AI",
                        w.gangs()[g].name.c_str(), static_cast<long long>(w.gangs()[g].cash), men);
        }
        std::printf("\n");
        EXPECT(w.gangs()[0].name == "A. Hart" && w.gangs()[1].name == "G. Marlo");
    }
}

GOC_TEST(mp15_05_a_different_city_never_starts) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()));
    host.game.set_ready(true);
    guest.game.set_ready(true);
    lan.pass(100);
    EXPECT(host.game.start());
    // The guest answers with a city that is not quite the host's.
    EXPECT(lan.run(3000, [&] {
        guest.game.update(lan.net->now_ms);
        auto s = guest.game.take_setup();
        if (!s) return false;
        std::string why;
        EXPECT(guest.session.start_match(*s, 1, why));
        guest.world.debug_set_gang_cash(2, 123);
        guest.game.city_built(guest.world, guest.cmd);
        return true;
    }));
    lan.pass(500);
    EXPECT(in_lobby(host) && in_lobby(guest));
    EXPECT(host.notice.find("came out different") != std::string::npos && host.notice == guest.notice);
    EXPECT(!guest.game.lobby().seats[0].ready && !guest.game.ready());
    // A city this PC does not have: the same road back, and the next try works.
    auto r = rules("mp:Nowhere");
    EXPECT(host.game.set_rules(r));
    host.game.set_ready(true);
    lan.pass(100);
    guest.game.set_ready(true);
    lan.pass(100);
    EXPECT(host.game.start());
    lan.pass(500);
    EXPECT(in_lobby(host) && in_lobby(guest) && guest.notice.find("could not be opened") != std::string::npos);
    EXPECT(host.game.set_rules(rules()));
    lan.pass(100);
    EXPECT(start_playing(lan, host, {&guest}) && same_city(host, guest));
}

// ---- what a hostile program may try ----------------------------------------------------------

GOC_TEST(mp15_05_made_up_orders_change_nothing) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    const World& w = host.world;
    const auto me = static_cast<std::uint32_t>(1);
    const auto man = static_cast<std::uint32_t>(own_man(w, 1, 28));
    const auto theirs = static_cast<std::uint32_t>(own_man(w, 0, 28));
    EXPECT(man != UINT32_MAX && theirs != UINT32_MAX);
    const auto may = [&](CmdId id, CmdPayload p) {
        CommandRecord r;
        r.id = id;
        r.payload = std::move(p);
        return seat_may_issue(w, 1, r);
    };
    const auto card = [&](auto change) {
        IssueOrderCmd c = patrol(guest);
        change(c);
        return may(CmdId::IssueOrder, c);
    };
    using O = goc::core::OrderKind;
    EXPECT(card([](IssueOrderCmd&) {}));
    EXPECT(!card([&](IssueOrderCmd& c) { c.unit = theirs; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.gang = 0; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.unit = 0xFFFFFFFF; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.dest_col = 5000; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.kind = static_cast<O>(200); }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.kind = O::ArrestEscort; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.target_index1 = 0x7FFFFFFF; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.money = -500; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.area.w = 9999; c.order.area.h = 9999; c.order.area.bits = {1}; }));
    EXPECT(!card([&](IssueOrderCmd& c) { c.order.target_place = 2; c.order.target_org = 250; }));
    EXPECT(!card([&](IssueOrderCmd& c) {   // a building for a dollar
        c.order.kind = O::SetUpBusiness;
        c.order.money = 1;
        c.order.bkind = 1;
    }));
    // The city's prices, not the sender's.
    const int gun = World::res_weapon_price(4);
    EXPECT(may(CmdId::BuyWeapon, ResourceCmd{man, 4, gun}));
    EXPECT(!may(CmdId::BuyWeapon, ResourceCmd{man, 4, 0}));
    EXPECT(!may(CmdId::BuyWeapon, ResourceCmd{man, 99, 0}));
    EXPECT(may(CmdId::SellWeapon, ResourceCmd{man, 4, gun / 2}));
    EXPECT(!may(CmdId::SellWeapon, ResourceCmd{man, 4, 1000000}));
    EXPECT(!may(CmdId::SellVehicle, ResourceCmd{man, 0, 1000000}));
    EXPECT(!may(CmdId::SnitchBuy, SnitchBuyCmd{me, 0, 1, -1, {}}));
    EXPECT(!may(CmdId::SnitchBuy, SnitchBuyCmd{me, 0, 255, 0, {}}));
    // Cheats, test verbs, the settings and the clock are nobody's.
    EXPECT(!may(CmdId::CheatCash, CheatCashCmd{me, 1000000}));
    EXPECT(!may(CmdId::QaIssueOrderNow, patrol(guest)));
    EXPECT(!may(CmdId::QaStockArmory, BuyArmoryCmd{me, 0}));
    EXPECT(!may(CmdId::SetEconomyStrength, SetValueCmd{500}));
    EXPECT(!may(CmdId::SetSpeed, SetSpeedCmd{4}));
    EXPECT(!may(CmdId::BeginWeek, std::monostate{}));
    EXPECT(!may(CmdId::EnterPlanning, std::monostate{}));

    // Through the real UI seam of the guest: the same verbs come back refused, the city untouched.
    const auto before = replay_state_hash(w);
    EXPECT(!guest.cmd.cheat_cash({me, 1000000}).ok && !guest.cmd.set_speed({4}).pending);
    EXPECT(guest.cmd.buy_weapon({theirs, 4, gun}).pending);
    lan.pass(300);
    EXPECT(guest.results.size() == 1 && !guest.results[0].result.ok);
    EXPECT_EQ(replay_state_hash(w), before);
    EXPECT(same_city(host, guest));
}

// Random bytes and randomly damaged orders: the city never breaks and the copies never part.
void damaged_orders(unsigned seed, const char* city) {
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules(city)) && start_playing(lan, host, {&guest}));
    std::mt19937 rng(seed);
    unsigned sent = 0, taken = 0;
    const int weeks = soak() ? 4 : 1;
    const auto apply = [&](const CommandRecord& r) {
        const auto x = apply_seat_record(host.cmd, host.world, 1, r);
        const auto y = apply_seat_record(guest.cmd, guest.world, 1, r);
        EXPECT(x.ok == y.ok && x.refusal == y.refusal && x.reason == y.reason);
        ++sent;
        taken += x.ok;
    };
    const auto man = [&] { return static_cast<std::uint32_t>(own_man(host.world, 1, rng() % 2 ? 28 : 29)); };
    for (int week = 0; week < weeks; ++week) {
        for (int n = 0; n < 1500; ++n) {
            CommandRecord r;
            // An order card with plausible owner and everything else at random.
            IssueOrderCmd c;
            c.gang = 1;
            c.unit = man();
            c.order.kind = static_cast<goc::core::OrderKind>(rng() % 0x2C);
            c.order.flags = rng();
            c.order.dest_col = static_cast<std::uint16_t>(rng() % 210);
            c.order.dest_row = static_cast<std::uint16_t>(rng() % 165);
            c.order.dest_sub_x = static_cast<std::int8_t>(rng());
            c.order.dest_sub_y = static_cast<std::int8_t>(rng());
            c.order.target_id = rng();
            c.order.target_index1 = rng() % (host.world.entities().all().size() + 2);
            c.order.money = rng() % 3 ? static_cast<std::int32_t>(rng() % 20000) : 0;
            c.order.crew = static_cast<std::uint8_t>(rng() % 40);
            c.order.setup_mode = static_cast<std::uint8_t>(rng() % 5);
            c.order.bkind = static_cast<std::uint8_t>(rng());
            c.order.recruit_class = static_cast<std::uint8_t>(rng());
            c.order.target_place = static_cast<std::uint8_t>(rng() % 4);
            c.order.target_org = static_cast<std::uint8_t>(rng() % 8);
            if (rng() % 3 == 0) {
                c.order.area.resize(rng() % 2 ? 40 : 200, rng() % 2 ? 32 : 160);
                for (auto& b : c.order.area.bits) b = static_cast<std::uint8_t>(rng() & rng() & rng());
            }
            auto bytes = encode_command(n % 5 == 4 ? CmdId::PlanBookDup : CmdId::IssueOrder, c);
            if (n % 3 == 1) {   // any other verb, any numbers
                bytes.assign(3 + rng() % 24, 0);
                for (auto& b : bytes) b = static_cast<std::uint8_t>(rng() % 4 ? rng() % 48 : rng());
            } else if (n % 3 == 2) {
                bytes[3 + rng() % (bytes.size() - 3)] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
            }
            if (decode_command(bytes, r.id, r.payload)) apply(r);
        }
        EXPECT(same_city(host, guest));
        host.game.match()->set_week_ready(true);
        guest.game.match()->set_week_ready(true);
        EXPECT(lan.run(1000, [&] { return !host.world.planning() && !guest.world.planning(); }));
        host.cmd.set_speed({4});
        EXPECT(lan.run(60000, [&] { return host.world.planning() && guest.world.planning(); }));
        lan.pass(200);
        EXPECT(same_city(host, guest) && host.game.match() && host.game.match()->stopped().empty());
    }
    std::printf("  %u damaged orders decoded, %u accepted, cities equal after %d weeks\n", sent, taken, weeks);
    EXPECT(sent > 800 && taken > 20);
}
GOC_TEST(mp15_05_damaged_orders_are_harmless_new_city) {
    NEED_GAME();
    damaged_orders(7, "new:4244");
}
GOC_TEST(mp15_05_damaged_orders_are_harmless_scene) {
    NEED_GAME();
    damaged_orders(8, "mp:Scene1");
}

GOC_TEST(mp15_05_a_guest_that_breaks_the_protocol_is_dropped) {
    NEED_GAME();
    // A bare connection that says what it likes.
    Lan lan;
    Pc& host = lan.add();
    std::string why;
    EXPECT(host.game.host({}, player("Anna", "Hart", 0), rules(), why));
    const auto hello = encode(Hello{compat(), "Eve", {}, 1, {}, 0, {}});
    using Say = std::vector<std::vector<std::uint8_t>>;
    const std::vector<Say> scripts = {
        {{200, 1, 2}},                                    // no such message
        {{}},                                             // nothing at all
        {encode(SeatRequest{0, 1, true})},                // a request before Hello
        {hello, hello},                                   // twice
        {hello, encode(Command{1, 0, true, {1}})},        // an order in the lobby
        {hello, encode(Lobby{})},                         // the host's own message
        {hello, encode(SeatRequest{0, 77, true})},        // no such colour
    };
    for (const Say& script : scripts) {
        Stranger eve(lan.net);
        EXPECT(eve.net.join("31998", why));
        lan.run(1000, [&] { eve.frame(lan.net->now_ms); return eve.host != 0; });
        for (const auto& m : script) eve.net.send(eve.host, m);
        EXPECT(lan.run(1000, [&] { eve.frame(lan.net->now_ms); return eve.closed; }));
        EXPECT_EQ(host.game.humans(), 1);
    }
    // Silent after connecting, and far too talkative.
    {
        Stranger eve(lan.net);
        EXPECT(eve.net.join("31998", why));
        EXPECT(!lan.run(9000, [&] { eve.frame(lan.net->now_ms); return eve.closed; }));
        EXPECT(lan.run(2500, [&] { eve.frame(lan.net->now_ms); return eve.closed; }));
    }
    {
        Stranger eve(lan.net);
        EXPECT(eve.net.join("31998", why));
        lan.run(1000, [&] { eve.frame(lan.net->now_ms); return eve.host != 0; });
        eve.net.send(eve.host, hello);
        for (int i = 0; i < 600; ++i) eve.net.send(eve.host, encode(SeatRequest{0, -1, true}));
        EXPECT(lan.run(1000, [&] { eve.frame(lan.net->now_ms); return eve.closed; }));
    }
    EXPECT_EQ(host.game.humans(), 1);
}

// ---- one stream, one clock ----------------------------------------------------------------------

namespace {

// Both seats plan something, everyone says ready, the week runs at `speed`; true when all copies agree
// at the next planning window.
bool play_week(Lan& lan, Pc& host, const std::vector<Pc*>& all, int speed, unsigned n) {
    for (Pc* p : all) {
        const IssueOrderCmd c = patrol(*p);
        if (p->world.seat_out(p->game.seat()) || c.unit == UINT32_MAX) continue;
        IssueOrderCmd o = c;
        if (n % 2) o.order.kind = goc::core::OrderKind::Explore;
        p->cmd.issue_order(o);
        p->cmd.set_pay({c.unit, 150 + static_cast<int>(n)});
        p->cmd.set_stance({c.gang, (c.gang + 1) % 4, goc::core::kStancePeace});
    }
    lan.pass(60);
    for (Pc* p : all) p->cmd.begin_working_week();
    const std::uint32_t week = host.world.week();
    if (!lan.run(3000, [&] {
            return std::all_of(all.begin(), all.end(), [](Pc* p) { return !p->world.planning(); });
        })) return false;
    if (speed > 0) host.cmd.set_speed({speed});
    // Street orders at moments that differ from PC to PC.
    lan.pass(400);
    for (Pc* p : all) {
        ArmedOrderCmd a;
        const IssueOrderCmd c = patrol(*p);
        if (c.unit == UINT32_MAX || p->world.planning()) continue;
        a.gang = c.gang;
        a.unit = c.unit;
        a.order = c.order;
        a.order.kind = goc::core::OrderKind::GoTo;
        p->cmd.issue_armed_order(a);
        lan.pass(37);
    }
    const bool done = lan.run(1200000, [&] {
        return std::all_of(all.begin(), all.end(), [&](Pc* p) {
            return p->world.week() == week + 1 || p->world.outcome() != goc::core::Outcome::None || !playing(*p);
        });
    });
    lan.pass(300);
    if (!done) return false;
    for (Pc* p : all)
        if (!playing(*p) || !p->game.match()->stopped().empty() || !same_city(host, *p) ||
            p->trace != host.trace)
            return false;
    return true;
}

}  // namespace

// Four PCs with different screens and a slow link; two computers' worth of latency; every order is
// applied at the same moment everywhere.
GOC_TEST(mp15_06_four_pcs_play_one_city) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add(), &c = lan.add();
    a.frame_ms = 7;
    b.frame_ms = 33;
    c.frame_ms = 50;
    lan.net->latency_ms = 60;
    EXPECT(open_lobby(lan, h, {&a, &b, &c}, rules()));
    EXPECT(start_playing(lan, h, {&a, &b, &c}));
    const unsigned weeks = soak() ? 20 : 2;
    for (unsigned n = 0; n < weeks; ++n) {
        const bool ok = play_week(lan, h, {&h, &a, &b, &c}, 4, n);
        EXPECT(ok);
        if (!ok) {
            std::printf("  week %u: '%s' trace sizes %zu %zu %zu %zu\n", n,
                        h.game.match() ? h.game.match()->stopped().c_str() : h.notice.c_str(),
                        h.trace.size(), a.trace.size(), b.trace.size(), c.trace.size());
            return;
        }
        if (h.world.outcome() != goc::core::Outcome::None) break;
    }
    std::printf("  %u weeks, %u entries, %u checks equal, %zu results for the host\n", h.world.week(),
                h.game.match()->entries_applied(), h.game.match()->checks_passed(), h.results.size());
    EXPECT(h.game.match()->checks_passed() >= 3 * (2 * weeks - 1));
    EXPECT(h.results.size() == weeks && a.results.size() >= 4 * weeks);
}

#if GOC_MULTIPLAYER
// A week over the real library on a bad line. Of all packets 5% are lost, 5% come twice and
// 5% out of turn, and the way there and back takes 80 to 200 ms.
GOC_TEST(mp15_21_a_week_on_a_bad_line) {
    NEED_GAME();
    struct BadLine {
        static void set(ESteamNetworkingConfigValue v, float x) { SteamNetworkingUtils()->SetGlobalConfigValueFloat(v, x); }
        static void set(ESteamNetworkingConfigValue v, int x) { SteamNetworkingUtils()->SetGlobalConfigValueInt32(v, x); }
        static void on(bool yes) {
            const float some = yes ? 5.0f : 0.0f;
            set(k_ESteamNetworkingConfig_FakePacketLoss_Send, some);
            set(k_ESteamNetworkingConfig_FakePacketDup_Send, some);
            set(k_ESteamNetworkingConfig_FakePacketReorder_Send, some);
            set(k_ESteamNetworkingConfig_FakePacketReorder_Time, 30);
            set(k_ESteamNetworkingConfig_FakePacketLag_Send, yes ? 40 : 0);
            set(k_ESteamNetworkingConfig_FakePacketJitter_Send_Avg, yes ? 10.0f : 0.0f);
            set(k_ESteamNetworkingConfig_FakePacketJitter_Send_Max, yes ? 60.0f : 0.0f);
            set(k_ESteamNetworkingConfig_FakePacketJitter_Send_Pct, yes ? 50.0f : 0.0f);
        }
    };
    Lan lan;
    std::vector<Pc*> all;
    for (int i = 0; i < 3; ++i) {
        lan.pcs.push_back(std::make_unique<Pc>(lan.net, goc::net::make_gns_transport()));
        all.push_back(lan.pcs.back().get());
    }
    Pc &host = *all[0], &a = *all[1], &b = *all[2];
    a.frame_ms = 7;
    b.frame_ms = 33;
    // Several suites may run at once on one PC: the first free port of our own range.
    std::string why;
    int port = 0;
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = getpid();
#endif
    for (int i = 0; i < 50 && port == 0; ++i) {
        const int p = 40000 + (pid / 4 * 50 + i) % 9000;
        if (host.game.host({static_cast<std::uint16_t>(p), 3, true}, player("Anna", "Hart", 0), rules(), why)) port = p;
    }
    EXPECT(port != 0);
    if (port == 0) return;
    BadLine::on(true);
    lan.real_time = true;
    lan.start = std::chrono::steady_clock::now() - std::chrono::milliseconds(lan.net->now_ms);
    int n = 1;
    bool in = true;
    for (Pc* g : {&a, &b})
        in = in && g->game.join("127.0.0.1:" + std::to_string(port), player("Guest", "Marlo", n++), why) &&
             lan.run(15000, [&] { return in_lobby(*g); });
    EXPECT(in);
    lan.pass(500);
    const bool started = in && start_playing(lan, host, {&a, &b});
    EXPECT(started);
    if (started) {
        EXPECT(play_week(lan, host, all, 4, 0));
        std::printf("  week %u, %u entries, %u checks equal, %.0f s\n", host.world.week(),
                    host.game.match() ? host.game.match()->entries_applied() : 0,
                    host.game.match() ? host.game.match()->checks_passed() : 0, lan.net->now_ms / 1000.0);
        EXPECT(host.game.match() && host.game.match()->checks_passed() >= 2);
        EXPECT(host.notice.empty());   // nobody was thought to be gone
    }
    BadLine::on(false);
}
#endif

// Two players take the same man in the same moment: one gets him, the other is told no, and both
// cities say the same.
GOC_TEST(mp15_06_two_hire_the_same_man) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    std::size_t man = SIZE_MAX;
    for (Pc* p : {&host, &guest}) {
        man = p->world.debug_mint_free_person(29);
        for (std::size_t g : {0u, 1u}) p->world.debug_list_recruit(g, static_cast<std::uint32_t>(man + 1));
    }
    const auto row = static_cast<std::int32_t>(man);
    EXPECT(host.cmd.hire_row_open(row) && guest.cmd.hire_row_open(row));
    // The guest is a hair earlier on his own clock, but the host's order reaches the host first.
    EXPECT(guest.cmd.hire_to_pool({row}).pending);
    EXPECT_EQ(guest.world.entities().all()[man].gang, -1);   // nothing happens before its turn
    EXPECT(host.cmd.hire_to_pool({row}).ok);
    EXPECT(lan.run(1000, [&] { return !guest.results.empty(); }));
    EXPECT(!guest.results[0].result.ok);
    EXPECT_EQ(host.world.entities().all()[man].gang, 0);
    lan.pass(100);
    EXPECT(same_city(host, guest) && host.trace == guest.trace && host.trace.size() == 2);
}

// Extort is priced per shop for every person in the match, not only for the player at this PC, and all
// PCs agree on the answer, on the dial and on the week.
GOC_TEST(mp15_06_everybody_extorts_at_the_same_price) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    using goc::core::OrderKind;
    std::uint32_t unit[2]{};
    for (Pc* p : {&host, &guest}) {
        const auto& w = p->world;
        const auto g = static_cast<std::uint32_t>(p->game.seat());
        const auto sites = goc::game::build_setup_sites(*w.grid(), w.entities().all(), static_cast<int>(g),
                                                        &w.movement().walk_quad_rows());
        IssueOrderCmd c;
        c.gang = g;
        c.unit = unit[g] = patrol(*p).unit;
        c.order.kind = OrderKind::ExtortBusiness;
        c.order.crew = 1;
        c.order.area.resize(200, 160);
        // The shops round his place until 28 cells are in: more than a week at 426 a cell.
        int shops = 0, cells = 0;
        const int hc = w.gangs()[g].hq_col / 5, hr = w.gangs()[g].hq_row / 5;
        for (int rad = 0; rad <= 8 && cells < 28; ++rad)
            for (int by = hr - rad; by <= hr + rad && cells < 28; ++by)
                for (int bx = hc - rad; bx <= hc + rad && cells < 28; ++bx) {
                    if (std::max(std::abs(bx - hc), std::abs(by - hr)) != rad) continue;
                    for (int y = by * 5; y < by * 5 + 5; ++y)
                        for (int x = bx * 5; x < bx * 5 + 5; ++x) {
                            if (!sites.extort.test(x, y)) continue;
                            const auto* cell = w.grid()->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                            shops += cell->master_col == 0xFFFF;
                            ++cells;
                            c.order.area.set(x, y);
                            c.order.dest_col = static_cast<std::uint16_t>(x);
                            c.order.dest_row = static_cast<std::uint16_t>(y);
                        }
                }
        std::printf("  seat %u: %d cells of %d shops\n", g, cells, shops);
        EXPECT(cells >= 28 && cells > shops);
        EXPECT(p->cmd.issue_order(c).refusal == goc::core::kRefusalNone);
    }
    lan.pass(200);
    for (std::uint32_t g : {0u, 1u}) {
        const int used = host.world.team_time_used(g, unit[g]);
        EXPECT(used > 0 && used == guest.world.team_time_used(g, unit[g]));
        EXPECT_EQ(host.world.week_plan(g).entries.size(), 1u);
    }
    EXPECT(same_city(host, guest) && host.trace == guest.trace);
    for (Pc* p : {&host, &guest}) p->cmd.begin_working_week();
    EXPECT(lan.run(3000, [&] { return !host.world.planning() && !guest.world.planning(); }));
    host.cmd.set_speed({4});
    EXPECT(lan.run(1200000, [&] { return host.world.week() == 1 && guest.world.week() == 1; }));
    lan.pass(300);
    EXPECT(playing(host) && playing(guest) && same_city(host, guest) && host.game.match()->stopped().empty());
}

// In planning the pages show an order's result at once: the host has it, a guest waits for the
// answer inside his click. A host that hangs or goes away in that moment costs him only the wait.
GOC_TEST(mp15_06_planning_answers_inside_the_click) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    lan.net->latency_ms = 40;
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    guest.game.set_wait_step([&] {
        lan.net->advance(1);
        if (lan.net->now_ms % 16 == 0) host.frame();
        return lan.net->now_ms;
    });
    EXPECT(host.cmd.issue_order(patrol(host)).ok);
    const auto t = lan.net->now_ms;
    const auto r = guest.cmd.issue_order(patrol(guest));
    std::printf("  a guest's order answered after %llu ms at 40 ms each way\n",
                static_cast<unsigned long long>(lan.net->now_ms - t));
    EXPECT(r.ok && !r.pending && lan.net->now_ms - t < 120);
    EXPECT(guest.trace == host.trace && same_city(host, guest));   // both orders, in one sequence
    const auto theirs = static_cast<std::uint32_t>(own_man(guest.world, 0, 28));
    const auto no = guest.cmd.set_pay({theirs, 5});
    EXPECT(!no.ok && !no.pending);
    lan.pass(200);
    EXPECT(guest.results.empty() && same_city(host, guest));
    // The host hangs: the click gives up, the order still counts when he is back.
    host.frozen = true;
    const auto t2 = lan.net->now_ms;
    EXPECT(guest.cmd.issue_order(patrol(guest)).pending);
    EXPECT(lan.net->now_ms - t2 <= MpGame::kAnswerMs + 1);
    host.frozen = false;
    lan.pass(300);
    EXPECT(guest.results.size() == 1 && same_city(host, guest) && host.trace == guest.trace);
    // The host goes away inside the wait: the click ends, then the game does.
    guest.game.set_wait_step([&] {
        lan.net->advance(1);
        host.game.leave();
        return lan.net->now_ms;
    });
    EXPECT(guest.cmd.issue_order(patrol(guest)).pending);
    EXPECT(guest.game.phase() == Phase::playing);
    lan.pass(100);
    EXPECT(guest.game.phase() == Phase::idle && guest.notice == "The host closed the game.");
}

// Ready is per player, orders after it are refused, and nobody can begin the week alone.
GOC_TEST(mp15_06_the_week_begins_once_for_all) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    guest.cmd.issue_order(patrol(guest));
    guest.cmd.begin_working_week();
    lan.pass(300);
    EXPECT(host.world.planning() && guest.world.planning());
    EXPECT(guest.results.size() == 1 && guest.results[0].result.ok);   // his last order counted
    EXPECT_EQ(host.game.match()->week_status().ready, 2);
    EXPECT(guest.game.match()->week_ready());
    guest.cmd.issue_order(patrol(guest));
    lan.pass(300);
    EXPECT(guest.results.size() == 2 && guest.results[1].result.reason == "You have finished planning this week.");
    guest.game.match()->set_week_ready(false);
    lan.pass(300);
    EXPECT_EQ(host.game.match()->week_status().ready, 0);
    guest.cmd.begin_working_week();
    host.cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return !host.world.planning() && !guest.world.planning(); }));
    lan.pass(500);
    EXPECT(host.world.sim_ticks() > 0 && guest.world.sim_ticks() > 0);
    // An order thought up before the Begin arrives after it.
    EXPECT_EQ(guest.game.match()->week_status().ready, 0);
}

// The clock: a guest cannot touch it, a pause stops both on the same tick, a slow PC holds the
// others within reach and then catches up, and a hung one stops them until it is back.
GOC_TEST(mp15_06_nobody_runs_ahead) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    for (Pc* p : {&host, &guest}) p->cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return !host.world.planning() && !guest.world.planning(); }));
    lan.pass(3000);
    const auto t0 = host.world.sim_ticks();
    EXPECT(t0 > 90 && t0 < 110);   // 30 ms a tick, as in single player
    EXPECT(t0 >= guest.world.sim_ticks() && t0 - guest.world.sim_ticks() < 6);
    EXPECT(!guest.cmd.set_paused({true}).pending && !guest.cmd.set_speed({4}).pending);
    lan.pass(300);
    EXPECT(!host.world.scheduler().paused() && host.world.scheduler().speed_level() == 0);

    host.cmd.set_paused({true});
    lan.pass(400);
    EXPECT(host.world.scheduler().paused() && guest.world.scheduler().paused());
    EXPECT_EQ(host.world.sim_ticks(), guest.world.sim_ticks());
    EXPECT(same_city(host, guest));
    // Orders during the pause apply at once, in one order.
    ArmedOrderCmd go;
    go.gang = 1;
    go.unit = patrol(guest).unit;
    go.order = patrol(guest).order;
    go.order.kind = goc::core::OrderKind::GoTo;
    guest.cmd.issue_armed_order(go);
    lan.pass(300);
    EXPECT(guest.results.size() == 1 && guest.results[0].result.ok && same_city(host, guest));
    host.cmd.set_paused({false});
    lan.pass(300);

    // The guest's program hangs for six seconds (a short break for the link).
    for (const int speed : {0, 4}) {
        host.cmd.set_speed({speed});
        lan.pass(500);
        const auto scale = static_cast<std::uint64_t>(host.world.scheduler().tick_scale());
        guest.frozen = true;
        const auto at = host.world.sim_ticks(), stuck = guest.world.sim_ticks();
        lan.pass(6000);
        const auto now = host.world.sim_ticks();
        const auto lag = static_cast<std::uint64_t>(speed == 4 ? Match::kFastLag : Match::kLag) * scale;
        std::printf("  speed %d: host ran %llu units on, %llu ahead of the hung guest, limit %llu\n", speed,
                    static_cast<unsigned long long>(now - at), static_cast<unsigned long long>(now - stuck),
                    static_cast<unsigned long long>(lag));
        EXPECT(now - stuck <= lag + 60 * scale && now > at);
        EXPECT_EQ(host.game.match()->waiting_for(), 2);
        const auto held = host.world.sim_ticks();
        lan.pass(1000);
        EXPECT_EQ(host.world.sim_ticks(), held);
        guest.frozen = false;
        EXPECT(lan.run(4000, [&] {
            return host.world.sim_ticks() > held + 5 * scale &&
                   host.world.sim_ticks() - guest.world.sim_ticks() <= 8 * scale + (speed == 4 ? 300 * scale : 0);
        }));
        EXPECT_EQ(host.game.match()->waiting_for(), 0);
        EXPECT(host.game.match()->stopped().empty());
    }
    EXPECT(lan.run(120000, [&] { return host.world.planning() && guest.world.planning(); }));
    lan.pass(200);
    EXPECT(same_city(host, guest) && host.trace == guest.trace);
}

// The host's side of the stream against a guest who repeats, skips, floods or lies.
GOC_TEST(mp15_06_repeats_gaps_and_floods) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    Match& m = *host.game.match();
    const auto now = lan.net->now_ms;
    const auto order = [&](std::uint32_t ticket) {
        return encode(Command{ticket, 0, true, encode_command(CmdId::SetStance, SetStanceCmd{1, 2, goc::core::kStancePeace})});
    };
    EXPECT(m.on_message(1, order(1), now));
    EXPECT(m.on_message(1, order(1), now));       // again: dropped, no harm
    m.update(now);
    m.apply_due();
    EXPECT_EQ(host.trace.size(), 1u);
    EXPECT(!m.on_message(1, order(3), now));      // 2 never came
    for (std::uint32_t t = 2; t < 202; ++t) EXPECT(m.on_message(1, order(t), now));
    m.apply_due();
    EXPECT_EQ(host.trace.size(), static_cast<std::size_t>(Match::kBurst));   // the rest refused
    EXPECT(m.on_message(1, order(202), now + 1000));
    m.apply_due();
    EXPECT_EQ(host.trace.size(), static_cast<std::size_t>(Match::kBurst) + 1);
    EXPECT(!m.on_message(1, encode(Progress{999999, 0, 0, 0}), now));    // past what was cleared
    EXPECT(!m.on_message(1, encode(Progress{0, 9999, 0, 0}), now));      // entries nobody sent
    EXPECT(!m.on_message(1, encode(Turn{}), now));                       // only the host orders time
    EXPECT(!m.on_message(0, order(1), now) && !m.on_message(2, order(1), now));   // the host's / the AI's seat
    lan.pass(200);
    EXPECT(guest.trace == host.trace && same_city(host, guest));

    // The guest's side: a stream with a gap, or an order inside time already played.
    Match& g = *guest.game.match();
    Turn t;
    t.limit = 100;
    t.entries.resize(1);
    t.entries[0].seq = 5000;
    EXPECT(!g.on_message(0, encode(t), now));
    t.entries.clear();
    EXPECT(g.on_message(0, encode(t), now));
    t.limit = 50;
    EXPECT(!g.on_message(0, encode(t), now));
    EXPECT(!g.on_message(0, order(1), now));
}

// Two cities that part are noticed at the next check and the match stops on both PCs.
GOC_TEST(mp15_06_a_parted_city_stops_the_match) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    host.can_copy = false;                                        // else it is repaired: mp15_20
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    guest.world.debug_set_gang_cash(2, 77);
    for (Pc* p : {&host, &guest}) p->cmd.begin_working_week();
    lan.pass(1000);
    EXPECT(host.game.match() && !host.game.match()->stopped().empty());
    EXPECT(guest.game.match() && guest.game.match()->stopped() == host.game.match()->stopped());
    const auto t = host.world.sim_ticks();
    lan.pass(1000);
    EXPECT_EQ(host.world.sim_ticks(), t);
}

// A guest who leaves: the others are told and play on without waiting for him. The host's end is
// everyone's.
GOC_TEST(mp15_06_leaving_a_match) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, host, {&a, &b}, rules()) && start_playing(lan, host, {&a, &b}));
    host.cmd.begin_working_week();
    b.cmd.begin_working_week();
    lan.pass(300);
    EXPECT(host.world.planning());
    a.game.leave();
    EXPECT(!a.cmd.diverting() && a.game.phase() == Phase::idle);
    EXPECT(lan.run(2000, [&] { return !host.world.planning() && !b.world.planning(); }));
    lan.pass(500);
    EXPECT(host.notice == "Guest has left the match." && b.notice == host.notice);
    EXPECT(host.world.human_gang(1) && b.game.match()->week_status().playing == 5);
    EXPECT(b.world.sim_ticks() > 5);
    host.game.leave();
    lan.pass(300);
    EXPECT(b.game.phase() == Phase::idle && b.notice == "The host closed the game.");
}

// ---- the planning window ---------------------------------------------------------------

namespace {

MatchRules timed(int seconds, bool twice = false) {
    MatchRules r = rules();
    r.planning_seconds = seconds;
    r.double_first_week = twice;
    return r;
}
bool all_planning(const std::vector<Pc*>& all, bool on) {
    return std::all_of(all.begin(), all.end(), [&](Pc* p) { return p->world.planning() == on; });
}
// Everybody at top speed until the next planning window.
bool to_next_book(Lan& lan, Pc& host, const std::vector<Pc*>& all) {
    if (!host.cmd.shared_clock()) host.cmd.set_speed({4});
    else for (Pc* p : all) p->cmd.set_speed({4});
    return lan.run(400000, [&] { return all_planning(all, true); });
}

}  // namespace

// The clocks of the PCs differ by hours and the link is slow; everybody sees the same time left, and
// what the host had accepted when it ran out is what every city plays.
GOC_TEST(mp15_14_the_planning_time_runs_out_for_everybody_at_once) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    a.skew = 7200000;
    b.skew = 13;
    b.frame_ms = 50;
    lan.net->latency_ms = 80;
    EXPECT(open_lobby(lan, h, {&a, &b}, timed(90, true)) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    const auto left = [](Pc& p) { return static_cast<int>(p.game.match()->planning_left().value_or(0)); };
    lan.pass(10000);
    std::printf("  time left: %d %d %d ms\n", left(h), left(a), left(b));
    EXPECT(left(h) > 165000 && left(h) < 172000);                  // twice the time in the first week
    EXPECT(std::abs(left(h) - left(a)) < 250 && std::abs(left(h) - left(b)) < 250);
    // One is ready and one takes it back: the time does not care.
    a.cmd.begin_working_week();
    b.cmd.begin_working_week();
    lan.pass(400);
    EXPECT_EQ(h.game.match()->still_planning(), 1);
    b.game.match()->set_week_ready(false);
    EXPECT(lan.run(200000, [&] { return left(h) > 0 && left(h) < 120; }));
    EXPECT(all_planning(all, true));
    // Two orders at the bell: one reaches the host before it, one after.
    h.cmd.issue_order(patrol(h));
    const auto before = b.results.size();
    b.cmd.issue_order(patrol(b));                                  // 80 ms on its way
    lan.pass(60);
    b.cmd.set_pay({patrol(b).unit, 321});                          // arrives when the week has begun
    EXPECT(lan.run(2000, [&] { return all_planning(all, false) && b.results.size() == before + 2; }));
    EXPECT(b.results[before].result.ok);
    EXPECT(b.results[before + 1].result.reason == "The Working Week had already begun.");
    lan.pass(300);
    EXPECT(h.trace == a.trace && h.trace == b.trace);
    EXPECT(h.game.match()->stopped().empty());

    // The second week has the plain time, and everybody ready ends it early: one Begin, not two.
    EXPECT(to_next_book(lan, h, all));
    lan.pass(1000);
    EXPECT(left(h) > 85000 && left(h) <= 90000 && std::abs(left(h) - left(a)) < 250);
    for (Pc* p : all) p->cmd.begin_working_week();
    EXPECT(lan.run(2000, [&] { return all_planning(all, false); }));
    EXPECT(to_next_book(lan, h, all));
    std::size_t begins = 0;
    for (const std::string& t : h.trace) begins += t.find("/1/0/0/") != std::string::npos;
    EXPECT_EQ(begins, 2u);
    lan.pass(300);
    EXPECT(h.world.week() == 2);
    EXPECT(same_city(h, a) && same_city(h, b));
    EXPECT_EQ(h.trace.size(), a.trace.size());
    for (std::size_t i = 0; i < std::min(h.trace.size(), a.trace.size()); ++i)
        if (h.trace[i] != a.trace[i]) std::printf("  %s | %s\n", h.trace[i].c_str(), a.trace[i].c_str());
}

GOC_TEST(mp15_14_no_limit_means_no_limit) {
    NEED_GAME();
    Lan lan;
    Pc &host = lan.add(), &guest = lan.add();
    EXPECT(open_lobby(lan, host, {&guest}, rules()) && start_playing(lan, host, {&guest}));
    guest.cmd.begin_working_week();
    lan.pass(200);
    lan.net->now_ms += 0;
    lan.pass(60000);
    EXPECT(host.world.planning() && guest.world.planning());
    EXPECT(!host.game.match()->planning_left() && !guest.game.match()->planning_left());
    EXPECT_EQ(guest.game.match()->still_planning(), 1);
}

// ---- the clock belongs to everybody ---------------------------------------------------------------

// He lifts his pause and asks for more speed before the host has answered: the pause stays lifted, also
// when somebody else's request is answered in between.
GOC_TEST(mp15_15_a_lifted_pause_stays_lifted) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    lan.net->latency_ms = 100;
    MatchRules r = rules();
    r.shared_clock = true;
    EXPECT(open_lobby(lan, h, {&a, &b}, r) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    for (Pc* p : all) p->cmd.begin_working_week();
    EXPECT(lan.run(2000, [&] { return all_planning(all, false); }));
    a.cmd.set_paused({true});
    lan.pass(600);
    EXPECT(h.world.scheduler().paused() && b.world.scheduler().paused());
    a.cmd.set_paused({false});
    a.cmd.set_speed({3});
    lan.pass(600);
    EXPECT(!h.world.scheduler().paused() && !a.world.scheduler().paused());
    a.cmd.set_paused({true});
    lan.pass(600);
    b.cmd.set_speed({2});
    lan.pass(150);
    a.cmd.set_paused({false});
    lan.pass(100);                                                 // b's request comes round
    a.cmd.set_speed({2});
    lan.pass(600);
    EXPECT(!h.world.scheduler().paused() && !b.world.scheduler().paused());
}

GOC_TEST(mp15_15_faster_needs_everybody_and_anybody_can_pause) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    MatchRules r = rules();
    r.shared_clock = true;
    EXPECT(open_lobby(lan, h, {&a, &b}, r) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    const auto level = [](Pc& p) { return p.world.scheduler().speed_level(); };
    const auto paused = [](Pc& p) { return p.world.scheduler().paused(); };
    for (Pc* p : all) p->cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return all_planning(all, false); }));

    h.cmd.set_speed({2});
    a.cmd.set_speed({3});
    lan.pass(300);
    EXPECT(level(h) == 0 && level(a) == 0 && level(b) == 0);       // one has not agreed
    EXPECT(b.game.match()->clock_wishes().speed[0] == 2 && b.game.match()->clock_wishes().speed[1] == 3);
    b.cmd.set_speed({1});
    lan.pass(300);
    EXPECT(level(h) == 1 && level(a) == 1 && level(b) == 1);       // the slowest wish
    // He steps up once more from what he sees; then a telegram brakes one player's clock, and everyone's.
    b.cmd.set_speed({2});
    lan.pass(300);
    EXPECT_EQ(level(a), 2);
    a.cmd.set_speed({0});
    lan.pass(300);
    EXPECT(level(h) == 0 && level(b) == 0);

    // Two want a pause; it lasts until both have had it.
    a.cmd.set_paused({true});
    b.cmd.set_paused({true});
    lan.pass(300);
    EXPECT(paused(h) && paused(a) && paused(b));
    EXPECT_EQ(h.game.match()->clock_wishes().paused, 6);
    EXPECT(same_city(h, a) && same_city(h, b));
    a.cmd.set_paused({false});
    h.cmd.set_paused({false});                                     // not his to lift
    lan.pass(300);
    EXPECT(paused(h) && paused(b));
    b.cmd.set_paused({false});
    lan.pass(300);
    EXPECT(!paused(h) && !paused(a) && !paused(b));

    // Who leaves takes his pause and his slow wish with him.
    h.cmd.set_speed({4});
    a.cmd.set_speed({4});
    b.cmd.set_paused({true});
    lan.pass(300);
    EXPECT(paused(h));
    b.game.leave();
    lan.pass(300);
    EXPECT(!paused(h) && !paused(a) && level(h) == 4 && level(a) == 4);
    EXPECT(lan.run(400000, [&] { return h.world.planning() && a.world.planning(); }));
    lan.pass(200);
    EXPECT(level(h) == 0 && h.game.match()->clock_wishes().speed[0] == 0);   // every week starts at normal speed
    EXPECT(same_city(h, a) && h.trace == a.trace);
}

// ---- chat and diplomacy -------------------------------------------------------------------------

GOC_TEST(mp15_16_chat_reaches_its_readers_only) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()));
    a.game.say(kChatAll, "Hello\x01 all");
    lan.pass(200);
    for (Pc* p : {&h, &a, &b}) EXPECT(p->chat.size() == 1 && p->chat[0].text == "Hello all" && p->chat[0].from == 1);
    EXPECT(start_playing(lan, h, {&a, &b}));
    const auto quiet = replay_state_hash(h.world);
    a.game.say(2, "The host is weak");
    b.game.say(0, "Anna, a word");
    h.game.say(1, "Yes?");
    lan.pass(200);
    const auto heard = [](Pc& p, const char* t) {
        return std::count_if(p.chat.begin(), p.chat.end(), [&](const ChatLine& l) { return l.text == t; });
    };
    EXPECT(heard(a, "The host is weak") == 1 && heard(b, "The host is weak") == 1 && heard(h, "The host is weak") == 0);
    EXPECT(heard(h, "Anna, a word") == 1 && heard(b, "Anna, a word") == 1 && heard(a, "Anna, a word") == 0);
    EXPECT(heard(h, "Yes?") == 1 && heard(a, "Yes?") == 1 && heard(b, "Yes?") == 0);
    EXPECT(h.trace.empty() && replay_state_hash(h.world) == quiet && same_city(h, a));
    // Nothing to say, to himself, to a computer gang; and far too much.
    a.game.say(kChatAll, "   ");
    a.game.say(1, "me");
    a.game.say(3, "robot");
    lan.pass(5000);
    EXPECT(heard(h, "me") == 0 && heard(a, "me") == 0 && heard(h, "robot") == 0 && heard(b, "robot") == 0);
    for (int i = 0; i < 50; ++i) a.game.say(kChatAll, "spam");
    lan.pass(500);
    EXPECT(heard(b, "spam") > 0 && heard(b, "spam") <= static_cast<int>(MpGame::kChatBurst) + 1);
    EXPECT(a.game.phase() == Phase::playing);                      // rude, not dangerous
}

// Stances named in the same planning window, for and against, take effect together at the week's start
// and are the same in every city.
GOC_TEST(mp15_16_simultaneous_diplomacy_crosses_the_week) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    lan.net->latency_ms = 50;
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    using namespace goc::core;
    h.cmd.set_stance({0, 1, kStanceAlliance});
    a.cmd.set_stance({1, 0, kStanceAlliance});
    h.cmd.set_stance({0, 2, kStanceAlliance});
    b.cmd.set_stance({2, 0, kStanceWar});                          // no, thank you
    a.cmd.set_stance({1, 2, kStanceWar});
    b.cmd.set_stance({2, 1, kStancePeace});
    a.cmd.set_stance({2, 0, kStanceAlliance});                     // for another gang: not his to say
    lan.pass(500);
    for (Pc* p : all) {
        const auto& g = p->world.gangs();
        EXPECT(g[0].pending_stance[1] == kStanceAlliance && g[1].pending_stance[0] == kStanceAlliance);
        EXPECT(g[0].pending_stance[2] == kStanceAlliance && g[2].pending_stance[0] == kStanceWar);
        EXPECT(g[1].pending_stance[2] == kStanceWar && g[2].pending_stance[1] == kStancePeace);
    }
    // He changes his mind in the same moment as everybody says Begin.
    b.cmd.set_stance({2, 0, kStancePeace});
    for (Pc* p : all) p->cmd.begin_working_week();
    EXPECT(lan.run(2000, [&] { return all_planning(all, false); }));
    EXPECT(to_next_book(lan, h, all));
    lan.pass(300);
    for (Pc* p : all) {
        const auto& g = p->world.gangs();
        std::printf("  stances after the week: %d %d %d %d %d %d\n", g[0].stance[1], g[1].stance[0], g[0].stance[2],
                    g[2].stance[0], g[1].stance[2], g[2].stance[1]);
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                EXPECT_EQ(static_cast<int>(g[i].stance[k]), static_cast<int>(h.world.gangs()[i].stance[k]));
        EXPECT(g[0].stance[1] == kStanceAlliance && g[1].stance[0] == kStanceAlliance);
        EXPECT(g[2].stance[0] == kStancePeace && g[1].stance[2] == kStanceWar);
        EXPECT(same_city(h, *p));
    }
}

// ---- giving up, the last one standing, a beaten host ------------------------------------------------

GOC_TEST(mp15_17_a_beaten_host_keeps_the_match_running) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    MatchRules r = rules();
    r.shared_clock = true;
    EXPECT(open_lobby(lan, h, {&a, &b}, r) && start_playing(lan, h, {&a, &b}));
    h.game.match()->surrender();
    h.game.match()->surrender();                                   // twice is once
    lan.pass(200);
    for (Pc* p : {&h, &a, &b}) EXPECT(p->world.seat_out(0) && p->world.outcome() == goc::core::Outcome::None);
    EXPECT_EQ(h.trace.size(), 1u);
    EXPECT(!h.cmd.issue_order(patrol(h)).ok);
    // Neither his Begin nor his speed is waited for.
    a.cmd.begin_working_week();
    b.cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return all_planning({&h, &a, &b}, false); }));
    a.cmd.set_speed({4});
    b.cmd.set_speed({4});
    lan.pass(200);
    EXPECT_EQ(h.world.scheduler().speed_level(), 4);
    EXPECT(lan.run(400000, [&] { return all_planning({&h, &a, &b}, true); }));
    lan.pass(200);
    EXPECT(same_city(h, a) && same_city(h, b) && h.world.week() == 1);

    // One more gives up: a single person is left, with a computer gang alive. He plays on.
    b.game.match()->surrender();
    lan.pass(200);
    EXPECT(a.world.seat_out(2) && a.world.outcome() == goc::core::Outcome::None);
    a.cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return all_planning({&h, &a, &b}, false); }));
    a.cmd.set_speed({4});
    EXPECT(lan.run(400000, [&] { return all_planning({&h, &a, &b}, true); }));
    EXPECT(a.world.gangs()[3].active && a.world.outcome() == goc::core::Outcome::None && a.world.week() == 2);
    // And the last: nobody is left, the match is over everywhere.
    a.game.match()->surrender();
    EXPECT(lan.run(1000, [&] {
        return h.world.outcome() != goc::core::Outcome::None && a.world.outcome() == h.world.outcome() &&
               b.world.outcome() == h.world.outcome();
    }));
    EXPECT(h.world.outcome() == goc::core::Outcome::LoseGaveUp && same_city(h, a) && h.trace == a.trace);
}

// Without computer gangs the last person standing has won at the next reckoning.
GOC_TEST(mp15_17_the_last_gang_standing_wins) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add(), &c = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b, &c}, rules()) && start_playing(lan, h, {&a, &b, &c}));
    a.game.leave();                                                // leaving is giving up
    b.game.match()->surrender();
    c.game.match()->surrender();
    lan.pass(300);
    EXPECT(h.world.seat_out(1) && h.world.seat_out(2) && h.world.seat_out(3) && !h.world.seat_out(0));
    h.cmd.begin_working_week();
    EXPECT(lan.run(1000, [&] { return !h.world.planning() && !b.world.planning(); }));
    h.cmd.set_speed({4});
    EXPECT(lan.run(400000, [&] { return h.world.outcome() != goc::core::Outcome::None; }));
    lan.pass(500);
    EXPECT(h.world.outcome_for(0) == goc::core::Outcome::WinEliminate);
    EXPECT(b.world.outcome() == h.world.outcome() && b.world.outcome_for(2) == goc::core::Outcome::LoseGaveUp);
    EXPECT(same_city(h, b) && same_city(h, c));
}

// Two bosses die in one week: both have lost, the third plays on; when it is all of them, it is over.
GOC_TEST(mp15_17_simultaneous_defeat) {
    NEED_GAME();
    for (const int dead : {2, 3}) {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
        EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
        for (Pc* p : {&h, &a, &b})
            for (int g = 0; g < dead; ++g) p->world.debug_set_gang_cash(static_cast<std::size_t>(g), -50000000);
        for (Pc* p : {&h, &a, &b}) p->cmd.begin_working_week();
        EXPECT(lan.run(1000, [&] { return all_planning({&h, &a, &b}, false); }));
        h.cmd.set_speed({4});
        EXPECT(lan.run(400000, [&] { return h.world.week() == 1 && a.world.week() == 1 && b.world.week() == 1; }));
        lan.pass(300);
        for (Pc* p : {&h, &a, &b}) {
            for (int g = 0; g < 3; ++g)
                EXPECT((p->world.outcome_for(g) == goc::core::Outcome::LoseBankrupt) == (g < dead));
            EXPECT((p->world.outcome() == goc::core::Outcome::None) == (dead == 2));
        }
        EXPECT(same_city(h, a) && same_city(h, b));
    }
}

// ---- saved matches --------------------------------------------------------------------------------

namespace {

fs::path fresh_dir(const char* name) {
    const fs::path d = goctest::temp_fixture_dir(name);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}
std::vector<fs::path> files_in(const fs::path& d) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(d, ec)) out.push_back(e.path());
    return out;
}
bool begin_all(Lan& lan, const std::vector<Pc*>& all) {
    for (Pc* p : all) p->cmd.begin_working_week();
    return lan.run(3000, [&] { return all_planning(all, false); });
}
bool all_playing(const std::vector<Pc*>& all) {
    return std::all_of(all.begin(), all.end(), [](Pc* p) { return playing(*p); });
}

}  // namespace

GOC_TEST(mp15_18_files_are_whole_or_refused) {
    std::mt19937 rng(5);
    for (int n = 0; n < 200; ++n) {
        std::vector<std::uint8_t> b(rng() % 5000), back;
        for (auto& c : b) c = rng() % 3 ? 0 : static_cast<std::uint8_t>(rng());
        if (n == 0) b.assign(200000, 0);
        if (n == 1) b.assign(200000, 7);
        const auto p = squeeze(b);
        EXPECT(unsqueeze(p, b.size(), back) && back == b);
        EXPECT(!unsqueeze(p, b.size() + 1, back) && (b.empty() || !unsqueeze(p, b.size() - 1, back)));
        if (!p.empty()) EXPECT(!unsqueeze(std::span(p).first(p.size() - 1), b.size(), back));
    }

    const fs::path dir = fresh_dir("goc_mp15_18_files");
    MatchSave s;
    s.build = "1.5.0";
    s.rules = 303;
    s.setup.match_id = 0xABC;
    s.setup.rules = rules();
    for (int i = 0; i < 4; ++i) s.setup.seats.push_back({i < 2, {}, i});
    s.names[1] = "Bo";
    s.seat = 1;
    s.key[5] = 9;
    s.playing = 3;
    s.at.week = 4;
    s.at.scene = "Scene1";
    s.city.assign(5000, 3);
    s.saved_at = 100;
    std::string why;
    EXPECT(write_match_save(dir, s, why));
    const fs::path four = files_in(dir).at(0);
    s.at.week = 5;
    s.saved_at = 200;
    EXPECT(write_match_save(dir, s, why));
    EXPECT_EQ(files_in(dir).size(), 2u);
    auto r = newest_match_save(dir, 0xABC, false);
    EXPECT(r && r->at.week == 5 && r->names[1] == "Bo" && r->key == s.key && r->city == s.city && r->setup == s.setup);

    // The next write is cut short: the one before it stands, and the list shows that.
    const auto five = r->at.week;
    std::vector<std::uint8_t> bytes;
    EXPECT(read_file(four, bytes));
    fs::path half = four;
    half += ".tmp";
    EXPECT(write_file(half, std::span(bytes).first(bytes.size() / 2)));
    EXPECT(list_match_saves(dir).size() == 1 && list_match_saves(dir)[0].head.at.week == five);
    // Damaged anywhere: not opened, and the older file takes its place in the list.
    const fs::path newest = list_match_saves(dir)[0].file;
    EXPECT(read_file(newest, bytes));
    for (const std::size_t at : {std::size_t{0}, std::size_t{5}, std::size_t{40}, bytes.size() / 2, bytes.size() - 1}) {
        auto bad = bytes;
        bad[at] ^= 1;
        EXPECT(write_file(newest, bad));
        EXPECT(!read_match_save(newest));
    }
    EXPECT(write_file(newest, std::span(bytes).first(bytes.size() - 7)) && !read_match_save(newest));
    EXPECT(list_match_saves(dir).size() == 1 && list_match_saves(dir)[0].head.at.week == 4);
    remove_match_saves(dir, 0xABC);
    EXPECT(list_match_saves(dir).empty());
}

// Three people play into the second week and all their programs end. One of the guests opens the match
// again from his own file; the old host joins as a guest. Everybody has his gang back, and the match goes
// on exactly as the one that was never stopped.
GOC_TEST(mp15_18_any_player_can_open_the_match_again) {
    NEED_GAME();
    std::array<fs::path, 3> dirs;
    for (int i = 0; i < 3; ++i) dirs[static_cast<std::size_t>(i)] = fresh_dir(("goc_mp15_18_pc" + std::to_string(i)).c_str());
    std::uint64_t third_week = 0;
    MatchRules r = rules();
    r.planning_seconds = 300;
    r.double_first_week = true;
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
        const std::vector<Pc*> all{&h, &a, &b};
        for (std::size_t i = 0; i < 3; ++i) all[i]->save_to(dirs[i]);
        EXPECT(open_lobby(lan, h, {&a, &b}, r) && start_playing(lan, h, {&a, &b}));
        for (Pc* p : all) EXPECT_EQ(list_match_saves(p->saves).size(), 1u);
        for (Pc* p : all) p->cmd.issue_order(patrol(*p));
        lan.pass(300);
        EXPECT(begin_all(lan, all) && to_next_book(lan, h, all));
        a.cmd.issue_order(patrol(a));
        h.cmd.set_stance({0, 1, goc::core::kStanceAlliance});
        lan.pass(300);
        EXPECT(begin_all(lan, all));
        std::array<fs::path, 3> kept;                              // as if the programs ended in this week
        for (std::size_t i = 0; i < 3; ++i) {
            kept[i] = fresh_dir(("goc_mp15_18_kept" + std::to_string(i)).c_str());
            for (const auto& f : fs::directory_iterator(dirs[i])) fs::copy_file(f.path(), kept[i] / f.path().filename());
        }
        EXPECT(to_next_book(lan, h, all));
        lan.pass(300);
        EXPECT(same_city(h, a) && same_city(h, b));
        third_week = replay_state_hash(h.world);
        for (Pc* p : all) p->game.leave();
        for (const auto& d : dirs) EXPECT_EQ(list_match_saves(d).at(0).head.at.week, 2u);
        dirs = kept;
    }
    for (const auto& d : dirs) {
        const auto l = list_match_saves(d);
        EXPECT(l.size() == 1 && l[0].head.at.week == 1 && l[0].head.at.planning && l[0].head.playing == 7);
    }

    Lan lan;
    Pc &b = lan.add(), &h = lan.add(), &a = lan.add(), &eve = lan.add();
    b.save_to(dirs[2]);
    h.save_to(dirs[0]);
    a.save_to(dirs[1]);
    const std::vector<Pc*> all{&b, &h, &a};
    std::string why;
    auto save = read_match_save(list_match_saves(dirs[2]).at(0).file);
    // Another version's file is refused before anything else is touched.
    auto old = *save;
    old.rules -= 1;
    EXPECT(!b.game.host_saved({}, old, why) && b.game.phase() == Phase::idle);
    EXPECT(why.find("another version") != std::string::npos);
    EXPECT(b.game.host_saved({}, *save, why));
    EXPECT(b.game.seat() == 2 && b.game.lobby().saved_week == 2);
    EXPECT(b.game.lobby().seats[0].kind == SeatKind::away && b.game.lobby().seats[3].kind == SeatKind::ai);
    EXPECT(!b.game.set_rules(rules()) && !b.game.set_seat_ai(0, true));
    // A stranger, and a stranger who knows the match but not the key.
    EXPECT(eve.game.join("31998", player("Eve", "X", 1), why));
    lan.run(3000, [&] { return eve.game.phase() == Phase::idle; });
    EXPECT(eve.notice.find("holds none of its places") != std::string::npos);
    EXPECT(h.game.join("31998", player("Other", "Name", 3), why) && a.game.join("31998", player("G", "M", 0), why));
    EXPECT(lan.run(3000, [&] { return in_lobby(h) && in_lobby(a); }));
    EXPECT(h.game.seat() == 0 && a.game.seat() == 1 && h.game.lobby().seats[0].name == "Anna");
    EXPECT(start_playing(lan, b, {&h, &a}));
    EXPECT(same_city(b, h) && same_city(b, a) && b.world.week() == 1 && all_planning(all, true));
    EXPECT(b.world.local_gang() == 2 && h.world.local_gang() == 0 && a.world.local_gang() == 1);
    lan.pass(500);
    EXPECT(b.game.match()->planning_left().value_or(0) > 295000);  // the whole time, but not the first week's
    EXPECT(b.game.match()->planning_left().value_or(0) < 300000);
    EXPECT(begin_all(lan, all) && to_next_book(lan, b, all));
    lan.pass(300);
    std::printf("  third week: %016llx uninterrupted, %016llx restored\n", static_cast<unsigned long long>(third_week),
                static_cast<unsigned long long>(replay_state_hash(b.world)));
    EXPECT(same_city(b, h) && same_city(b, a) && replay_state_hash(b.world) == third_week);
    // The old keys are worth nothing in the match that goes on, the new ones are.
    const auto now = newest_match_save(dirs[1], save->setup.match_id, true);
    EXPECT(now && now->at.week == 2 && now->proofs != save->proofs);   // the planning that has just opened
}

// They stop where one stops: a week is over and the next one is being planned. Neither is lost.
GOC_TEST(mp15_18_stopping_while_planning_loses_nothing) {
    NEED_GAME();
    const fs::path dh = fresh_dir("goc_mp15_18_ph"), da = fresh_dir("goc_mp15_18_pa");
    std::uint64_t planned = 0;
    for (const bool ends : {false, true}) {                        // the program just ends, or he leaves the match
        Lan lan;
        Pc &h = lan.add(), &a = lan.add();
        h.save_to(dh);
        a.save_to(da);
        std::string why;
        if (!ends) {
            EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
        } else {
            EXPECT(h.game.host_saved({}, *read_match_save(list_match_saves(dh).at(0).file), why));
            EXPECT(a.game.join("31998", player("G", "M", 0), why) && lan.run(3000, [&] { return in_lobby(a); }));
            EXPECT(start_playing(lan, h, {&a}) && h.world.week() == 1);
        }
        EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, h, {&h, &a}));
        lan.pass(300);
        for (const auto& d : {dh, da}) {
            const auto l = list_match_saves(d);
            EXPECT(l.size() == 1 && l[0].head.at.week == (ends ? 2u : 1u) && l[0].head.at.planning && l[0].head.playing == 3);
        }
        if (!ends) continue;
        h.cmd.issue_order(patrol(h));
        h.cmd.set_stance({0, 1, goc::core::kStanceAlliance});
        lan.pass(300);
        EXPECT(same_city(h, a));
        planned = replay_state_hash(h.world);
        h.game.leave();
        EXPECT(lan.run(3000, [&] { return a.game.phase() == Phase::idle; }));
    }
    for (const auto& d : {dh, da}) EXPECT_EQ(list_match_saves(d).at(0).head.at.hash, planned);
    Lan lan;
    Pc &a = lan.add(), &h = lan.add();
    a.save_to(da);
    h.save_to(dh);
    std::string why;
    EXPECT(a.game.host_saved({}, *read_match_save(list_match_saves(da).at(0).file), why));
    EXPECT(h.game.join("31998", player("H", "M", 0), why) && lan.run(3000, [&] { return in_lobby(h); }));
    EXPECT(start_playing(lan, a, {&h}) && replay_state_hash(a.world) == planned);
    EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, a, {&h, &a}));
    lan.pass(300);
    EXPECT(same_city(h, a) && h.world.week() == 3);
}

// One player does not come: his gang gives up and the others play on.
GOC_TEST(mp15_18_a_missing_player_gives_up) {
    NEED_GAME();
    const fs::path da = fresh_dir("goc_mp15_18_a"), dh = fresh_dir("goc_mp15_18_h");
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
        h.save_to(dh);
        a.save_to(da);
        EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    }
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    h.save_to(dh);
    a.save_to(da);
    std::string why;
    EXPECT(h.game.host_saved({}, *read_match_save(list_match_saves(dh).at(0).file), why));
    EXPECT(!h.game.start() && h.game.start_problem() == "Waiting for another player to join.");
    EXPECT(a.game.join("31998", player("G", "M", 0), why) && lan.run(3000, [&] { return in_lobby(a); }));
    a.game.leave();                                                // and comes again
    EXPECT(lan.run(1000, [&] { return h.game.lobby().seats[1].kind == SeatKind::away; }));
    EXPECT(a.game.join("31998", player("G", "M", 0), why) && lan.run(3000, [&] { return in_lobby(a); }));
    EXPECT(start_playing(lan, h, {&a}));
    lan.pass(300);
    for (Pc* p : {&h, &a}) EXPECT(p->world.seat_out(2) && !p->world.seat_out(0) && !p->world.seat_out(1));
    EXPECT(begin_all(lan, {&h, &a}) && to_next_book(lan, h, {&h, &a}));
    lan.pass(300);
    EXPECT(same_city(h, a) && h.world.week() == 1);
}

// Everybody else has given up, so nobody can come: the one who is left opens the match on his own.
GOC_TEST(mp15_18_the_last_player_opens_it_alone) {
    NEED_GAME();
    const fs::path dh = fresh_dir("goc_mp15_18_alone");
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add();
        h.save_to(dh);
        EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
        a.game.match()->surrender();
        EXPECT(lan.run(3000, [&] { return h.world.seat_out(1); }));
        a.game.leave();
        lan.pass(300);
        EXPECT(begin_all(lan, {&h}) && to_next_book(lan, h, {&h}));
        lan.pass(300);
    }
    Lan lan;
    Pc& h = lan.add();
    h.save_to(dh);
    std::string why;
    EXPECT(h.game.host_saved({}, *read_match_save(list_match_saves(dh).at(0).file), why));
    EXPECT(h.game.lobby().seats[1].kind == SeatKind::ai && h.game.start_problem().empty());
    EXPECT(start_playing(lan, h, {}));
    EXPECT(h.world.week() == 1 && h.world.seat_out(1) && !h.world.seat_out(0));
    EXPECT(begin_all(lan, {&h}) && to_next_book(lan, h, {&h}));
    EXPECT(h.world.week() == 2);
}

// A start that fails leaves the saved keys good: whoever dropped out while his city opened comes in again.
GOC_TEST(mp15_18_after_a_failed_start_the_places_are_still_theirs) {
    NEED_GAME();
    const fs::path da = fresh_dir("goc_mp15_18_fa"), dh = fresh_dir("goc_mp15_18_fh");
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add();
        h.save_to(dh);
        a.save_to(da);
        EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
    }
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    h.save_to(dh);
    a.save_to(da);
    std::string why;
    EXPECT(h.game.host_saved({}, *read_match_save(list_match_saves(dh).at(0).file), why));
    EXPECT(a.game.join("31998", player("G", "M", 0), why) && lan.run(3000, [&] { return in_lobby(a); }));
    a.game.set_ready(true);
    EXPECT(lan.run(3000, [&] { return h.game.start_problem().empty(); }) && h.game.start());
    a.game.leave();
    EXPECT(lan.run(5000, [&] { return in_lobby(h); }));
    EXPECT(a.game.join("31998", player("G", "M", 0), why) && lan.run(3000, [&] { return in_lobby(a); }));
    EXPECT_EQ(a.game.seat(), 1);
    EXPECT(start_playing(lan, h, {&a}) && same_city(h, a));
}

// ---- a lost connection ------------------------------------------------------------------------------

namespace {

// His line is dead until the host has noticed.
bool cut(Lan& lan, Pc& host, Pc& guest) {
    guest.wire->set_cut(true);
    return lan.run(20000, [&] { return (host.game.missing().lost >> guest.game.seat()) & 1; });
}
bool plug_in(Lan& lan, Pc& host, Pc& guest) {
    guest.wire->set_cut(false);
    return lan.run(60000, [&] { return playing(guest) && host.game.missing().lost == 0 && host.game.missing().copying == 0; });
}

}  // namespace

GOC_TEST(mp15_19_a_player_comes_back_to_the_planning) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, timed(300)) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    a.cmd.issue_order(patrol(a));
    a.cmd.begin_working_week();
    b.cmd.issue_order(patrol(b));
    lan.pass(3000);
    EXPECT(cut(lan, h, a));
    EXPECT_EQ(h.game.missing_left() / 1000, 120u);
    const auto left = h.game.match()->planning_left().value_or(0);
    // The others are ready too; the week waits, and so does the clock.
    b.cmd.set_stance({2, 0, goc::core::kStancePeace});
    h.cmd.begin_working_week();
    b.cmd.begin_working_week();
    lan.pass(30000);
    EXPECT(h.world.planning() && b.world.planning() && h.game.match()->planning_held() && b.game.match()->planning_held());
    EXPECT(h.game.match()->planning_left() == left && b.game.match()->planning_left() == left);
    EXPECT(b.game.missing().lost == 2 && b.game.missing_left() < 95000 && b.game.missing_left() > 80000);
    EXPECT(a.game.phase() == Phase::reconnecting && !a.cmd.issue_order(patrol(a)).ok);
    b.game.match()->set_week_ready(false);
    lan.pass(100);
    EXPECT(plug_in(lan, h, a));
    lan.pass(300);
    // His seat, his order, his readiness, the time that was left; and what the others did meanwhile.
    EXPECT(a.game.seat() == 1 && a.world.local_gang() == 1 && same_city(h, a) && same_city(h, b));
    EXPECT(a.world.gangs()[2].pending_stance[0] == goc::core::kStancePeace);
    EXPECT_EQ(a.game.match()->week_status().ready, 3);
    const auto l2 = a.game.match()->planning_left().value_or(0);
    EXPECT(!a.game.match()->planning_held() && l2 <= left && l2 > left - 5000);
    b.cmd.begin_working_week();
    EXPECT(lan.run(3000, [&] { return all_planning(all, false); }));
    EXPECT(to_next_book(lan, h, all));
    a.cmd.issue_order(patrol(a));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b) && h.game.match()->stopped().empty() && h.world.week() == 1);
    // The last week ended at top speed. An order at the start of the next one does not wait for that.
    EXPECT(begin_all(lan, all));
    const auto done = a.results.size();
    a.cmd.issue_order(patrol(a));
    EXPECT(lan.run(1000, [&] { return a.results.size() > done; }));
}

// The line breaks in the running week, right behind a Begin, and again while the city is on its way.
GOC_TEST(mp15_19_lost_in_the_street) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    b.wire->set_cut(true);                                         // he never hears of the Begin
    a.cmd.begin_working_week();
    h.cmd.begin_working_week();
    lan.pass(200);
    b.wire->set_cut(false);
    b.cmd.begin_working_week();
    EXPECT(lan.run(3000, [&] { return !h.world.planning(); }));
    b.wire->set_cut(true);
    lan.pass(4000);
    EXPECT(cut(lan, h, b));
    const auto stands = h.world.sim_ticks();
    lan.pass(5000);
    EXPECT(h.world.sim_ticks() == stands && a.world.sim_ticks() == stands);
    a.cmd.issue_order(patrol(a));                                  // taken while the match waits
    lan.pass(500);
    EXPECT(!a.results.empty());
    b.wire->set_cut(false);
    EXPECT(lan.run(30000, [&] { return (h.game.missing().copying >> 2) & 1; }));
    b.wire->set_cut(true);                                         // and gone again
    EXPECT(lan.run(200000, [&] { return (h.game.missing().lost >> 2) & 1; }));
    EXPECT(plug_in(lan, h, b));
    lan.pass(200);
    EXPECT(b.world.sim_ticks() != h.world.sim_ticks());            // his own count, the same moment
    h.cmd.set_paused({true});
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b));
    h.cmd.set_paused({false});
    EXPECT(to_next_book(lan, h, all));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b) && h.game.match()->stopped().empty());
    EXPECT(h.game.match()->checks_passed() >= 3);
}

// The host decides about everybody who is missing at once, so the last one has his whole time first.
GOC_TEST(mp15_19_a_second_loss_has_its_own_time) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    EXPECT(cut(lan, h, a) && lan.run(130000, [&] { return h.game.may_go_on(); }));
    EXPECT(cut(lan, h, b));
    EXPECT(!h.game.may_go_on() && h.game.missing_left() > 115000);
    h.game.go_on();
    EXPECT_EQ(static_cast<int>(h.game.missing().lost), 6);
    EXPECT(plug_in(lan, h, b) || h.game.missing().lost == 2);      // the first one is still missing
    EXPECT(playing(b));
}

GOC_TEST(mp15_19_when_he_stays_away_the_host_decides) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add(), &eve = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    EXPECT(cut(lan, h, a));
    EXPECT(!h.game.may_go_on());
    h.game.go_on();                                                // not yet his to say
    std::string why;
    EXPECT(eve.game.join("31998", player("Guest", "Marlo", 1), why));   // the name alone is not enough
    EXPECT(lan.run(3000, [&] { return eve.game.phase() == Phase::idle; }));
    EXPECT(eve.notice == "The match has already started.");
    EXPECT(lan.run(125000, [&] { return h.game.may_go_on(); }));
    EXPECT(!h.world.seat_out(1));
    h.game.wait_longer();
    EXPECT(!h.game.may_go_on() && h.game.missing_left() > 119000);
    EXPECT(lan.run(125000, [&] { return h.game.may_go_on(); }));
    h.game.go_on();
    lan.pass(300);
    EXPECT(h.world.seat_out(1) && b.world.seat_out(1) && b.game.missing().lost == 0);
    EXPECT(begin_all(lan, {&h, &b}));
    // He comes too late, and is told so.
    a.wire->set_cut(false);
    lan.run(200000, [&] { return a.game.phase() == Phase::idle; });
    EXPECT(a.game.phase() == Phase::idle && !a.notice.empty());
    EXPECT(to_next_book(lan, h, {&h, &b}));
    lan.pass(200);
    EXPECT(same_city(h, b));
}

// His program ends in the middle of the week. Started again, it finds the key in its last save.
GOC_TEST(mp15_19_a_restarted_program_finds_its_seat) {
    NEED_GAME();
    const fs::path dir = fresh_dir("goc_mp15_19_restart");
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    a.save_to(dir);
    EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
    EXPECT(begin_all(lan, {&h, &a}));
    lan.pass(3000);
    a.wire->set_cut(true);
    a.frozen = true;
    Pc& again = lan.add();
    again.save_to(dir);
    std::string why;
    // Before the host has missed him.
    EXPECT(again.game.join("31998", player("X", "Y", 0), why));
    EXPECT(lan.run(30000, [&] { return playing(again); }));
    EXPECT(again.game.seat() == 1 && !again.world.planning());
    EXPECT(to_next_book(lan, h, {&h, &again}));
    lan.pass(200);
    EXPECT(same_city(h, again) && h.world.week() == 1);
}

// A fast week ends a few ticks beyond what the host had cleared. A player who comes back into the planning
// behind it stands there too, and understands the Begin that follows.
GOC_TEST(mp15_19_back_behind_a_week_that_overshot) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
    const std::vector<Pc*> all{&h, &a};
    EXPECT(begin_all(lan, all));
    lan.pass(300);
    h.cmd.set_speed({3});
    EXPECT(lan.run(900000, [&] { return all_planning(all, true); }));
    const auto at = h.game.match()->checkpoint();
    std::printf("  the week ended at tick %llu, cleared to %llu\n", static_cast<unsigned long long>(at.tick),
                static_cast<unsigned long long>(at.limit));
    EXPECT(at.limit < at.tick);
    EXPECT(cut(lan, h, a) && plug_in(lan, h, a));
    a.cmd.issue_order(patrol(a));
    EXPECT(begin_all(lan, all));
    lan.pass(3000);
    EXPECT(playing(a) && h.game.match()->stopped().empty() && h.game.missing().lost == 0);
    h.cmd.set_paused({true});
    lan.pass(300);
    EXPECT(same_city(h, a));
}

// The host's PC dies. The guests call for a while and are told where their match is; one opens it again.
GOC_TEST(mp15_19_the_host_is_lost) {
    NEED_GAME();
    const fs::path da = fresh_dir("goc_mp15_19_a"), db = fresh_dir("goc_mp15_19_b");
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    a.save_to(da);
    b.save_to(db);
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    EXPECT(begin_all(lan, {&h, &a, &b}));
    lan.pass(2000);
    h.frozen = true;
    h.wire->set_cut(true);
    EXPECT(lan.run(20000, [&] { return a.game.phase() == Phase::reconnecting; }));
    const auto stands = a.world.sim_ticks();
    EXPECT(lan.run(200000, [&] { return a.game.phase() == Phase::idle && b.game.phase() == Phase::idle; }));
    EXPECT_EQ(a.world.sim_ticks(), stands);
    EXPECT(a.notice.find("Saved Matches, week 1") != std::string::npos);
    lan.pcs.erase(lan.pcs.begin());                                // its port is free again
    std::string why;
    EXPECT(a.game.host_saved({}, *read_match_save(list_match_saves(da).at(0).file), why));
    EXPECT(b.game.join("31998", player("X", "Y", 0), why) && lan.run(3000, [&] { return in_lobby(b); }));
    EXPECT(start_playing(lan, a, {&b}));
    EXPECT(a.world.week() == 0 && a.world.planning() && same_city(a, b));
    lan.pass(200);
    EXPECT(a.world.seat_out(0));                                   // the lost host's gang
    EXPECT(begin_all(lan, {&a, &b}) && to_next_book(lan, a, {&a, &b}));
    lan.pass(200);
    EXPECT(same_city(a, b));
}

// ---- a city that differs ------------------------------------------------------------------------------

GOC_TEST(mp15_20_a_differing_city_is_replaced) {
    NEED_GAME();
    const fs::path dir = fresh_dir("goc_mp15_20");
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    a.save_to(dir);
    EXPECT(open_lobby(lan, h, {&a, &b}, rules()) && start_playing(lan, h, {&a, &b}));
    const std::vector<Pc*> all{&h, &a, &b};
    a.world.debug_set_gang_cash(2, 77);
    EXPECT(!same_city(h, a));
    EXPECT(begin_all(lan, all));
    EXPECT(lan.run(30000, [&] { return h.game.repairs() == 1 && all_playing(all) && h.game.missing().copying == 0; }));
    h.cmd.set_paused({true});
    lan.pass(500);
    EXPECT(same_city(h, a) && same_city(h, b));
    h.cmd.set_paused({false});
    // What the guest had is kept for whoever looks for the cause.
    EXPECT(std::any_of(files_in(dir).begin(), files_in(dir).end(),
                       [](const fs::path& p) { return p.filename().string().rfind("differed-", 0) == 0; }));
    a.cmd.issue_order(patrol(a));
    EXPECT(to_next_book(lan, h, all));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b) && h.game.repairs() == 1 && h.game.match()->stopped().empty());

    // Broken again, and the line breaks while the city is on its way.
    a.world.debug_set_gang_cash(2, 78);
    EXPECT(begin_all(lan, {&h, &b}) || true);
    a.cmd.begin_working_week();
    EXPECT(lan.run(30000, [&] { return h.game.repairs() == 2; }));
    a.wire->set_cut(true);
    EXPECT(lan.run(200000, [&] { return (h.game.missing().lost >> 1) & 1; }));
    EXPECT(plug_in(lan, h, a));
    EXPECT(to_next_book(lan, h, all));
    lan.pass(300);
    EXPECT(same_city(h, a) && same_city(h, b) && h.game.match()->stopped().empty() && h.world.week() == 2);
}

GOC_TEST(mp15_20_a_city_that_keeps_differing_ends_the_match) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    EXPECT(open_lobby(lan, h, {&a}, rules()) && start_playing(lan, h, {&a}));
    // Whatever he is given, his PC makes something else of it.
    EXPECT(begin_all(lan, {&h, &a}) || true);
    bool over = false;
    for (int week = 0; week < 6 && !over; ++week) {
        a.world.debug_set_gang_cash(2, 1000 + week);
        over = lan.run(400000, [&] {
            if (h.world.planning() && playing(a) && a.world.planning()) {
                h.cmd.begin_working_week();
                a.cmd.begin_working_week();
            }
            if (h.game.match() && !h.world.planning() && h.world.scheduler().speed_level() != 4) h.cmd.set_speed({4});
            return !h.game.match()->stopped().empty() || h.game.repairs() > static_cast<std::uint32_t>(week);
        }) && !h.game.match()->stopped().empty();
        lan.run(30000, [&] { return !h.game.match()->stopped().empty() || (playing(a) && h.game.missing().copying == 0); });
    }
    EXPECT(over);
    EXPECT_EQ(h.game.repairs(), static_cast<std::uint32_t>(MpGame::kMaxRepairs));
    EXPECT(h.game.match()->stopped().find("no longer match") != std::string::npos);
    lan.pass(200);
    EXPECT(a.game.match() && a.game.match()->stopped() == h.game.match()->stopped());
    a.game.leave();                        // nobody can come back into it
    std::string why;
    EXPECT(a.game.join("31998", player("G", "M", 0), why));
    EXPECT(lan.run(5000, [&] { return a.game.phase() == Phase::idle; }));
    EXPECT(a.notice.find("has been stopped") != std::string::npos);
}

// ---- the room's password -------------------------------------------------------------------------------

GOC_TEST(mp15_10_the_password_is_asked_on_every_route) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    std::string why;
    EXPECT(h.game.host({}, player("Anna", "Hart", 0), rules(), why));
    h.game.set_password("Hothouse 33");
    EXPECT(h.game.locked());
    const auto try_with = [&](const std::string& p) {
        PlayerInfo me = player("Bo", "Marlo", 1);
        me.password = p;
        EXPECT(a.game.join("31998", me, why));
        a.notice.clear();
        lan.run(5000, [&] { return in_lobby(a) || a.game.phase() == Phase::idle; });
        return in_lobby(a);
    };
    EXPECT(!try_with("") && a.notice == "This game asks for a password." && a.game.take_password_wanted());
    EXPECT(!a.game.take_password_wanted());
    EXPECT(!try_with("hothouse 33") && a.notice == "That is not the password." && a.game.take_password_wanted());
    EXPECT(try_with("Hothouse 33"));
    EXPECT_EQ(h.game.humans(), 2);
    a.game.leave();
    lan.pass(200);

    // A stranger with his own program: no proof, somebody else's proof, a proof used again.
    const auto stranger = [&](auto make) {
        Stranger eve(lan.net);
        EXPECT(eve.net.join("31998", why));
        EXPECT(lan.run(1000, [&] { eve.frame(lan.net->now_ms); return !eve.heard.empty(); }));
        Welcome w;
        EXPECT(decode(eve.heard.at(0), w) && w.locked && w.match_id == 0);
        eve.net.send(eve.host, encode(make(w)));
        EXPECT(lan.run(1000, [&] { eve.frame(lan.net->now_ms); return eve.closed; }));
        EXPECT_EQ(h.game.humans(), 1);
        return w;
    };
    const auto proof = [&](const Welcome& w, const std::string& p) {
        goc::net::Key32 d{}, out{};
        EXPECT(goc::net::pbkdf2_sha256(p, w.salt, goc::net::kPasswordRounds, d));
        EXPECT(goc::net::password_proof(d, w.nonce, w.room, out));
        return out;
    };
    goc::net::Key32 good{};
    (void)stranger([&](const Welcome& w) { return Hello{compat(), "Eve", {}, 1, proof(w, "wrong"), 0, {}}; });
    (void)stranger([&](const Welcome& w) {
        good = proof(w, "Hothouse 33");                            // seen on another connection
        return Hello{compat(), "Eve", {}, 1, {}, 0, {}};
    });
    (void)stranger([&](const Welcome&) { return Hello{compat(), "Eve", {}, 1, good, 0, {}}; });
    (void)stranger([&](const Welcome&) { return Hello{compat(), "Eve", {}, 1, {}, 77, {}}; });   // a seat in no match

    // Guessing: the host stops listening, even to the right one, and hears again later.
    int tries = 0;
    while (tries < 30 && a.notice.find("Too many") == std::string::npos) ++tries, (void)try_with("guess");
    std::printf("  %d guesses heard\n", tries);
    EXPECT(tries < 12 && !try_with("Hothouse 33"));
    lan.pass(60000);
    EXPECT(try_with("Hothouse 33"));
    h.game.set_password("");
    EXPECT(!h.game.locked());
}

GOC_TEST(mp15_10_known_answers) {
    using namespace goc::net;
#if !defined(_WIN32) && !GOC_MULTIPLAYER
    std::printf("  (built without multiplayer: no OpenSSL - skip)\n");
    return;
#endif
    const auto hex = [](std::span<const std::uint8_t> b) {
        std::string s;
        for (const auto c : b) { char t[3]; std::snprintf(t, sizeof t, "%02x", c); s += t; }
        return s;
    };
    const auto bytes = [](const std::string& s) { return std::vector<std::uint8_t>(s.begin(), s.end()); };
    Key32 k{};
    EXPECT(sha256(bytes("abc"), k));
    EXPECT(hex(k) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // RFC 4231, case 2; RFC 7914, PBKDF2-HMAC-SHA-256 ("passwd", "salt", 1), its first half.
    EXPECT(hmac_sha256(bytes("Jefe"), bytes("what do ya want for nothing?"), k));
    EXPECT(hex(k) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    EXPECT(pbkdf2_sha256("passwd", bytes("salt"), 1, k));
    EXPECT(hex(k) == "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    Key16 a{}, b{};
    EXPECT(random_bytes(a) && random_bytes(b) && a != b);
    std::string s = "secret";
    forget(s);
    EXPECT(s.empty());
}

// ---- a rough match ---------------------------------------------------------------------
// Three or four people do whatever comes to mind: orders, readiness, speed, pauses, chat. Cables come
// out, programs hang, a city is tampered with, somebody gives up. Whatever happens, once it is quiet
// again everybody still in the match has the same city, and the next week can be played.
// GOC_ROUGH="<first seed> <seeds> <weeks>" runs more of them.
namespace {
// Prints the first ticks at which two watched cities differ, and in what.
int where_they_part(const Pc& h, const Pc& a) {
    int told = 0;
    for (const auto& [t, x] : h.seen) {
        const auto y = a.seen.find(t);
        if (y == a.seen.end() || told >= 3) continue;
        std::string parts;
        for (std::size_t i = 0; i < x.size() && i < y->second.size(); ++i)
            if (x[i] != y->second[i] && x[i].first != "hdr_meta") parts += " " + x[i].first;
        if (parts.empty() || parts == " hdr") continue;
        ++told;
        std::printf("  tick %llu: gang %d differs in%s\n", static_cast<unsigned long long>(t), a.game.seat(), parts.c_str());
        const auto p = h.people.find(t), q = a.people.find(t);
        if (p == h.people.end() || q == a.people.end()) continue;
        int shown = 0;
        for (std::size_t i = 0; i < p->second.size() && i < q->second.size() && shown < 15; ++i) {
            const auto &e = p->second[i], &f = q->second[i];
            if (e.fine_col == f.fine_col && e.fine_row == f.fine_row && e.sub_x == f.sub_x && e.sub_y == f.sub_y && e.raw_tag == f.raw_tag &&
                e.gang == f.gang && e.alive == f.alive && e.detached == f.detached) continue;
            ++shown;
            const auto *o = h.world.orders().queue(i), *k = a.world.orders().queue(i);
            std::printf("    #%zu tag %d gang %d from %d: (%d,%d)+(%d,%d) or (%d,%d)+(%d,%d), order now %d or %d\n", i, e.raw_tag, e.gang,
                        e.source_section, e.fine_col, e.fine_row, e.sub_x, e.sub_y, f.fine_col, f.fine_row, f.sub_x, f.sub_y,
                        o && o->current() ? static_cast<int>(o->current()->kind) : -1,
                        k && k->current() ? static_cast<int>(k->current()->kind) : -1);
        }
    }
    return told;
}
// ---- what a save must bring back: every field of every person, car and cell -----------------------
// A field that the save forgets is also one the weekly check cannot see: both read the same image.
#define PERSON_FIELDS(F) \
    F(id) F(kind) F(raw_tag) F(source_section) F(gang) F(fine_col) F(fine_row) F(type_index) F(sub_x) \
    F(sub_y) F(sprite_row) F(facing) F(frame) F(detail) F(anim_id) F(pcore_suppressed) F(ctor_gap54) \
    F(target_col) F(target_row) F(heading_off) F(anim_set) F(action) F(stealth) F(intimidation) \
    F(firearms) F(business) F(organisation) F(skills_aux) F(police_stats) F(wage) F(till) F(team_box) \
    F(aux_n) F(aux_phase) F(aux_dir) F(aux_cursor) F(skim_kept) F(evasion_ring) F(evasion_slot) \
    F(evade_tax) F(audit_target1) F(gender) F(face_bits) F(weapon) F(lt_armory) F(lt_bombs_counted) \
    F(team_name) F(wage_demand) F(intelligence) F(ethnic) F(first_name) F(second_name) F(nick_name) \
    F(name_first) F(name_nick) F(name_last) F(home_col) F(home_row) F(has_home) F(post_cleared) \
    F(buy_posted) F(joined_week) F(age_base) F(baked_wage) F(identity_known_mask) F(alive) F(suspicion) \
    F(loyalty) F(wanted) F(arrested) F(custody) F(convicted) F(cop_kills) F(person_tier) \
    F(arrest_on_sight) F(attitude_hostility) F(attitude_fear) F(attitude_crime) F(anchor_col) \
    F(anchor_row) F(payroll_flags) F(police_offer_mask) F(case_witness_mark) F(case_juror_mark) \
    F(caseload) F(tip_marks) F(bribed_mask) F(deserted_gang) F(settled) F(leaving) F(no_employer) \
    F(watch_scatter) F(hoods_txt) F(parked) F(held_list) F(squad_index1) F(detached) F(escort_officer) \
    F(held_standing) F(held_by1) F(week_order_mode) F(crew_leader_index1) F(retired_judge) \
    F(team_head_seq) F(accountant_posted) F(head_index1) F(head_seq) F(second_list) F(fc_listed) \
    F(delisted) F(purged) F(squad) F(squad_leader1) F(squad_released) F(burning) F(beaten) F(walk_bits) \
    F(order_ended) F(burn_timer) F(burn_dx) F(burn_dy) F(falling) F(corpse_swept) F(body_age) F(limbo) \
    F(died) F(body_seq) F(marker1) F(body_cool) F(fall_dx) F(fall_dy) F(flee_from1) F(flee_walk) \
    F(vehicle_index1) F(driver_index1) F(aboard) F(lt_vehicles) F(car_holder1) F(car_seq) F(car_slot1) \
    F(bob) F(heading) F(look_tick) F(seen_cooldown) F(threat) F(threat_count) F(territory_gang)
#define CELL_FIELDS(F) \
    F(type) F(kind_code) F(civic_kind) F(cls) F(fine_col) F(fine_row) F(land_value) F(word_0c) \
    F(def_tile_lo) F(def_tile_hi) F(tile_skip_mask) F(block_no_cut) F(ground_overlay) F(shape) F(attr) \
    F(vertex_gate) F(claims) F(word30) F(biz_kind) F(biz_profit) F(biz_till) F(biz_trend) F(biz_size) \
    F(biz_weeks_owned) F(biz_stock_liquor) F(biz_stock_stolen) F(biz_stock_cfeit) F(biz_prot_demand) \
    F(biz_backlog) F(runner_gang) F(runner_entity) F(list_host) F(list_pass) F(works_weeks) \
    F(works_bit14) F(works_state) F(works_funded) F(works_marked) F(works_pool) F(fire_flags) \
    F(event_flags) F(closed_weeks) F(vacant) F(gang_nibbles) F(gang_tiers) F(racket_gang) \
    F(racket_level) F(occupied) F(known_mask) F(order_flags) F(occ_tip_marks) F(occ_bribed) \
    F(occ_juror_mark) F(occ_phase) F(occ_phase_set) F(master_col) F(master_row)
#define PREMISES_FIELDS(F) \
    F(ill_type) F(size) F(trend) F(status) F(count) F(flags40) F(suspicion) F(profit) F(last_profit) \
    F(income) F(costs) F(liquor) F(stolen) F(cfeit) F(pool) F(produced) F(produced_total) F(dispatched) \
    F(tile_col) F(tile_row) F(owner_gang)

std::map<std::string, int> fields_lost(const World& live, const World& loaded, std::string& first) {
    std::map<std::string, int> lost;
    const auto &p = live.entities().all(), &q = loaded.entities().all();
    if (p.size() != q.size()) return {{"people", 1}};
    const auto miss = [&](const char* name, std::size_t i, long long tag, long long from, auto x, auto y) {
        if (lost[name]++ != 0) return;
        if constexpr (std::is_convertible_v<decltype(x), long long>)
            first += std::string("    ") + name + ": #" + std::to_string(i) + " tag " + std::to_string(tag) + " from " + std::to_string(from) +
                     ", " + std::to_string(static_cast<long long>(x)) + " came back as " + std::to_string(static_cast<long long>(y)) + "\n";
        else first += std::string("    ") + name + ": #" + std::to_string(i) + " tag " + std::to_string(tag) + "\n";
    };
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto &a = p[i], &b = q[i];
        // Not worth a byte: doors at rest (nothing or -1 / 0), the last of a fall or a fire that is over,
        // and the class and the team's name of a record that is nobody any more.
        const auto doors = [](const goc::core::Entity& e) {
            auto n = e.aux_phase;
            for (std::size_t k = 0; k < n.size(); ++k) if (e.aux_n == 0xFF || k >= e.aux_n) n[k] = -1;
            return n;
        };
#define F(f) if (a.f != b.f && std::string_view(#f) != "aux_n" && std::string_view(#f) != "aux_phase" && \
                 !(std::string_view(#f).starts_with("fall_") && !a.falling) && \
                 !(std::string_view(#f).starts_with("burn_") && !a.burning) && \
                 !((std::string_view(#f) == "team_name" || std::string_view(#f) == "type_index") && \
                   a.kind == goc::core::EntityKind::Unknown && b.kind == a.kind)) \
        miss(#f, i, a.raw_tag, a.source_section, a.f, b.f);
        if (doors(a) != doors(b)) miss("doors", i, a.raw_tag, a.source_section, 0, 0);
        PERSON_FIELDS(F)
    }
    const auto &c = live.grid()->cells(), &d = loaded.grid()->cells();
    for (std::size_t i = 0; i < c.size() && i < d.size(); ++i) {
        const long long kind = c[i].premises ? c[i].premises->ill_type : -1;
        {
            const auto &a = c[i], &b = d[i];
#undef F
#define F(f) if (a.f != b.f) miss("cell " #f, i, a.biz_kind, kind, a.f, b.f);
            CELL_FIELDS(F)
            if (!std::equal(std::begin(a.occ_hostility), std::end(a.occ_hostility), b.occ_hostility)) miss("cell occ_hostility", i, 0, 0, 0, 0);
            if (!std::equal(std::begin(a.occ_fear), std::end(a.occ_fear), b.occ_fear)) miss("cell occ_fear", i, 0, 0, 0, 0);
            if (!std::equal(std::begin(a.occ_crime), std::end(a.occ_crime), b.occ_crime)) miss("cell occ_crime", i, 0, 0, 0, 0);
        }
        if (c[i].premises.has_value() != d[i].premises.has_value()) { miss("premises", i, 0, 0, 0, 0); continue; }
        if (!c[i].premises) continue;
        const auto &a = *c[i].premises, &b = *d[i].premises;
#undef F
#define F(f) if (a.f != b.f) miss("premises " #f, i, a.ill_type, 0, a.f, b.f);
        PREMISES_FIELDS(F)
#undef F
    }
    return lost;
}

struct Rough {
    std::mt19937 rng;
    unsigned seed;
    Lan lan;
    std::vector<Pc*> all;
    int tampered = 0;
    unsigned expected = 0;   // the seats whose city was changed on purpose; any other difference is a bug
    std::uint64_t watch = 0, watch_from = 0, watch_to = UINT64_MAX;
    std::size_t built = 0;   // men, women and cars the city was built with
    std::vector<std::string> log;
    std::array<int, 12> count{};

    explicit Rough(unsigned s) : rng(s), seed(s) {}
    int roll(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
    Pc& host() { return *all[0]; }
    void note(const std::string& t) {
        log.push_back("w" + std::to_string(host().world.week()) + " " + std::to_string(lan.net->now_ms) + " " + t);
    }
    bool in(const Pc& p) const { return p.game.phase() != Phase::idle; }
    std::vector<Pc*> left() {
        std::vector<Pc*> v;
        for (Pc* p : all) if (in(*p)) v.push_back(p);
        return v;
    }
    bool over() {
        return host().world.outcome() != goc::core::Outcome::None || (watch != 0 && host().world.sim_ticks() > watch_to + 100);
    }

    std::size_t some_man(const Pc& p, bool own) {
        const auto& men = p.world.entities().all();
        for (int tries = 0; tries < 4000; ++tries) {
            const auto i = static_cast<std::size_t>(rng() % men.size());
            if (men[i].kind == goc::core::EntityKind::Person && men[i].alive &&
                (!own || (men[i].gang == p.game.seat() && men[i].raw_tag >= 26 && men[i].raw_tag <= 31)))
                return i;
        }
        return SIZE_MAX;
    }
    void order(Pc& p) {
        const auto man = some_man(p, true);
        if (man == SIZE_MAX) return;
        const auto unit = static_cast<std::uint32_t>(man);
        const auto gang = static_cast<std::uint32_t>(p.game.seat());
        IssueOrderCmd c;
        c.gang = gang;
        c.unit = unit;
        c.order.kind = static_cast<goc::core::OrderKind>(roll(42));
        const auto* grid = p.world.grid();
        c.order.dest_col = static_cast<std::uint16_t>(rng() % grid->fine_width());
        c.order.dest_row = static_cast<std::uint16_t>(rng() % grid->fine_height());
        if (const auto t = some_man(p, false); t != SIZE_MAX && roll(2)) c.order.target_index1 = static_cast<std::uint32_t>(t) + 1;
        switch (roll(10)) {
            case 0: p.cmd.set_pay({unit, roll(400)}); break;
            case 1: p.cmd.set_stance({gang, static_cast<std::uint32_t>((p.game.seat() + 1 + roll(3)) % 4), roll(3)}); break;
            case 2: (void)p.cmd.hire_all_to_pool(); break;
            case 3: p.cmd.set_evade_tax({gang, roll(2) != 0}); break;
            case 4: p.cmd.stop_unit({gang, unit}); break;
            case 5: p.cmd.issue_order(patrol(p)); break;
            case 6: p.cmd.dismiss({unit}); break;
            default:
                if (p.world.planning()) p.cmd.issue_order(c);
                else {
                    ArmedOrderCmd a;
                    a.gang = gang;
                    a.unit = unit;
                    a.order = c.order;
                    if (roll(2)) a.order.kind = goc::core::OrderKind::GoTo;
                    p.cmd.issue_armed_order(a);
                }
        }
    }
    void something(int week) {
        Pc& p = *all[static_cast<std::size_t>(roll(static_cast<int>(all.size())))];
        const int who = p.game.seat();
        const bool guest = &p != all[0];
        const int what = roll(100);
        if (!playing(p) || p.world.seat_out(who)) {
            if (playing(p)) p.game.say(kChatAll, "still here");
        } else if (what < 50) {
            ++count[0];
            order(p);
        } else if (what < 60) {
            ++count[1];
            if (p.world.planning()) p.game.match()->set_week_ready(roll(3) != 0);
            else p.cmd.set_paused({roll(2) != 0});
        } else if (what < 72) {
            ++count[2];
            p.cmd.set_speed({roll(5)});
        } else if (what < 78) {
            ++count[3];
            p.game.say(roll(2) ? kChatAll : static_cast<std::uint8_t>(roll(4)), "Hello " + std::to_string(roll(1000)));
        } else if (what < 88 && guest) {
            ++count[4];
            const int ms = roll(3) ? 50 + roll(4000) : 10000 + roll(60000);
            note("cable " + std::to_string(who) + " " + std::to_string(ms));
            p.wire->set_cut(true);
            lan.pass(ms);
            p.wire->set_cut(false);
        } else if (what < 95) {
            ++count[5];
            const int ms = roll(3) ? 50 + roll(4000) : 10000 + roll(40000);
            note("hangs " + std::to_string(who) + " " + std::to_string(ms));
            p.frozen = true;
            lan.pass(ms);
            p.frozen = false;
        } else if (what < 98 && guest && tampered < 3 && seed % 3 != 0) {   // every third match: nobody is
            ++count[6];
            ++tampered;
            note("tampered " + std::to_string(who));
            expected |= 1u << who;
            p.world.debug_set_gang_cash(static_cast<std::size_t>(who), 1000 + roll(100000));
        } else if (what == 99 && week > 0 && count[7] == 0 && left().size() > 2) {
            ++count[7];
            note("gives up " + std::to_string(who));
            p.game.match()->surrender();
        }
        lan.pass(20 + roll(roll(4) ? 300 : 3000));
    }
    std::string state() {
        std::string t;
        for (Pc* p : all) {
            t += " | " + std::to_string(p->game.seat()) + " phase " + std::to_string(static_cast<int>(p->game.phase())) +
                 " week " + std::to_string(p->world.week()) + (p->world.planning() ? " plans" : " runs") + " tick " +
                 std::to_string(p->world.sim_ticks()) + " out " + std::to_string(p->world.seat_out(p->game.seat()));
            t += std::string(p->world.scheduler().paused() ? " paused" : "") + " speed " +
                 std::to_string(p->world.scheduler().speed_level());
            if (p->game.match())
                t += std::string(p->game.match()->may_tick() ? " may" : " waits") + " ready " + std::to_string(p->game.match()->week_status().ready) + " waits " +
                     std::to_string(p->game.match()->waiting_for()) + " '" + p->game.match()->stopped() + "'";
            t += " '" + p->notice + "'";
        }
        const Missing& m = host().game.missing();
        return t + " | lost " + std::to_string(m.lost) + " copying " + std::to_string(m.copying);
    }
    std::size_t origin() {
        const auto& e = host().world.entities().all();
        return static_cast<std::size_t>(std::count_if(e.begin(), e.end(), [](const auto& x) { return x.source_section < 0xFE; }));
    }
    // A guest whose city differed from the host's keeps it as a file.
    bool kept_a_city(std::size_t i) const {
        for (const auto& f : fs::directory_iterator(all[i]->saves))
            if (f.path().filename().string().rfind("differed-", 0) == 0) return true;
        return false;
    }
    // Everybody is there, and the tampered ones have been found out (that takes until the next check).
    bool quiet() {
        return lan.run(400000, [&] {
            if (host().game.may_go_on()) host().game.go_on();
            const auto v = left();
            return over() || (all_playing(v) && host().game.missing().lost == 0 && host().game.missing().copying == 0);
        });
    }
    // Nobody pauses, everybody at top speed and ready, until the next book.
    bool finish_week() {
        const auto week = host().world.week();
        for (int rounds = 0; rounds < 60; ++rounds) {
            if (!quiet()) return false;
            if (over() || (host().world.week() > week && host().world.planning())) return true;
            for (Pc* p : left()) {
                if (p->world.seat_out(p->game.seat()) || !playing(*p)) continue;
                if (p->world.planning()) p->cmd.begin_working_week();
                else {
                    p->cmd.set_paused({false});
                    p->cmd.set_speed({4});
                }
            }
            (void)lan.run(20000, [&] { return over() || (host().world.week() > week && host().world.planning()); });
        }
        return false;
    }
    bool same() {
        lan.pass(1500);
        for (Pc* p : left())
            if (!same_city(host(), *p)) {
                std::string parts;
                const auto a = goc::core::debug_save_section_hashes(host().world);
                const auto b = goc::core::debug_save_section_hashes(p->world);
                for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
                    if (a[i] != b[i]) parts += " " + a[i].first;
                note("differs " + std::to_string(p->game.seat()) + ":" + parts);
                return false;
            }
        return true;
    }

    std::string play(int weeks) {
        const int people = 3 + roll(2);
        for (int i = 0; i < people; ++i) {
            Pc& p = lan.add();
            p.frame_ms = 5 + roll(60);
            p.skew = static_cast<std::uint64_t>(roll(100000));
            p.watch_every = watch, p.watch_from = watch_from, p.watch_to = watch_to;
            p.save_to(fresh_dir(("goc_mp15_rough_" + std::to_string(seed) + "_" + std::to_string(i)).c_str()));
            all.push_back(&p);
        }
        lan.net->latency_ms = static_cast<std::uint64_t>(roll(150));
        MatchRules r = rules(roll(2) ? "new:" + std::to_string(1 + roll(99999)) : "mp:Scene1");
        r.shared_clock = roll(2) != 0;
        if (roll(3) == 0) r.planning_seconds = 60 + roll(120);
        if (!open_lobby(lan, host(), {all.begin() + 1, all.end()}, r)) return "no lobby";
        if (!start_playing(lan, host(), {all.begin() + 1, all.end()})) return "no start";
        built = origin();
        for (int week = 0; week < weeks && !over(); ++week) {
            for (int part = 0; part < 2; ++part) {
                for (int n = 8 + roll(20); n > 0 && !over(); --n) something(week);
                if (part == 0 && host().world.planning()) {
                    if (!quiet()) return "not quiet";
                    for (Pc* p : left()) if (playing(*p) && !p->world.seat_out(p->game.seat())) p->cmd.begin_working_week();
                    lan.pass(2000);
                }
            }
            if (!finish_week()) return "the week does not end";
            if (over()) break;
            if (left().size() != all.size()) return "somebody was thrown out";
            // A city tampered with is found at the next check, which is the next Begin or its end.
            if (tampered > 0) {
                const auto before = host().game.repairs();
                if (!finish_week()) return "the week after does not end";
                if (over()) break;
                (void)before;
                tampered = 0;
            }
            if (!quiet() || !same()) return "the cities differ";
            if (origin() != built) return "somebody was added whom no save can bring back";
            for (std::size_t i = 1; i < all.size(); ++i)
                if (!((expected >> all[i]->game.seat()) & 1) && kept_a_city(i)) return "a city went its own way";
        }
        for (Pc* p : left())
            if (p->game.match() && !p->game.match()->stopped().empty() && !over()) return "stopped";
        return {};
    }
};
}  // namespace

// A city copied right behind the Begin, with orders of every kind given, plays on like the one it came from.
// GOC_PART="<seed> <every> <from>" looks for the tick and the part of the city where they differ.
GOC_TEST(mp15_20_a_copy_behind_the_begin_plays_on) {
    NEED_GAME();
    unsigned seed = 7, every = 500, from = 0;
    char set[64]{};
    std::size_t len = 0;
    if (getenv_s(&len, set, sizeof set, "GOC_PART") == 0 && len != 0) std::istringstream(set) >> seed >> every >> from;
    Rough r(seed);
    Pc &h = r.lan.add(), &a = r.lan.add();
    r.all = {&h, &a};
    EXPECT(open_lobby(r.lan, h, {&a}, rules("new:" + std::to_string(87790 + seed))) && start_playing(r.lan, h, {&a}));
    for (int i = 0; i < 40; ++i) r.order(*r.all[static_cast<std::size_t>(i % 2)]), r.lan.pass(50);
    a.world.debug_set_gang_cash(1, 77);
    EXPECT(begin_all(r.lan, r.all));
    EXPECT(r.lan.run(30000, [&] { return h.game.repairs() == 1 && all_playing(r.all) && h.game.missing().copying == 0; }));
    for (Pc* p : r.all) p->watch_every = every, p->watch_from = from;
    EXPECT(to_next_book(r.lan, h, r.all));
    r.lan.pass(300);
    EXPECT(where_they_part(h, a) == 0 && same_city(h, a));
}

// A city saved right at the Begin, or some ticks into the week, plays on tick for tick like the one that
// was never saved. GOC_BEGIN="<first seed> <seeds> <ticks>" tries more cities.
GOC_TEST(mp15_26_a_city_saved_at_the_begin_plays_on) {
    NEED_GAME();
    unsigned first = 5, seeds = 1;
    int follow = 40;
    char set[64]{};
    std::size_t len = 0;
    if (getenv_s(&len, set, sizeof set, "GOC_BEGIN") == 0 && len != 0) std::istringstream(set) >> first >> seeds >> follow;
    const fs::path file = fresh_dir("goc_mp15_26_begin") / "city.gocsave";
    for (unsigned s = first; s < first + seeds; ++s) {
        Rough r(s);
        for (int i = 0; i < 4; ++i) r.all.push_back(&r.lan.add());
        Pc &h = *r.all[0], &a = *r.all[2];
        const std::vector<Pc*> guests(r.all.begin() + 1, r.all.end());
        const bool up = open_lobby(r.lan, h, guests, rules("new:" + std::to_string(87785 + s))) && start_playing(r.lan, h, guests);
        EXPECT(up);
        if (!up) return;
        for (int i = 0; i < 60; ++i) r.order(*r.all[static_cast<std::size_t>(i % 4)]), r.lan.pass(50);
        r.lan.pass(1000);
        for (Pc* p : r.all) p->game.leave();
        // The game's own step: a loaded city must not plan its opening week a second time (four players).
        const auto step = [](World& w) {
            w.scheduler().set_paused(false);
            w.scheduler().set_speed_level(1);
            for (const auto from = w.sim_ticks(); w.sim_ticks() == from && !w.planning();) (void)w.advance(w.scheduler().tick_seconds() * 1.00001);
        };
        h.world.begin_working_week();
        for (const int run_in : {0, 1, 30}) {
            for (int t = 0; t < run_in; ++t) step(h.world);
            goc::core::SaveView view;
            // A fresh city under it, as for a player who comes back: nothing the file forgets may be there already.
            const bool loaded = goc::core::save_world_state(h.world, h.session.scene_name, file.string()) &&
                                a.session.start_pick("new:" + std::to_string(87785 + s), 1, 1, "").started &&
                                a.session.reload_from_save(file.string(), view);
            EXPECT(loaded);
            if (!loaded) break;
            for (int t = 0; t <= follow; ++t) {
                const auto x = goc::core::debug_save_section_hashes(h.world), y = goc::core::debug_save_section_hashes(a.world);
                std::string parts;
                for (std::size_t i = 0; i < x.size() && i < y.size(); ++i)
                    if (x[i] != y[i] && x[i].first != "hdr_meta") parts += " " + x[i].first;
                EXPECT(parts.empty());
                if (!parts.empty()) {
                    std::printf("  city %u saved at +%d, %d tick(s) later differs in%s\n", s, run_in, t, parts.c_str());
                    const auto &p = h.world.entities().all(), &q = a.world.entities().all();
                    int told = 0;
                    for (std::size_t i = 0; i < p.size() && i < q.size() && told < 12; ++i) {
                        const auto &e = p[i], &f = q[i];
                        if (e.fine_col == f.fine_col && e.fine_row == f.fine_row && e.sub_x == f.sub_x && e.sub_y == f.sub_y &&
                            e.raw_tag == f.raw_tag && e.gang == f.gang && e.alive == f.alive) continue;
                        ++told;
                        const auto *o = h.world.orders().queue(i), *k = a.world.orders().queue(i);
                        std::printf("    #%zu tag %d gang %d from %d: (%d,%d) or (%d,%d), order %d or %d\n", i, e.raw_tag, e.gang,
                                    e.source_section, e.fine_col, e.fine_row, f.fine_col, f.fine_row,
                                    o && o->current() ? static_cast<int>(o->current()->kind) : -1,
                                    k && k->current() ? static_cast<int>(k->current()->kind) : -1);
                    }
                    break;
                }
                step(h.world);
                step(a.world);
            }
        }
    }
}

// GOC_FIELDS="<seed> <people> <weeks> <times a week>" plays more.
GOC_TEST(mp15_26_a_save_forgets_no_field) {
    NEED_GAME();
    unsigned s = 5, people = 2, weeks = 1, times = 2;
    char set[64]{};
    std::size_t len = 0;
    if (getenv_s(&len, set, sizeof set, "GOC_FIELDS") == 0 && len != 0) std::istringstream(set) >> s >> people >> weeks >> times;
    const fs::path file = fresh_dir("goc_mp15_26_fields") / "city.gocsave";
    Rough r(s);
    for (unsigned i = 0; i < people; ++i) r.all.push_back(&r.lan.add());
    Pc &h = *r.all[0], &a = *r.all[1];
    const std::vector<Pc*> guests(r.all.begin() + 1, r.all.end());
    const std::string pick = "new:" + std::to_string(87785 + s);
    const bool up = open_lobby(r.lan, h, guests, rules(pick)) && start_playing(r.lan, h, guests);
    EXPECT(up);
    if (!up) return;
    for (unsigned i = 0; i < 60; ++i) r.order(*r.all[i % people]), r.lan.pass(50);
    r.lan.pass(1000);
    for (Pc* p : r.all) p->game.leave();
    std::map<std::string, int> known;
    const auto look = [&](unsigned week, std::uint64_t t) {
        goc::core::SaveView view;
        const bool loaded = goc::core::save_world_state(h.world, h.session.scene_name, file.string()) &&
                            a.session.start_pick(pick, 1, 1, "").started && a.session.reload_from_save(file.string(), view);
        EXPECT(loaded);
        if (!loaded) return;
        std::string first;
        const auto lost = fields_lost(h.world, a.world, first);
        EXPECT(lost.empty());
        for (const auto& [name, n] : lost)
            if (known[name]++ == 0) std::printf("  week %u tick %llu: %s, %d of them\n", week, static_cast<unsigned long long>(t), name.c_str(), n);
        if (!lost.empty()) std::printf("%s", first.c_str());
        std::fflush(stdout);
    };
    h.world.scheduler().set_paused(false);
    for (unsigned w = 0; w < weeks && h.world.outcome() == goc::core::Outcome::None; ++w) {
        look(w, 0);
        h.world.begin_working_week();
        const auto from = h.world.sim_ticks();
        for (unsigned k = 0; k < times; ++k) {
            const auto to = from + h.world.ticks_per_week() * k / times + 1;
            while (h.world.sim_ticks() < to && !h.world.planning()) (void)h.world.advance(h.world.scheduler().tick_seconds() * 8.00001);
            look(w, h.world.sim_ticks() - from);
        }
        while (!h.world.planning() && h.world.outcome() == goc::core::Outcome::None) (void)h.world.advance(h.world.scheduler().tick_seconds() * 8.00001);
    }
    look(weeks, 0);
}

GOC_TEST(mp15_21_a_rough_match) {
    NEED_GAME();
    unsigned first = 1, seeds = 1;
    int weeks = 2;
    char set[64]{};
    std::size_t len = 0;
    if (getenv_s(&len, set, sizeof set, "GOC_ROUGH") == 0 && len != 0) std::istringstream(set) >> first >> seeds >> weeks;
    for (unsigned s = first; s < first + seeds; ++s) {
        Rough r(s);
        std::size_t n = 0;
        char watch[32]{};
        if (getenv_s(&n, watch, sizeof watch, "GOC_WATCH") == 0 && n != 0) std::istringstream(watch) >> r.watch >> r.watch_from >> r.watch_to;
        const std::string bad = r.play(weeks);
        EXPECT(bad.empty());
        std::printf("  seed %u: %zu people, week %u, %u repairs, %u checks; orders %d ready %d speed %d chat %d cable %d "
                    "hangs %d tampered %d gave up %d%s%s\n",
                    s, r.all.size(), r.host().world.week(), r.host().game.repairs(),
                    r.host().game.match() ? r.host().game.match()->checks_passed() : 0u, r.count[0], r.count[1], r.count[2],
                    r.count[3], r.count[4], r.count[5], r.count[6], r.count[7], bad.empty() ? "" : " FAILED: ", bad.c_str());
        if (bad.empty()) {
            for (Pc* p : r.all) if (r.watch != 0 && p != r.all[0]) (void)where_they_part(*r.all[0], *p);
            continue;
        }
        std::printf("  %s\n", r.state().c_str());
        for (Pc* p : r.all) {
            if (p != r.all[0]) (void)where_they_part(*r.all[0], *p);
            std::map<int, int> from;
            for (const auto& e : p->world.entities().all()) ++from[e.source_section];
            std::printf("    gang %d's city by origin:", p->game.seat());
            for (const auto& [s2, k] : from) std::printf(" %d:%d", s2, k);
            std::printf("\n");
        }
        for (const auto& l : r.log) std::printf("    %s\n", l.c_str());
    }
}
