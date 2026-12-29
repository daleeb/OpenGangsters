#include "game/mp/online_room.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <utility>

namespace goc::game::mp {

namespace {

using net::Json;
using net::json_quote;

// The game's Latin-1 as UTF-8, without what the lobby refuses in a name.
std::string utf8(const std::string& s, std::size_t most) {
    std::string out;
    std::size_t n = 0;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0xAD || (c == ' ' && out.empty())) continue;
        if (n++ == most) break;
        if (c < 0x80) out += ch;
        else out += {static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F))};
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
std::string hex(const std::vector<std::uint8_t>& b) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    s.reserve(b.size() * 2);
    for (const std::uint8_t c : b) s += {kDigits[c >> 4], kDigits[c & 15]};
    return s;
}
bool unhex(const std::string& s, std::vector<std::uint8_t>& out) {
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    out.clear();
    if (s.empty() || s.size() % 2 != 0 || s.size() > 8192) return false;
    for (std::size_t i = 0; i < s.size(); i += 2) {
        const int a = digit(s[i]), b = digit(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(static_cast<std::uint8_t>(a * 16 + b));
    }
    return true;
}
std::string yes(bool b) { return b ? "true" : "false"; }

}  // namespace

void OnlineRoom::ask(Ask what, const std::string& action, const std::string& body) {
    asking_ = what;
    ask_id_ = next_id_;
    ask_by_ = now_ + kAnswerMs;
    tell(action, body);
}

void OnlineRoom::tell(const std::string& action, const std::string& body) {
    net::WebRequest r;
    r.path = "/functions/v1/lobby";
    r.headers = {{"apikey", key_}, {"Accept", "application/json"}, {"Content-Type", "application/json"}};
    r.body = "{\"action\":\"" + action + "\"" + body + "}";
    web_->request(next_id_++, std::move(r));
}

std::string OnlineRoom::facts_json(bool all) const {
    std::string s;
    if (all) s = "\"name\":" + json_quote(utf8(name_, 48)) + ",\"build\":" + json_quote(build_) + ",";
    else s = "\"started\":" + yes(facts_.started) + ",";
    const std::string map = utf8(facts_.map, 80);
    return s + "\"listed\":" + yes(facts_.listed) + ",\"locked\":" + yes(facts_.locked) + ",\"map\":" +
           json_quote(map.empty() ? "City" : map) + ",\"players\":" + std::to_string(facts_.players) +
           ",\"seats\":" + std::to_string(facts_.seats) + ",\"planning_seconds\":" + std::to_string(facts_.planning_seconds);
}

std::string OnlineRoom::send_json(bool host) const {
    std::string s = ",\"after\":\"" + after_ + "\"";
    for (std::size_t i = 0; i < sending_; ++i) {
        s += i == 0 ? ",\"send\":[{" : ",{";
        if (host) s += "\"to\":" + json_quote(out_[i].who) + ",";
        s += "\"data\":\"" + hex(out_[i].data) + "\"}";
    }
    return sending_ != 0 ? s + "]" : s;
}

std::string OnlineRoom::secret_json() const {
    return ",\"room\":" + json_quote(room_) + ",\"token\":" + json_quote(token_);
}

void OnlineRoom::forget() {
    asking_ = Ask::none;
    ask_id_ = 0;
    out_.clear();
    settled_.clear();
    sending_ = settling_ = 0;
    after_ = "0";
    fails_ = 0;
    next_ = busy_until_ = 0;
}

// ---- the host --------------------------------------------------------------------------------------

void OnlineRoom::host(const std::string& name, const std::string& build, const RoomFacts& facts) {
    close();
    if (!web_ && available()) {
        web_ = make_ ? make_() : nullptr;
        no_web_ = !web_;
    }
    if (!web_) return;
    host_ = true;
    guest_ = false;
    name_ = name;
    build_ = build;
    facts_ = facts;
    state_ = State::opening;
}

void OnlineRoom::change(const RoomFacts& facts) {
    if (host_) facts_ = facts;
}

void OnlineRoom::want_code(bool on) {
    if (host_) code_wish_ = on ? 1 : -1;
}

void OnlineRoom::close() {
    if (host_ && web_) {
        if (asking_ == Ask::open) orphan_ = ask_id_;
        else if (!token_.empty()) {
            closing_ = next_id_;
            tell("close", secret_json());
        }
    }
    if (guest_ && web_ && !ticket_.empty()) tell("guest", ",\"ticket\":" + json_quote(ticket_) + ",\"done\":true");
    host_ = guest_ = back_ = expect_ = false;
    hung_up_ = true;
    state_ = State::off;
    code_wish_ = code_asked_ = 0;
    for (std::string* s : {&room_, &token_, &code_, &ticket_, &enter_room_, &enter_code_, &problem_}) s->clear();
    call_ = 0;
    forget();
}

