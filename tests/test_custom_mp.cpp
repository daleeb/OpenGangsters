// Custom games in multiplayer matches: what travels, what is refused, and that every PC
// plays the host's settings and mod from the start, after coming back and from a match file.
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "custom_rig.h"
#include "data/xtx/data_file.h"
#include "mp_rig.h"

using namespace mprig;
using goc::core::CustomGame;
using goc::core::CustomRules;
using goc::core::ModFile;
using goc::core::Rule;

namespace {

CustomRules test_settings() {
    return goctest::rules_with({{Rule::Money, 20000},
                                {Rule::RivalMoney, 9000},
                                {Rule::Hoods, 9},
                                {Rule::RivalHoods, 6},
                                {Rule::Businesses, 4},
                                {Rule::Cars, 3},
                                {Rule::Police, 100},
                                {Rule::Economy, 150},
                                // A small town and short weeks: three PCs play it in one test.
                                {Rule::People, 500},
                                {Rule::WeekLength, 50}});
}

// The original's own table as a mod would bring it (read from the PC that hosts).
ModFile real_table(const char* name) {
    return {name, goc::data::read_data_file(vfs().root(), std::string("Data\\") + name).text};
}

// Text no game reads: for the messages alone.
ModFile filler(const std::string& name, std::size_t size) {
    std::string text;
    text.reserve(size);
    for (std::size_t i = 0; text.size() < size; ++i) text += std::to_string(i) + "\t" + name + "\r\n";
    text.resize(size);
    return {name, std::move(text)};
}

MatchRules custom(const std::string& city, const CustomRules& settings, std::vector<ModFile> files = {},
                  const std::string& mod = "Test Mod") {
    MatchRules r = rules(city);
    r.set_custom(CustomGame{settings, std::move(files)}, mod);
    return r;
}

int active_gangs(const World& w) {
    return static_cast<int>(std::ranges::count_if(w.gangs(), [](const auto& g) { return g.active; }));
}

int men_of(const World& w, int gang) {
    return static_cast<int>(std::ranges::count_if(w.entities().all(), [gang](const goc::core::Entity& e) {
        return e.kind == goc::core::EntityKind::Person && e.alive && e.gang == gang;
    }));
}

// The businesses this gang protects.
int protected_by(const World& w, int gang) {
    return static_cast<int>(
        std::ranges::count_if(w.grid()->cells(), [gang](const auto& c) { return c.racket_gang == gang; }));
}

long long cash(const World& w, int gang) { return static_cast<long long>(w.gangs()[static_cast<std::size_t>(gang)].cash); }

bool plays(const Pc& p, const MatchRules& r) {
    const CustomGame* own = p.world.custom_game();
    return own && own->rules.text() == r.settings && own->files == r.files;
}

bool same_everywhere(const std::vector<Pc*>& all) {
    for (std::size_t i = 1; i < all.size(); ++i) {
        if (same_city(*all[0], *all[i])) continue;
        std::printf("  the cities differ:%s\n", goctest::differing_parts(all[0]->world, all[i]->world).c_str());
        return false;
    }
    return true;
}

// Somebody with a program of his own who answers to the host's port.
struct FalseHost {
    goc::net::NetSession net;
    goc::net::PeerId guest = 0;
    explicit FalseHost(const std::shared_ptr<MemoryNet>& n) : net(std::make_unique<MemoryTransport>(n)) {
        std::string why;
        EXPECT(net.host({}, why));
    }
    void frame(std::uint64_t now) {
        net.update(now);
        for (auto& e : net.take_events())
            if (e.kind == goc::net::NetEvent::Kind::connected) guest = e.peer;
    }
};

// A guest joins the false host, is welcomed and then sent `messages`. Returns where that leaves him.
Phase after(const std::vector<std::vector<std::uint8_t>>& messages, MatchRules* got = nullptr,
            std::string* told = nullptr) {
    Lan lan;
    FalseHost host(lan.net);
    Pc& guest = lan.add();
    std::string why;
    EXPECT(guest.game.join("31998", player("Bert", "Stone", 1), why));
    const auto run = [&](int ms) {
        for (int t = 0; t < ms; ++t) {
            lan.net->advance(1);
            host.frame(lan.net->now_ms);
            if (lan.net->now_ms % 16 == 0) guest.frame();
        }
    };
    run(500);
    EXPECT(host.guest != 0);
    EXPECT(host.net.send(host.guest, encode(Welcome{})));
    run(500);
    EXPECT(guest.game.phase() == Phase::joining);
    for (const auto& m : messages) EXPECT(host.net.send(host.guest, m));
    run(500);
    if (got && guest.game.phase() == Phase::lobby) *got = guest.game.lobby().rules;
    if (told) *told = guest.notice;
    return guest.game.phase();
}

Lobby a_lobby(const MatchRules& r) {
    Lobby l;
    l.rules = r;
    l.seats.resize(4);
    l.your_seat = 1;
    l.seats[0].kind = l.seats[1].kind = SeatKind::human;
    return l;
}

std::vector<std::uint8_t> one_part(const std::vector<std::uint8_t>& block) {
    return encode(ModPart{static_cast<std::uint32_t>(block.size()), 0, block});
}

}  // namespace

