// Whole multiplayer games for tests: several PCs with the game's own sessions and cities on the
// in-memory network. Time is a counter: no test waits.
#pragma once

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

namespace mprig {

inline goc::platform::Vfs& vfs() {
    static goc::platform::Vfs v{GOC_GAME_ROOT};
    return v;
}
inline AppAssets* assets() {
    static AppAssets a;
    static const bool ok = a.load(vfs());
    return ok ? &a : nullptr;
}
inline const Compat& compat() {
    static const Compat c = local_compat(vfs());
    return c;
}

inline PlayerInfo player(const char* first, const char* last, int colour) {
    PlayerInfo p;
    p.name = first;
    p.who.first = first;
    p.who.nick = "";
    p.who.last = last;
    p.colour = colour;
    return p;
}

inline MatchRules rules(const std::string& city = "mp:Scene1") {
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
    AppAssets& files = *assets();   // what this PC read at its start
    AppContext ctx{cfg, vfs(), files, settings, world, world, cmd};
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

    inline static MemoryTransport* last = nullptr;
    static std::unique_ptr<goc::net::Transport> plug(const std::shared_ptr<MemoryNet>& n) {
        auto t = std::make_unique<MemoryTransport>(n);
        last = t.get();
        return t;
    }
    explicit Pc(std::shared_ptr<MemoryNet> n, Compat c = compat(), AppAssets& a = *assets())
        : net(n), wire(nullptr), files(a), game(plug(n), std::move(c)) {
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

inline bool in_lobby(const Pc& p) { return p.game.phase() == Phase::lobby; }
inline bool playing(Pc& p) { return p.game.phase() == Phase::playing; }

inline bool open_lobby(Lan& lan, Pc& host, std::vector<Pc*> guests, const MatchRules& r) {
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

inline bool start_playing(Lan& lan, Pc& host, std::vector<Pc*> guests) {
    host.game.set_ready(true);
    for (Pc* g : guests) g->game.set_ready(true);
    if (!lan.run(3000, [&] { return host.game.start_problem().empty(); })) return false;
    if (!host.game.start()) return false;
    return lan.run(5000, [&] {
        return playing(host) && std::all_of(guests.begin(), guests.end(), [](Pc* g) { return playing(*g); });
    });
}

inline bool same_city(const Pc& a, const Pc& b) {
    return replay_state_hash(a.world) == replay_state_hash(b.world);
}

inline std::size_t own_man(const World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == gang &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

inline IssueOrderCmd patrol(const Pc& p) {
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

inline bool soak() {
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

inline bool all_planning(const std::vector<Pc*>& all, bool on) {
    return std::all_of(all.begin(), all.end(), [&](Pc* p) { return p->world.planning() == on; });
}

// Everybody at top speed until the next planning window.
inline bool to_next_book(Lan& lan, Pc& host, const std::vector<Pc*>& all) {
    if (!host.cmd.shared_clock()) host.cmd.set_speed({4});
    else for (Pc* p : all) p->cmd.set_speed({4});
    return lan.run(400000, [&] { return all_planning(all, true); });
}

inline fs::path fresh_dir(const char* name) {
    const fs::path d = goctest::temp_fixture_dir(name);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

inline bool begin_all(Lan& lan, const std::vector<Pc*>& all) {
    for (Pc* p : all) p->cmd.begin_working_week();
    return lan.run(3000, [&] { return all_planning(all, false); });
}

inline bool cut(Lan& lan, Pc& host, Pc& guest) {
    guest.wire->set_cut(true);
    return lan.run(20000, [&] { return (host.game.missing().lost >> guest.game.seat()) & 1; });
}

inline bool plug_in(Lan& lan, Pc& host, Pc& guest) {
    guest.wire->set_cut(false);
    return lan.run(60000, [&] { return playing(guest) && host.game.missing().lost == 0 && host.game.missing().copying == 0; });
}

}  // namespace mprig

#define NEED_GAME() \
    if (!assets()) { std::printf("  (no install - skip)\n"); return; }
