// Everything that decides a match's starting city. The host fills it in and sends it; every
// PC builds its own copy from it (Session::start_match) and the starting states are compared before
// play. Nothing here may be read from a player's own settings afterwards.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/mp/wire.h"

namespace goc::game::mp {

inline constexpr std::size_t kMaxSeats = 4;   // the city's gang slots; the messages carry a count
inline constexpr std::size_t kNameMax = 24;

// Who a player is in the city: the Change Details page.
struct Identity {
    std::string first = "Louie", nick = "Hothouse", last = "Drake";
    bool female = false;
    std::int32_t ethnic = 0;
    std::uint32_t face = 0;
    bool operator==(const Identity&) const = default;
};

// The host's choices.
struct MatchRules {
    std::string city;             // "mp:<stem>", "<stem>" (Scenarios) or "new:<seed>"
    std::string city_name;        // as shown
    std::int32_t economy = 1;     // 0 weak / 1 normal / 2 strong (a new city; a scenario has its own)
    std::int32_t ai = 1;          // 0 passive / 1 normal / 2 aggressive / 3 random (a new city)
    std::int32_t money = 6000, hoods = 6, businesses = 1;             // a new city's opening
    std::int32_t gametype = 0;    // 0 last gang standing, 1 territory, 2 wealth, 3 power
    std::int32_t sg_territory = 100, sg_wealth = 100000, sg_power = 20;
    std::int32_t map_w = 40, map_h = 32;
    bool fix_original_bugs = false;
    bool host_german = false;     // the one rule the original takes from the PC's language
    std::int32_t planning_seconds = 0;   // 0 = no limit
    bool double_first_week = false;      // twice the time for the match's first week
    bool shared_clock = false;           // Speed needs everybody, anybody may pause; else the host alone
    bool operator==(const MatchRules&) const = default;

    bool new_city() const { return city.rfind("new:", 0) == 0; }
    // What the host may send and a guest accepts: known kinds of city and every value in range.
    bool valid() const {
        const auto in = [](std::int32_t v, std::int32_t lo, std::int32_t hi) { return v >= lo && v <= hi; };
        std::string rest = city;
        if (new_city()) rest = city.substr(4);
        else if (city.rfind("mp:", 0) == 0) rest = city.substr(3);
        if (rest.empty() || rest.size() > (new_city() ? 9u : 40u) || rest[0] == '0') return false;
        for (const char c : rest) {
            const bool digit = c >= '0' && c <= '9';
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (!digit && (new_city() || !(letter || c == ' ' || c == '_' || c == '-'))) return false;
        }
        return in(economy, 0, 2) && in(ai, 0, 3) && in(money, 3000, 10000) && in(hoods, 6, 10) &&
               in(businesses, 1, 10) && in(gametype, 0, 3) && in(sg_territory, 100, 500) &&
               in(sg_wealth, 100000, 500000) && in(sg_power, 20, 100) && in(map_w, 8, 64) &&
               in(map_h, 8, 64) && in(planning_seconds, 0, 24 * 3600);
    }
};

struct SeatSetup {
    bool human = false;
    Identity who;
    std::int32_t colour = 0;
    bool operator==(const SeatSetup&) const = default;
};

struct MatchSetup {
    std::uint64_t match_id = 0;
    std::uint32_t career_stamp = 1;   // the Hall of Fame's career number, in the shared save image
    MatchRules rules;
    std::vector<SeatSetup> seats;     // by gang
    bool operator==(const MatchSetup&) const = default;

    std::uint8_t human_mask() const {
        std::uint8_t m = 0;
        for (std::size_t g = 0; g < seats.size() && g < kMaxSeats; ++g)
            if (seats[g].human) m = static_cast<std::uint8_t>(m | (1u << g));
        return m;
    }
};

inline void put(Writer& w, const Identity& i) {
    w.str(i.first).str(i.nick).str(i.last).put(i.female).put(i.ethnic).put(i.face);
}
inline void get(Reader& r, Identity& i) {
    i.first = r.str(kNameMax);
    i.nick = r.str(kNameMax);
    i.last = r.str(kNameMax);
    i.female = r.get<bool>();
    i.ethnic = r.get<std::int32_t>() & 0xF;
    i.face = r.get<std::uint32_t>();
}
inline void put(Writer& w, const MatchRules& m) {
    w.str(m.city).str(m.city_name).put(m.economy).put(m.ai).put(m.money).put(m.hoods).put(m.businesses)
        .put(m.gametype).put(m.sg_territory).put(m.sg_wealth).put(m.sg_power).put(m.map_w).put(m.map_h)
        .put(m.fix_original_bugs).put(m.host_german).put(m.planning_seconds).put(m.double_first_week)
        .put(m.shared_clock);
}
inline void get(Reader& r, MatchRules& m) {
    m.city = r.str(48);
    m.city_name = r.str(80);
    for (std::int32_t* v : {&m.economy, &m.ai, &m.money, &m.hoods, &m.businesses, &m.gametype,
                            &m.sg_territory, &m.sg_wealth, &m.sg_power, &m.map_w, &m.map_h})
        *v = r.get<std::int32_t>();
    m.fix_original_bugs = r.get<bool>();
    m.host_german = r.get<bool>();
    m.planning_seconds = r.get<std::int32_t>();
    m.double_first_week = r.get<bool>();
    m.shared_clock = r.get<bool>();
}
inline void put(Writer& w, const MatchSetup& m) {
    w.put(m.match_id).put(m.career_stamp);
    put(w, m.rules);
    w.put(static_cast<std::uint16_t>(m.seats.size()));
    for (const SeatSetup& s : m.seats) {
        w.put(s.human);
        put(w, s.who);
        w.put(s.colour);
    }
}
inline void get(Reader& r, MatchSetup& m) {
    m.match_id = r.get<std::uint64_t>();
    m.career_stamp = r.get<std::uint32_t>();
    get(r, m.rules);
    m.seats.resize(r.count(kMaxSeats));
    for (SeatSetup& s : m.seats) {
        s.human = r.get<bool>();
        get(r, s.who);
        s.colour = r.get<std::int32_t>();
    }
}

}  // namespace goc::game::mp