// ---- the messages ------------------------------------------------------------------------------------

// The lobby shows which places have a gang. A saved city keeps its gangs where they were; a person always had one.
GOC_TEST(cg16_mp_the_lobby_knows_the_places_with_a_gang) {
    using Places = std::array<bool, kMaxSeats>;
    Lobby l;
    l.rules.city = "new:77";
    l.seats.resize(kMaxSeats);
    for (LobbySeat& s : l.seats) s.kind = SeatKind::ai;
    l.seats[0].kind = SeatKind::human;
    const auto is = [&](const Places& want) { return places_with_a_gang(l) == want; };
    EXPECT(is({true, true, true, true}));
    CustomRules two;
    two.set(goc::core::Rule::Gangs, 2);
    l.rules.set_custom(goc::core::CustomGame{two, {}}, "");
    EXPECT(is({true, true, false, false}));
    l.seats[1].kind = SeatKind::human;
    EXPECT(is({true, true, false, false}));
    l.saved_week = 3;
    l.seats[1] = {};
    l.seats[1].kind = SeatKind::away;
    EXPECT(is({true, true, false, false}));
    l.seats[2].name = "Cora Finch";   // played the third gang and has left the match
    EXPECT(is({true, true, true, false}));
    l.rules.set_custom(std::nullopt, "");
    EXPECT(is({true, true, true, true}));
}

GOC_TEST(cg16_mp_the_custom_game_travels_with_the_rules) {
    CustomRules settings = test_settings();
    settings.set_amount("Restaurant", 200);
    const std::vector<ModFile> files{filler("Constants.txt", 3000), {"Street.ver", "one\ttwo\r\nthree\n"}};
    const MatchRules r = custom("new:4244", settings, files);
    EXPECT(r.valid() && r.custom());
    EXPECT(r.settings == settings.text() && r.settings.find('\n') != std::string::npos);
    EXPECT(r.custom_game() && r.custom_game()->rules == settings && r.custom_game()->files == files);

    Lobby l = a_lobby(r);
    check_wire(l);
    Lobby back;
    EXPECT(decode(encode(l), back));
    EXPECT(back.rules.settings == r.settings && back.rules.mod == "Test Mod");
    // The files travel apart: the lobby only says which ones go with it.
    EXPECT(back.rules.files.empty() && back.rules.files_wanted == mod_stamp(files));
    MatchSetup s;
    s.rules = r;
    for (int i = 0; i < 4; ++i) s.seats.push_back({i < 2, {}, i});
    check_wire(s);
    Restore res;
    res.setup = s;
    res.at.scene = "new:4244";
    res.size = 100;
    res.packed = 60;
    check_wire(res);
    check_wire(ModPart{100, 40, std::vector<std::uint8_t>(60, 9)});

    std::vector<ModFile> unpacked;
    EXPECT(unpack_mod(pack_mod(files), unpacked) && unpacked == files);

    // Nothing changed is a normal match, to the byte.
    MatchRules plain = rules("new:4244");
    MatchRules untouched = plain;
    untouched.set_custom(CustomGame{}, "Unused");
    EXPECT(!untouched.custom() && !untouched.custom_game() && untouched == plain);
    EXPECT(encode(a_lobby(untouched)) == encode(a_lobby(plain)));
    EXPECT_EQ(listed_city(plain), std::string("new:4244"));
    EXPECT_EQ(listed_city(r), std::string("new:4244 (custom)"));
    MatchRules long_name = r;
    long_name.city_name = std::string(80, 'x');
    EXPECT(listed_city(long_name).size() == 80 && listed_city(long_name).ends_with(kCustomMark));
    const auto ten = [](const std::string& t) { return t.size() <= 20; };
    EXPECT_EQ(fit_city("A WALK IN THE PARK (custom)", ten), std::string("A WALK I... (custom)"));
    EXPECT_EQ(fit_city("ZIG ZAG", ten), std::string("ZIG ZAG"));

    const std::vector<std::string> lines = custom_lines(r);
    EXPECT_EQ(lines.size(), 10u);   // nine settings and one kind of business; rival_hoods=6 is the original's
    for (const std::string& line : lines) std::printf("    %s\n", line.c_str());
    EXPECT(std::ranges::count(lines, std::string("Police officers: 100")) == 1);
    MatchRules map = r;
    map.city = "mp:Scene1";
    EXPECT(std::ranges::count(custom_lines(map), std::string("Restaurant: 200% (new city only)")) == 1);
}