// The answer to an "open" whose game is gone, which is closed at once, or to a "close".
bool OnlineRoom::on_goodbye(const net::WebEvent& e) {
    if (closing_ != 0 && e.id == closing_) {
        closing_ = 0;
        return true;
    }
    if (orphan_ == 0 || e.id != orphan_) return false;
    orphan_ = 0;
    Json a;
    if (net::parse_json(e.text, a) && !a["token"].text.empty()) {
        closing_ = next_id_;
        tell("close", ",\"room\":" + json_quote(a["room"].text) + ",\"token\":" + json_quote(a["token"].text));
    }
    return true;
}

// B46: a request runs on a thread of its own, which ends with the program.
void OnlineRoom::finish(int most_ms) {
    using Clock = std::chrono::steady_clock;
    const auto until = Clock::now() + std::chrono::milliseconds(most_ms);
    while (web_ && (orphan_ != 0 || closing_ != 0) && Clock::now() < until) {
        std::vector<net::WebEvent> events;
        web_->poll(events);
        for (const net::WebEvent& e : events)
            if (e.kind == net::WebEvent::Kind::reply) (void)on_goodbye(e);
        if (orphan_ != 0 || closing_ != 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// ---- the guest --------------------------------------------------------------------------------------

void OnlineRoom::enter(const std::string& room, const std::string& code) {
    close();
    if (!web_ && available()) {
        web_ = make_ ? make_() : nullptr;
        no_web_ = !web_;
    }
    if (!web_) return;
    guest_ = true;
    enter_room_ = room;
    enter_code_ = code;
}

// ---- answers ----------------------------------------------------------------------------------------

void OnlineRoom::failed(const char* why) {
    if (fails_++ == 0) std::printf("[online] the lobby: %s\n", why);
    // B45: while a player is missing he calls every few seconds, and only for some minutes.
    next_ = now_ + std::min(expect_ ? kRetryMs : kRetryMostMs, kRetryMs << std::min(fails_ - 1, 4));
}

void OnlineRoom::on_signals(const Json& list, net::Transport* t) {
    for (const Json& s : list.items) {
        const std::int64_t id = s["id"].integer(0);
        if (id <= 0) continue;
        after_ = std::to_string(id);
        net::Signal one{host_ ? s["from"].text : std::string{}, 0, {}};
        if ((host_ && one.who.empty()) || !unhex(s["data"].text, one.data)) continue;
        busy_until_ = now_ + kQuietMs;
        if (t) t->give_signal(one);
    }
}

void OnlineRoom::on_answer(Ask what, long status, const std::string& text) {
    Json a;
    const bool ok = status == 200 && net::parse_json(text, a) && a.is(Json::Kind::object);
    const std::string s = ok ? a["status"].text : std::string{};
    if (what == Ask::open) {
        if (s != "ok" || a["room"].text.empty() || a["token"].text.empty()) {
            state_ = State::failing;
            return failed(s.empty() ? "no answer to a new game" : ("a new game was refused: " + s).c_str());
        }
        fails_ = 0;
        room_ = a["room"].text;
        token_ = a["token"].text;
        state_ = State::open;
        next_ = now_ + kSoonMs;
        if (code_wish_ == 0 && (!facts_.listed || !code_.empty())) code_wish_ = 1;
        code_.clear();                           // the old one led to the room that is gone
        std::printf("[online] the game is at the lobby\n");
    } else if (what == Ask::beat) {
        if (s == "unknown") {                    // swept away: this PC slept, or was off the internet
            std::printf("[online] the lobby has forgotten the game: opening it again\n");
            room_.clear();
            token_.clear();
            forget();
            state_ = State::opening;
            return;
        }
        if (s != "ok") {
            state_ = State::failing;
            told_.players = -1;                  // whatever it was, say it again
            if (s == "bad") {                    // no use saying it again
                out_.erase(out_.begin(), out_.begin() + static_cast<std::ptrdiff_t>(sending_));
                sending_ = 0;
            }
            return failed(s.empty() ? "no answer" : s.c_str());
        }
        fails_ = 0;
        state_ = State::open;
        out_.erase(out_.begin(), out_.begin() + static_cast<std::ptrdiff_t>(sending_));
        settled_.erase(settled_.begin(), settled_.begin() + static_cast<std::ptrdiff_t>(settling_));
        sending_ = settling_ = 0;
        if (code_asked_ != 0) {
            code_ = code_asked_ > 0 ? a["code"].text : std::string{};
            if (code_wish_ == code_asked_) code_wish_ = 0;
            code_asked_ = 0;
        }
        next_ = now_ + kSoonMs;
    } else if (what == Ask::join) {
        if (s != "ok" || a["ticket"].text.empty()) {
            const char* why = s == "full"      ? "The game is full."
                              : s == "started" ? "The match has already started."
                              : s == "expired" ? "This code has expired. Ask for a new one."
                              : s == "unknown" ? "The game is no longer there."
                              : s == "slow"    ? "Too many tries. Wait a minute."
                                               : "The lobby does not answer. Try again later.";
            if (!back_) {
                problem_ = why;
                hung_up_ = true;
            }
            return failed(why);
        }
        fails_ = 0;
        ticket_ = a["ticket"].text;
        enter_room_ = a["room"].text;            // where to call again after a lost connection
        enter_code_.clear();
        next_ = now_;
    } else if (what == Ask::talk) {
        if (s == "expired") {                    // through, or too late: the connection knows which
            hung_up_ = true;
            ticket_.clear();
            return;
        }
        if (s != "ok" && s != "bad") return failed(s.empty() ? "no answer" : s.c_str());
        fails_ = 0;
        out_.erase(out_.begin(), out_.begin() + static_cast<std::ptrdiff_t>(sending_));
        sending_ = 0;
        next_ = now_ + kBusyMs;
    }
}

// ---- every frame -------------------------------------------------------------------------------------

void OnlineRoom::update(std::uint64_t now_ms, net::Transport* transport, bool calling) {
    now_ = now_ms;
    if (!web_) return;
    std::vector<net::WebEvent> events;
    web_->poll(events);
    for (const net::WebEvent& e : events) {
        if (e.kind != net::WebEvent::Kind::reply) continue;
        if (on_goodbye(e)) continue;
        if (ask_id_ == 0 || e.id != ask_id_) continue;
        const Ask what = std::exchange(asking_, Ask::none);
        ask_id_ = 0;
        on_answer(what, e.status, e.text);
        Json a;
        if ((what == Ask::beat || what == Ask::talk) && e.status == 200 && net::parse_json(e.text, a))
            on_signals(a["signals"], transport);
    }
    if (asking_ != Ask::none && now_ >= ask_by_) {
        const Ask what = std::exchange(asking_, Ask::none);
        ask_id_ = 0;
        on_answer(what, 0, {});
    }

    std::vector<net::Signal> fresh;
    if (transport) transport->take_signals(fresh);
    if (host_ && transport)
        for (std::string& who : transport->take_settled()) settled_.push_back(std::move(who));
    for (net::Signal& s : fresh) {
        if (s.data.size() > 4096 || (host_ ? s.who.empty() : !guest_)) continue;
        if (guest_ && s.call != call_) {         // he calls (again): a ticket of its own
            if (!ticket_.empty()) tell("guest", ",\"ticket\":" + json_quote(ticket_) + ",\"done\":true");
            ticket_.clear();
            forget();
            call_ = s.call;
            hung_up_ = false;
        }
        if (out_.size() < 256) out_.push_back(std::move(s));
    }

    if (guest_ && !calling && !hung_up_) {
        if (!ticket_.empty()) tell("guest", ",\"ticket\":" + json_quote(ticket_) + ",\"done\":true");
        ticket_.clear();
        hung_up_ = true;
        forget();
    }
    if (asking_ != Ask::none) return;

    if (host_) {
        if (token_.empty()) {
            if (now_ >= next_) {
                // Keep what we sent so changes made before the reply go in the first update.
                told_ = facts_;
                told_.started = false;   // a new room always opens in the lobby
                ask(Ask::open, "open", "," + facts_json(true));
            }
            return;
        }
        const bool news = facts_ != told_ || code_wish_ != 0 || !out_.empty();
        const std::uint64_t quiet = facts_.started ? expect_ ? kExpectMs : kMatchMs : kLobbyMs;
        const std::uint64_t pause = now_ < busy_until_ ? kBusyMs : quiet;
        if (now_ < next_ || (!news && now_ < next_ - kSoonMs + pause)) return;
        sending_ = std::min<std::size_t>(out_.size(), 32);
        settling_ = settled_.size();
        std::string body = secret_json() + send_json(true);
        if (facts_ != told_) {
            body += ",\"set\":{" + facts_json(false) + "}";
            told_ = facts_;
        }
        code_asked_ = code_wish_;
        if (code_asked_ != 0) body += code_asked_ > 0 ? ",\"code\":\"new\"" : ",\"code\":\"none\"";
        for (std::size_t i = 0; i < settling_; ++i) body += (i == 0 ? ",\"done\":[" : ",") + json_quote(settled_[i]);
        if (settling_ != 0) body += "]";
        ask(Ask::beat, "host", body);
        return;
    }
    if (!guest_ || hung_up_ || now_ < next_) return;
    if (ticket_.empty()) {
        ask(Ask::join, "join", (enter_code_.empty() ? ",\"room\":" + json_quote(enter_room_)
                                                    : ",\"code\":" + json_quote(enter_code_)) +
                                   (back_ ? ",\"back\":true" : ""));
        return;
    }
    sending_ = std::min<std::size_t>(out_.size(), 32);
    ask(Ask::talk, "guest", ",\"ticket\":" + json_quote(ticket_) + send_json(false));
}

}  // namespace goc::game::mp
