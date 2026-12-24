#include "game/mp/protocol.h"

namespace goc::game::mp {

namespace {

// One walker per message: the same field list writes and reads.
struct WriteFields {
    Writer w;
    template <class T> void num(T& v) { w.put(v); }
    void text(std::string& s, std::size_t most) { w.str(s.size() > most ? s.substr(0, most) : s); }
    void blob(std::vector<std::uint8_t>& v, std::size_t) { w.bytes(v); }
    template <class T> void part(T& v) { put(w, v); }
    template <std::size_t N> void raw(std::array<std::uint8_t, N>& v) { for (std::uint8_t c : v) w.put(c); }
    template <class T, class F> void list(std::vector<T>& v, std::size_t, F each) {
        w.put(static_cast<std::uint16_t>(v.size()));
        for (T& i : v) each(i);
    }
};
struct ReadFields {
    Reader r;
    template <class T> void num(T& v) { v = r.get<T>(); }
    void text(std::string& s, std::size_t most) { s = r.str(most); }
    void blob(std::vector<std::uint8_t>& v, std::size_t most) {
        const auto b = r.bytes(most);
        v.assign(b.begin(), b.end());
    }
    template <class T> void part(T& v) { get(r, v); }
    template <std::size_t N> void raw(std::array<std::uint8_t, N>& v) {
        for (std::uint8_t& c : v) c = r.get<std::uint8_t>();
    }
    template <class T, class F> void list(std::vector<T>& v, std::size_t most, F each) {
        v.assign(r.count(most), T{});
        for (T& i : v) each(i);
    }
};

template <class A> void io(A& a, Hello& m) {
    a.part(m.compat);
    a.text(m.name, kNameMax);
    a.part(m.who);
    a.num(m.colour);
    a.raw(m.password);
    a.num(m.match_id);
    a.raw(m.key);
}
template <class A> void io(A& a, Welcome& m) {
    a.num(m.protocol);
    a.num(m.room);
    a.num(m.locked);
    a.raw(m.salt);
    a.raw(m.nonce);
    a.num(m.match_id);
}
template <class A> void io(A& a, Refused& m) { a.text(m.why, kMaxTextBytes); a.num(m.kind); }
template <class A> void io(A& a, SeatKey& m) {
    a.num(m.match_id);
    a.raw(m.key);
    for (net::Key32& p : m.proofs) a.raw(p);
}
template <class A> void io(A& a, Restore& m) {
    a.num(m.why);
    a.part(m.setup);
    a.part(m.at);
    a.num(m.size);
    a.num(m.packed);
}
template <class A> void io(A& a, RestorePart& m) { a.num(m.at); a.blob(m.bytes, kPartBytes); }
template <class A> void io(A& a, Missing& m) { a.num(m.lost); a.num(m.copying); a.num(m.left_ms); }
template <class A> void io(A& a, Lobby& m) {
    a.num(m.revision);
    a.num(m.rules_revision);
    a.num(m.your_seat);
    a.part(m.rules);
    a.list(m.seats, kMaxSeats, [&](LobbySeat& s) {
        a.num(s.kind);
        a.text(s.name, kNameMax);
        a.part(s.who);
        a.num(s.colour);
        a.num(s.ready);
        a.num(s.host);
    });
    a.num(m.saved_week);
}
template <class A> void io(A& a, SeatRequest& m) {
    a.num(m.rules_revision);
    a.num(m.colour);
    a.num(m.ready);
}
template <class A> void io(A& a, MatchSetup& m) { a.part(m); }
template <class A> void io(A& a, Loaded& m) {
    a.num(m.match_id);
    a.text(m.error, kMaxTextBytes);
    a.num(m.hash);
    a.list(m.sections, 1024, [&](std::uint64_t& h) { a.num(h); });
}
template <class A> void io(A& a, StartFailed& m) { a.text(m.why, kMaxTextBytes); }
template <class A> void io(A& a, Go& m) { a.num(m.match_id); }
template <class A> void io(A& a, Command& m) {
    a.num(m.ticket);
    a.num(m.week);
    a.num(m.planning);
    a.blob(m.body, kMaxCommandBytes);
}
template <class A> void io(A& a, Turn& m) {
    a.num(m.limit);
    a.list(m.entries, kMaxEntries, [&](Entry& e) {
        a.num(e.kind);
        a.num(e.seq);
        a.num(e.tick);
        a.num(e.value);
        a.num(e.seat);
        if (e.kind != Entry::Kind::command) return;
        a.num(e.ticket);
        a.num(e.week);
        a.num(e.planning);
        a.blob(e.body, kMaxCommandBytes);
    });
}
template <class A> void io(A& a, Refusal& m) { a.num(m.ticket); a.num(m.why); }
template <class A> void io(A& a, Progress& m) {
    a.num(m.tick);
    a.num(m.seq);
    a.num(m.check);
    a.num(m.hash);
}
template <class A> void io(A& a, WeekReady& m) { a.num(m.week); a.num(m.ready); }
template <class A> void io(A& a, WeekStatus& m) { a.num(m.week); a.num(m.ready); a.num(m.playing); }
template <class A> void io(A& a, Stopped& m) { a.text(m.why, kMaxTextBytes); }
template <class A> void io(A& a, ClockWish& m) { a.num(m.speed); a.num(m.paused); }
template <class A> void io(A& a, ClockWishes& m) {
    for (std::uint8_t& s : m.speed) a.num(s);
    a.num(m.paused);
}
template <class A> void io(A& a, Surrender& m) { a.num(m.week); }
template <class A> void io(A& a, PlanningClock& m) { a.num(m.week); a.num(m.left_ms); a.num(m.running); }
template <class A> void io(A& a, ChatSay& m) { a.num(m.to); a.text(m.text, kMaxChatBytes); }
template <class A> void io(A& a, ChatLine& m) { a.num(m.from); a.num(m.to); a.text(m.text, kMaxChatBytes); }

// Values a well-formed message may still get wrong.
bool sound(const Lobby& m) {
    if (m.seats.empty() || m.your_seat >= m.seats.size()) return false;
    for (const LobbySeat& s : m.seats)
        if (s.kind > SeatKind::away || s.colour < 0 || s.colour > 3) return false;
    return true;
}
bool sound(const MatchSetup& m) {
    if (!m.rules.valid() || m.seats.size() != kMaxSeats) return false;
    unsigned colours = 0;
    for (const SeatSetup& s : m.seats) {
        if (s.colour < 0 || s.colour > 3) return false;
        colours |= 1u << s.colour;
    }
    return colours == 15;
}
bool sound(const Turn& m) {
    for (const Entry& e : m.entries)
        if (e.kind > Entry::Kind::surrender || e.seat >= kMaxSeats) return false;
    return true;
}
bool sound(const Refused& m) { return m.kind <= Refused::Why::password; }
bool sound(const Restore& m) {
    return m.why <= Restore::Why::differed && sound(m.setup) && m.size > 0 && m.size <= kMaxCityBytes &&
           m.packed > 0 && m.packed <= kMaxCityBytes && m.at.speed >= 0 && m.at.speed <= 4;
}
bool sound(const ClockWish& m) { return m.speed <= 4; }
bool sound(const ClockWishes& m) {
    for (const std::uint8_t s : m.speed)
        if (s > 4) return false;
    return true;
}
bool sound(const ChatSay& m) { return m.to == kChatAll || m.to < kMaxSeats; }
bool sound(const ChatLine& m) { return m.from < kMaxSeats && (m.to == kChatAll || m.to < kMaxSeats); }
template <class T> bool sound(const T&) { return true; }

template <class T> std::vector<std::uint8_t> write(Msg id, const T& m) {
    WriteFields a;
    a.w.put(id);
    T copy = m;
    io(a, copy);
    return std::move(a.w.out);
}
template <class T> bool read(Msg id, Bytes b, T& m) {
    ReadFields a{Reader{b}};
    if (a.r.get<Msg>() != id) return false;
    T v;
    io(a, v);
    if (!a.r.done() || !sound(v)) return false;
    m = std::move(v);
    return true;
}

}  // namespace

#define GOC_MSG(T, id)                                                       \
    std::vector<std::uint8_t> encode(const T& m) { return write(Msg::id, m); } \
    bool decode(Bytes b, T& m) { return read(Msg::id, b, m); }
GOC_MSG(Hello, hello)
GOC_MSG(Refused, refused)
GOC_MSG(Lobby, lobby)
GOC_MSG(SeatRequest, seat_request)
GOC_MSG(MatchSetup, start)
GOC_MSG(Loaded, loaded)
GOC_MSG(StartFailed, start_failed)
GOC_MSG(Go, go)
GOC_MSG(Command, command)
GOC_MSG(Turn, turn)
GOC_MSG(Refusal, refusal)
GOC_MSG(Progress, progress)
GOC_MSG(WeekReady, week_ready)
GOC_MSG(WeekStatus, week_status)
GOC_MSG(Stopped, stopped)
GOC_MSG(ClockWish, clock_wish)
GOC_MSG(ClockWishes, clock_wishes)
GOC_MSG(Surrender, surrender)
GOC_MSG(PlanningClock, planning_clock)
GOC_MSG(ChatSay, chat_say)
GOC_MSG(ChatLine, chat)
GOC_MSG(Welcome, welcome)
GOC_MSG(SeatKey, seat_key)
GOC_MSG(Restore, restore)
GOC_MSG(RestorePart, restore_part)
GOC_MSG(Missing, missing)
#undef GOC_MSG

}  // namespace goc::game::mp