GOC_TEST(cg16_mp_bad_custom_games_are_refused) {
    const auto refused = [](const MatchRules& r) {
        Lobby back;
        MatchSetup s;
        s.rules = r;
        s.seats.resize(4);
        MatchSetup setup;
        // What the game would not accept from itself it does not accept from another PC either.
        const bool lobby_ok = decode(encode(a_lobby(r)), back), setup_ok = decode(encode(s), setup);
        return !r.valid() && (r.settings.empty() || (!lobby_ok && !setup_ok));
    };
    MatchRules good = custom("new:4244", test_settings());
    EXPECT(good.valid());
    // Canonical single-player settings still cannot travel in a lobby or match.
    CustomRules single;
    single.rivals[1].leader = 1;
    EXPECT(refused(custom("new:4244", single)));
    single.rivals = {};
    single.elite_hoods = 3;
    EXPECT(refused(custom("new:4244", single)));
    for (const char* text : {"money=abc\n", "nonsense=1\n", "money=20000", "money=6000\n", "police=100\nmoney=20000\n",
                             "money=20000\r\n", "money=999999999\n", "business:\x1b[2J\tShop=0\n"}) {
        MatchRules r = good;
        r.settings = text;
        if (!refused(r)) std::printf("    accepted: %s\n", text);
        EXPECT(refused(r));
    }
    MatchRules huge = good;
    huge.settings = good.settings + std::string(kMaxSettingsBytes, '#');
    EXPECT(refused(huge));

    const auto with = [&](std::vector<ModFile> files) {
        MatchRules r = good;
        r.files = std::move(files);
        std::vector<ModFile> out;
        const bool unpacked = unpack_mod(pack_mod(r.files), out);
        return r.valid() && unpacked;
    };
    EXPECT(with({filler("Constants.txt", kMaxModFileBytes)}));
    EXPECT(!with({filler("Constants.txt", kMaxModFileBytes + 1)}));
    std::vector<ModFile> many, heavy;
    for (std::size_t i = 0; i < kMaxModFiles + 1; ++i) many.push_back({"f" + std::to_string(i) + ".txt", "1"});
    EXPECT(!with(many));
    many.pop_back();
    EXPECT(with(many));
    for (std::size_t i = 0; i < kMaxModBytes / kMaxModFileBytes; ++i)
        heavy.push_back(filler("h" + std::to_string(i), kMaxModFileBytes));
    EXPECT(with(heavy));
    EXPECT(pack_mod(heavy).size() <= kMaxModBlock);
    heavy.push_back({"one.txt", "1"});
    EXPECT(!with(heavy));
    for (const char* name : {"", "..", "../x.txt", "..\\x.txt", "Data\\x.txt", "a/b.txt", "C:x.txt", ".hidden",
                             "trailing.", "trailing ", "a..b", "tab\t.txt"})
        EXPECT(!with({{name, "1"}}));
    EXPECT(!with({{std::string(kMaxModName + 1, 'a'), "1"}}));
    EXPECT(!with({{"Hoods.txt", "1"}, {"hoods.TXT", "2"}}));
    MatchRules named = good;
    named.mod = "bad\nname";
    EXPECT(!named.valid());

    const auto block = pack_mod({{"Hoods.txt", "12345"}});
    std::vector<ModFile> out;
    for (std::size_t n = 0; n < block.size(); ++n) EXPECT(!unpack_mod(std::span(block).first(n), out));
    auto longer = block;
    longer.push_back(0);
    EXPECT(!unpack_mod(longer, out) && out.empty());

    ModPart p;
    const auto part = [&](std::uint32_t size, std::uint32_t at, std::size_t bytes) {
        return decode(encode(ModPart{size, at, std::vector<std::uint8_t>(bytes, 1)}), p);
    };
    EXPECT(part(100, 0, 100) && part(static_cast<std::uint32_t>(kMaxModBlock), 0, 1));
    EXPECT(!part(static_cast<std::uint32_t>(kMaxModBlock) + 1, 0, 1));
    EXPECT(!part(0xFFFFFFFFu, 0, 1));
    EXPECT(!part(100, 0, 0) && !part(100, 100, 1) && !part(100, 90, 11));
}

GOC_TEST(cg16_mp_a_hostile_host_is_left) {
    NEED_GAME();
    const std::vector<ModFile> files{{"Hoods.txt", "lines\r\n"}};
    const MatchRules good = custom("new:4244", test_settings(), files);
    // The control: the same guest takes a sound mod and lobby.
    MatchRules got;
    EXPECT(after({one_part(pack_mod(files)), encode(a_lobby(good))}, &got) == Phase::lobby);
    EXPECT(got == good);

    MatchRules broken = good;
    broken.settings = "money=lots\n";
    broken.files.clear();
    EXPECT(after({encode(a_lobby(broken))}) == Phase::idle);
    // A lobby that names files which never came, or others than came.
    EXPECT(after({encode(a_lobby(good))}) == Phase::idle);
    EXPECT(after({one_part(pack_mod({{"Hoods.txt", "other"}})), encode(a_lobby(good))}) == Phase::idle);
    // Parts: too large a whole, a gap, a whole that changes, and a file that leaves its folder.
    EXPECT(after({encode(ModPart{0xFFFFFFF0u, 0, {1, 2, 3}})}) == Phase::idle);
    EXPECT(after({encode(ModPart{100, 5, {1, 2, 3}})}) == Phase::idle);
    EXPECT(after({encode(ModPart{100, 0, {1, 2, 3}}), encode(ModPart{200, 3, {4}})}) == Phase::idle);
    EXPECT(after({one_part(pack_mod({{"..\\evil.txt", "x"}}))}) == Phase::idle);
    // A second start of the same match, while the city of the first is opening. One alone is taken.
    MatchSetup s;
    s.match_id = 5;
    s.rules = custom("mp:Scene1", test_settings(), files);
    for (int i = 0; i < 4; ++i) s.seats.push_back({i < 2, {}, i});
    const auto mod = one_part(pack_mod(files)), room = encode(a_lobby(s.rules)), start = encode(s);
    EXPECT(after({mod, room, start}) == Phase::building);
    std::string told;
    EXPECT(after({mod, room, start, start}, nullptr, &told) == Phase::idle);
    EXPECT_EQ(told, std::string("The host sent something this game does not understand."));
}

GOC_TEST(cg16_mp_a_hostile_guest_is_dropped) {
    NEED_GAME();
    Lan lan;
    Pc& h = lan.add();
    std::string why;
    EXPECT(h.game.host({}, player("Anna", "Hart", 0), rules(), why));
    Stranger eve(lan.net);
    EXPECT(eve.net.join("31998", why));
    const auto run = [&](int ms) {
        for (int t = 0; t < ms; ++t) {
            lan.net->advance(1);
            eve.frame(lan.net->now_ms);
            if (lan.net->now_ms % 16 == 0) h.frame();
        }
    };
    run(500);
    EXPECT(eve.host != 0 && !eve.closed);
    // A mod is the host's to send.
    EXPECT(eve.net.send(eve.host, one_part(pack_mod({{"Hoods.txt", "1"}}))));
    run(500);
    EXPECT(eve.closed);
    EXPECT(h.game.phase() == Phase::lobby && h.game.lobby().rules == rules());
}

// A mod of 1.5 MB is larger than one message; it arrives whole, again when the host changes it, and for
// whoever joins later.
GOC_TEST(cg16_mp_a_large_mod_arrives_in_parts) {
    NEED_GAME();
    std::vector<ModFile> files;
    for (int i = 0; i < 6; ++i) files.push_back(filler("big" + std::to_string(i) + ".txt", kMaxModFileBytes));
    const MatchRules big = custom("new:4244", test_settings(), files);
    EXPECT(pack_mod(files).size() > goc::net::kMaxMessage * 5);
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a}, rules()));
    EXPECT(h.game.set_rules(big));
    EXPECT(lan.run(3000, [&] { return a.game.lobby().rules == big; }));
    std::string why;
    EXPECT(b.game.join("31998", player("Guest", "Marlo", 2), why) && lan.run(3000, [&] { return in_lobby(b); }));
    EXPECT(b.game.lobby().rules == big);
    // Other files of the same mod, and then none.
    files.erase(files.begin() + 1, files.end());
    const MatchRules small = custom("new:4244", test_settings(), files);
    EXPECT(h.game.set_rules(small));
    EXPECT(lan.run(3000, [&] { return a.game.lobby().rules == small && b.game.lobby().rules == small; }));
    EXPECT(h.game.set_rules(rules()));
    EXPECT(lan.run(3000, [&] { return a.game.lobby().rules == rules() && b.game.lobby().rules == rules(); }));
    // Too much of a mod never gets as far as the others.
    MatchRules over = big;
    over.files.push_back(filler("over.txt", kMaxModFileBytes));
    over.files.push_back(filler("more.txt", kMaxModFileBytes));
    over.files.push_back({"last.txt", "1"});
    EXPECT(!h.game.set_rules(over));
    EXPECT(h.game.lobby().rules == rules());
}

#if GOC_MULTIPLAYER
// The same over the real network library, whose buffers must take a full mod at once.
GOC_TEST(cg16_mp_a_full_mod_over_the_real_network) {
    NEED_GAME();
    std::vector<ModFile> files;
    for (std::size_t i = 0; i < kMaxModBytes / kMaxModFileBytes; ++i)
        files.push_back(filler("big" + std::to_string(i) + ".txt", kMaxModFileBytes));
    const MatchRules big = custom("new:4244", test_settings(), files);
    Lan lan;
    for (int i = 0; i < 2; ++i) lan.pcs.push_back(std::make_unique<Pc>(lan.net, goc::net::make_gns_transport()));
    Pc &h = *lan.pcs[0], &a = *lan.pcs[1];
    std::string why;
    int port = 0;
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = getpid();
#endif
    for (int i = 0; i < 50 && port == 0; ++i) {
        const int p = 49000 + (pid / 4 * 50 + i) % 900;
        if (h.game.host({static_cast<std::uint16_t>(p), 3, true}, player("Anna", "Hart", 0), big, why)) port = p;
    }
    EXPECT(port != 0);
    if (port == 0) return;
    lan.real_time = true;
    lan.start = std::chrono::steady_clock::now() - std::chrono::milliseconds(lan.net->now_ms);
    const auto from = lan.net->now_ms;
    EXPECT(a.game.join("127.0.0.1:" + std::to_string(port), player("Bert", "Stone", 1), why));
    EXPECT(lan.run(60000, [&] { return in_lobby(a); }));
    std::printf("  %zu bytes of mod, in the lobby after %.1f s\n", pack_mod(files).size(),
                (lan.net->now_ms - from) / 1000.0);
    EXPECT(in_lobby(a) && a.game.lobby().rules == big);
}
#endif

GOC_TEST(cg16_mp_another_version_is_told_plainly) {
    Compat now;
    now.build = "1.6";
    now.rules = goc::core::current_save_version();
    Compat old = now;
    old.build = "1.5";
    old.protocol = 2;
    old.rules = 304;
    EXPECT_EQ(compat_problem(old, now), std::string("The host plays version 1.5 and you have 1.6. Both need the same version."));
    EXPECT_EQ(compat_problem(now, old), std::string("The host plays version 1.6 and you have 1.5. Both need the same version."));
}

// ---- matches -------------------------------------------------------------------------------------------

GOC_TEST(cg16_mp_three_seats_play_the_hosts_custom_game) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    const std::vector<Pc*> all{&h, &a, &b};
    // A guest's own Game Options must not matter.
    a.settings.set_int("DEFAULT_MONEY", 3000);
    a.settings.set_int("DEFAULT_HOODS", 10);
    a.settings.set_int("SP_FIX_ORIGINAL_BUGS", 1);
    b.settings.set_int("DEFAULT_TERRITORY", 7);
    b.settings.set_int("MAP_W", 48);
    // Nor the custom games the guests' programs played before: a new city and a ready-made one.
    const auto own = std::make_shared<const CustomGame>(
        CustomGame{goctest::rules_with({{Rule::Money, 90000}, {Rule::Police, 0}, {Rule::WeekLength, 200}}), {}});
    EXPECT(a.session.start_pick("new:7", 1, 1, "B. Stone", own).started);
    EXPECT(b.session.start_pick("mp:Scene1", 1, 1, "C. Stone", own).started);
    const MatchRules r = custom("new:4244", test_settings(), {real_table("Hit Table.txt"), real_table("Hoods.txt")});
    EXPECT(!r.files[0].text.empty() && !r.files[1].text.empty());
    EXPECT(open_lobby(lan, h, {&a, &b}, r));
    EXPECT(a.game.lobby().rules == r && b.game.lobby().rules == r);
    EXPECT(start_playing(lan, h, {&a, &b}));
    if (!playing(h)) return;
    for (Pc* p : all) EXPECT(plays(*p, r));
    EXPECT(same_everywhere(all));
    for (Pc* p : all) {
        for (int g = 0; g < 3; ++g) EXPECT_EQ(cash(p->world, g), 20000);
        EXPECT_EQ(cash(p->world, 3), 9000);
        EXPECT_EQ(active_gangs(p->world), 4);
    }
    const int people = men_of(h.world, 0), rival = men_of(h.world, 3);
    std::printf("  cash %lld / %lld / %lld / %lld, men %d / %d / %d / %d\n", cash(h.world, 0), cash(h.world, 1),
                cash(h.world, 2), cash(h.world, 3), people, men_of(h.world, 1), men_of(h.world, 2), rival);
    EXPECT(men_of(h.world, 1) == people && men_of(h.world, 2) == people);
    EXPECT_EQ(people - rival, 3);   // 9 hoods for every person, 6 for the computer
    std::printf("  cars %d / %d / %d / %d, businesses protected %d / %d / %d / %d\n", h.world.garage_car_count(0),
                h.world.garage_car_count(1), h.world.garage_car_count(2), h.world.garage_car_count(3),
                protected_by(h.world, 0), protected_by(h.world, 1), protected_by(h.world, 2), protected_by(h.world, 3));
    for (int g = 0; g < 3; ++g) {
        EXPECT_EQ(h.world.garage_car_count(static_cast<std::size_t>(g)), 3);
        EXPECT(protected_by(h.world, g) > protected_by(h.world, 3));
    }
    EXPECT_EQ(h.world.garage_car_count(3), 1);
    for (unsigned week = 1; week <= 3; ++week) {
        a.cmd.issue_order(patrol(a));
        b.cmd.issue_order(patrol(b));
        EXPECT(begin_all(lan, all));
        EXPECT(to_next_book(lan, h, all));
        lan.pass(300);
        EXPECT_EQ(h.world.week(), week);
        EXPECT(same_everywhere(all));
        std::printf("  week %u: tick %llu, state %016llx on all three\n", week,
                    static_cast<unsigned long long>(h.world.sim_ticks()),
                    static_cast<unsigned long long>(replay_state_hash(h.world)));
    }
    EXPECT(h.game.match()->stopped().empty() && h.game.match()->checks_passed() >= 3);
}

// "Gangs in the city" counts the people too: never fewer than those who play, and whoever sat above the
// last gang moves down.
GOC_TEST(cg16_mp_never_fewer_gangs_than_people) {
    NEED_GAME();
    const CustomRules two = goctest::rules_with({{Rule::Gangs, 2}});
    {
        Lan lan;
        Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
        const std::vector<Pc*> all{&h, &a, &b};
        EXPECT(open_lobby(lan, h, {&a, &b}, custom("new:4244", two)));
        EXPECT(start_playing(lan, h, {&a, &b}));
        if (!playing(h)) return;
        for (Pc* p : all) EXPECT_EQ(active_gangs(p->world), 3);
        EXPECT(same_everywhere(all));
    }
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    EXPECT(open_lobby(lan, h, {&a, &b}, custom("new:4244", two)));
    EXPECT_EQ(b.game.seat(), 2);
    a.game.leave();
    lan.pass(200);
    EXPECT(start_playing(lan, h, {&b}));
    if (!playing(h)) return;
    EXPECT(h.game.seat() == 0 && b.game.seat() == 1);
    EXPECT(b.world.local_gang() == 1);
    EXPECT(active_gangs(h.world) == 2 && active_gangs(b.world) == 2);
    EXPECT(same_everywhere({&h, &b}));
    EXPECT(begin_all(lan, {&h, &b}) && to_next_book(lan, h, {&h, &b}));
    lan.pass(300);
    EXPECT(h.world.week() == 1 && same_everywhere({&h, &b}));
}

GOC_TEST(cg16_mp_a_ready_made_city_gives_every_person_the_players_money) {
    NEED_GAME();
    Lan lan;
    Pc &h = lan.add(), &a = lan.add();
    const std::vector<Pc*> all{&h, &a};
    const MatchRules r = custom("mp:Scene1", test_settings());
    EXPECT(open_lobby(lan, h, {&a}, r) && start_playing(lan, h, {&a}));
    if (!playing(h)) return;
    for (Pc* p : all) {
        EXPECT(plays(*p, r));
        EXPECT(cash(p->world, 0) == 20000 && cash(p->world, 1) == 20000);
        for (int g = 2; g < static_cast<int>(p->world.gangs().size()) && g < 4; ++g)
            if (p->world.gangs()[static_cast<std::size_t>(g)].active) EXPECT_EQ(cash(p->world, g), 9000);
    }
    std::printf("  cash %lld / %lld / %lld / %lld\n", cash(h.world, 0), cash(h.world, 1), cash(h.world, 2),
                cash(h.world, 3));
    EXPECT(same_everywhere(all));
    EXPECT(begin_all(lan, all) && to_next_book(lan, h, all));
    lan.pass(300);
    EXPECT(h.world.week() == 1 && same_everywhere(all));
}

// ---- match files and coming back -----------------------------------------------------------------------

GOC_TEST(cg16_mp_the_match_file_keeps_the_custom_game) {
    MatchSave save;
    save.build = "1.6";
    save.rules = goc::core::current_save_version();
    save.setup.match_id = 7;
    save.setup.rules = rules("mp:Scene1");
    for (int i = 0; i < 4; ++i) {
        save.setup.seats.push_back({i < 2, {}, i});
        save.names[static_cast<std::size_t>(i)] = "p";
    }
    save.playing = 3;
    save.city = std::vector<std::uint8_t>(5000, 3);
    std::string why;
    // Writes it to an empty folder; returns the file, its bytes in `file`.
    std::vector<std::uint8_t> file;
    const auto store = [&](const char* name) {
        const fs::path dir = fresh_dir(name);
        EXPECT(write_match_save(dir, save, why));
        const auto found = list_match_saves(dir);
        EXPECT_EQ(found.size(), 1u);
        if (found.empty()) return fs::path{};
        std::ifstream in(found[0].file, std::ios::binary);
        file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return found[0].file;
    };
    const auto version = [&] { return file.size() > 6 ? file[4] + 256 * file[5] : 0; };

    // A normal match is version 3, one with a custom game 4 (1 and 2 had no list of the players who are out).
    const fs::path plain = store("goc_cg16_mp_plain");
    EXPECT_EQ(version(), 3);
    const std::size_t plain_size = file.size();
    const auto plain_back = read_match_save(plain);
    EXPECT(plain_back && !plain_back->setup.rules.custom() && plain_back->city == save.city);

    // The largest a custom game can be is still read back.
    std::vector<ModFile> files;
    for (std::size_t i = 0; i < kMaxModBytes / kMaxModFileBytes; ++i)
        files.push_back(filler("big" + std::to_string(i) + ".txt", kMaxModFileBytes));
    save.setup.rules = custom("mp:Scene1", test_settings(), files);
    const fs::path big = store("goc_cg16_mp_big");
    EXPECT_EQ(version(), 4);
    std::printf("  a normal match %zu bytes, with a full mod %zu\n", plain_size, file.size());
    const auto back = read_match_save(big);
    EXPECT(back && back->setup.rules == save.setup.rules && back->city == save.city);
    const auto head = read_match_save(big, true);
    EXPECT(head && head->setup.rules == save.setup.rules);
    // Cut short it is refused.
    for (const std::size_t n : {file.size() - 1, file.size() - kMaxModFileBytes, plain_size}) {
        std::ofstream out(big, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(n));
        out.close();
        EXPECT(!read_match_save(big));
    }
}

namespace {

// A match of this custom game: one player's program dies and comes back, then the host is lost and another
// opens the match from his file.
void come_back_and_open_again(const MatchRules& r) {
    const fs::path da = fresh_dir("goc_cg16_mp_a"), db = fresh_dir("goc_cg16_mp_b");
    Lan lan;
    Pc &h = lan.add(), &a = lan.add(), &b = lan.add();
    a.save_to(da);
    b.save_to(db);
    EXPECT(open_lobby(lan, h, {&a, &b}, r) && start_playing(lan, h, {&a, &b}));
    if (!playing(h)) return;
    EXPECT(begin_all(lan, {&h, &a, &b}));
    lan.pass(2000);
    // b's program dies and is started again: it has nothing but its seat key.
    b.wire->set_cut(true);
    b.frozen = true;
    Pc& again = lan.add();
    again.save_to(db);
    std::string why;
    EXPECT(again.game.join("31998", player("X", "Y", 0), why));
    EXPECT(lan.run(60000, [&] { return playing(again); }));
    if (!playing(again)) return;
    EXPECT(again.game.seat() == 2 && plays(again, r));
    EXPECT(to_next_book(lan, h, {&h, &a, &again}));
    lan.pass(300);
    EXPECT(h.world.week() == 1 && same_everywhere({&h, &a, &again}));

    // The host is lost; a opens the match from his own file.
    h.frozen = true;
    h.wire->set_cut(true);
    EXPECT(lan.run(200000, [&] { return a.game.phase() == Phase::idle && again.game.phase() == Phase::idle; }));
    lan.pcs.erase(lan.pcs.begin());   // its port is free again
    const auto found = list_match_saves(da);
    EXPECT(!found.empty());
    if (found.empty()) return;
    const auto save = read_match_save(found[0].file);
    EXPECT(save && save->setup.rules == r);
    if (!save) return;
    EXPECT(a.game.host_saved({}, *save, why));
    EXPECT(again.game.join("31998", player("X", "Y", 0), why) && lan.run(3000, [&] { return in_lobby(again); }));
    EXPECT(again.game.lobby().rules == r);
    EXPECT(start_playing(lan, a, {&again}));
    if (!playing(a)) return;
    EXPECT(a.world.week() == 1 && plays(a, r) && plays(again, r));
    EXPECT(same_everywhere({&a, &again}));
    std::printf("  opened again at week %u, state %016llx\n", a.world.week(),
                static_cast<unsigned long long>(replay_state_hash(a.world)));
    lan.pass(200);
    EXPECT(begin_all(lan, {&a, &again}) && to_next_book(lan, a, {&a, &again}));
    lan.pass(300);
    EXPECT(a.world.week() == 2 && same_everywhere({&a, &again}));
}

}  // namespace

GOC_TEST(cg16_mp_come_back_and_open_the_match_again) {
    NEED_GAME();
    come_back_and_open_again(custom("new:4244", test_settings(), {real_table("Hoods.txt")}));
}

GOC_TEST(cg16_mp_come_back_to_a_ready_made_city) {
    NEED_GAME();
    come_back_and_open_again(custom("mp:Scene1", test_settings(), {real_table("Hoods.txt")}));
}

// The largest match there is: two people among eight gangs on the largest map, with tables of a mod.
GOC_TEST(cg16_mp_two_people_among_eight_gangs) {
    NEED_GAME();
    CustomRules s = test_settings();
    s.set(Rule::Gangs, 8);
    s.set(Rule::MapWidth, 51);
    s.set(Rule::MapHeight, 51);
    s.set(Rule::FirstDay, 2);   // at war
    s.set(Rule::RivalHoods, 12);
    const MatchRules r = custom("new:4245", s, {real_table("Hit Table.txt"), real_table("CART.txt")});
    const fs::path folder = fresh_dir("goc_cg16_mp_eight");
    Lan lan;
    Pc &h = lan.add(), &b = lan.add();
    b.save_to(folder);
    EXPECT(open_lobby(lan, h, {&b}, r) && start_playing(lan, h, {&b}));
    if (!playing(h)) return;
    EXPECT(plays(h, r) && plays(b, r) && same_everywhere({&h, &b}));
    EXPECT_EQ(active_gangs(h.world), 8);
    b.cmd.issue_order(patrol(b));
    EXPECT(begin_all(lan, {&h, &b}) && to_next_book(lan, h, {&h, &b}));
    lan.pass(300);
    EXPECT(h.world.week() == 1 && same_everywhere({&h, &b}));

    // In the second week the guest's program dies and is started again.
    EXPECT(begin_all(lan, {&h, &b}));
    lan.pass(2000);
    b.wire->set_cut(true);
    b.frozen = true;
    Pc& again = lan.add();
    again.save_to(folder);
    std::string why;
    EXPECT(again.game.join("31998", player("X", "Y", 0), why));
    EXPECT(lan.run(60000, [&] { return playing(again); }));
    if (!playing(again)) return;
    EXPECT(again.game.seat() == 1 && plays(again, r));
    EXPECT(to_next_book(lan, h, {&h, &again}));
    lan.pass(300);
    EXPECT(h.world.week() == 2 && same_everywhere({&h, &again}));
    EXPECT(h.game.match()->stopped().empty());
    for (int g = 0; g < 8; ++g)
        std::printf("  gang %d: %d men, $%lld, protects %d\n", g, men_of(h.world, g), cash(h.world, g), protected_by(h.world, g));
    std::printf("  state %016llx on both\n", static_cast<unsigned long long>(replay_state_hash(h.world)));
}

#if GOC_MULTIPLAYER
// Whoever comes back is sent the mod and then the city, which holds the mod once more: all of it may wait
// to be sent at once.
GOC_TEST(cg16_mp_the_network_takes_a_mod_and_a_city_at_once) {
    goc::net::NetSession host(goc::net::make_gns_transport()), guest(goc::net::make_gns_transport());
    std::string why;
    int port = 0;
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = getpid();
#endif
    for (int i = 0; i < 50 && port == 0; ++i) {
        const int p = 48000 + (pid / 4 * 50 + i) % 900;
        if (host.host({static_cast<std::uint16_t>(p), 1, true}, why)) port = p;
    }
    EXPECT(port != 0);
    if (port == 0) return;
    EXPECT(guest.join("127.0.0.1:" + std::to_string(port), why));
    const auto start = std::chrono::steady_clock::now();
    const auto now = [&] {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
    };
    while ((host.peers().empty() || guest.peers().empty()) && now() < 20000) {
        host.update(now());
        guest.update(now());
        (void)host.take_events();
        (void)guest.take_events();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT(!host.peers().empty());
    if (host.peers().empty()) return;
    // The mod, the same mod inside the city, and 4 MB of city around it.
    const std::size_t burst = 2 * kMaxModBlock + 4 * 1024 * 1024;
    const std::vector<std::uint8_t> part(kPartBytes, 7);
    std::size_t taken = 0;
    while (taken < burst && host.send(host.peers()[0], part)) taken += part.size();
    std::printf("  %zu of %zu bytes taken at once\n", taken, burst);
    EXPECT(taken >= burst);
}
#endif
