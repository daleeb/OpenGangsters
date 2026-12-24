#include "game/mp/online_list.h"

#include <algorithm>
#include <cstdio>

namespace goc::game::mp {

namespace {

using net::Json;
using net::WebEvent;

constexpr const char* kSchema = "opengangsters";
constexpr const char* kTopic = "realtime:opengangsters-listings";

// UTF-8 to the fonts' Latin-1; what they cannot draw becomes '?'. Control characters go.
std::string latin1(std::string_view s, std::size_t most) {
    std::string out;
    for (std::size_t i = 0; i < s.size() && out.size() < most;) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        if (c >= 0x20 && c < 0x7F) {
            out += s[i];
        } else if (n == 2 && (c == 0xC2 || c == 0xC3) && i + 1 < s.size()) {
            const auto v = static_cast<unsigned char>(((c & 3) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F));
            if (v > 0xA0) out += static_cast<char>(v);
        } else if (c >= 0x80) {
            out += '?';
        }
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool is_uuid(std::string_view s) {
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : !((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    }
    return true;
}

std::string lower(std::string s) {
    for (char& c : s) {
        const auto u = static_cast<unsigned char>(c);
        if ((u >= 'A' && u <= 'Z') || (u >= 0xC0 && u <= 0xDE && u != 0xD7)) c = static_cast<char>(u + 32);
    }
    return s;
}

}  // namespace

std::optional<OnlineGame> read_online_game(const Json& row) {
    OnlineGame g;
    g.id = row["room_id"].text;
    g.name = latin1(row["name"].text, 48);
    g.build = latin1(row["build"].text, 32);
    g.map = latin1(row["map"].text, 80);
    g.players = static_cast<int>(std::clamp<std::int64_t>(row["players"].integer(-1), -1, 99));
    g.seats = static_cast<int>(std::clamp<std::int64_t>(row["seats"].integer(-1), -1, 99));
    g.planning_seconds = static_cast<int>(std::clamp<std::int64_t>(row["planning_seconds"].integer(-1), -1, 1'000'000));
    g.joinable = row["joinable"].truth();
    g.locked = row["locked"].truth();
    g.revision = row["revision"].integer(0);
    if (!is_uuid(g.id) || g.name.empty() || g.build.empty() || g.map.empty() || g.seats < 2 || g.seats > 4 ||
        g.players < 1 || g.players > g.seats || g.planning_seconds < 0 || g.planning_seconds > 86400 ||
        g.revision < 1)
        return std::nullopt;
    g.joinable = g.joinable && g.players < g.seats;
    return g;
}

std::vector<std::size_t> filter_games(const std::vector<OnlineGame>& games, const OnlineFilter& f,
                                      const std::string& my_build) {
    std::vector<std::size_t> out;
    const std::string want = lower(f.search);
    std::vector<std::string> names;
    for (const OnlineGame& g : games) names.push_back(lower(g.name));
    for (std::size_t i = 0; i < games.size(); ++i) {
        const OnlineGame& g = games[i];
        if ((f.only_joinable && !g.joinable) || (f.only_mine && g.build != my_build) || (f.no_password && g.locked)) continue;
        if (!want.empty() && names[i].find(want) == std::string::npos && lower(g.map).find(want) == std::string::npos) continue;
        out.push_back(i);
    }
    const auto can = [&](std::size_t i) { return games[i].joinable && games[i].build == my_build; };
    std::sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
        if (can(a) != can(b)) return can(a);
        return names[a] != names[b] ? names[a] < names[b] : games[a].id < games[b].id;
    });
    return out;
}

std::string clean_code(std::string_view typed) {
    std::string out;
    for (char c : typed) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z' && c != 'U')) out += c;
        else if (c != ' ' && c != '-') return {};
    }
    return out.size() == 10 ? out : std::string{};
}

// ---- asking -------------------------------------------------------------------------------------------

bool OnlineList::web() {
    if (web_) return true;
    if (!available()) return false;
    web_ = make_ ? make_() : nullptr;
    no_web_ = !web_;
    return web_ != nullptr;
}

void OnlineList::browse(bool on) {
    if (on == on_) return;
    if (on && !web()) return;
    on_ = on;
    if (on) {
        want_ = true;
        failed_ = false;
        fails_ = drops_ = 0;
        retry_at_ = 0;
        state_ = State::loading;
        return;
    }
    web_->close_socket();
    link_ = Link::closed;
    fetch_id_ = 0;
    have_list_ = fresh_ = want_ = false;
    games_.clear();
    since_.clear();
    state_ = State::off;
}

void OnlineList::refresh() {
    if (!on_ || (asked_at_ != 0 && now_ - asked_at_ < kRefreshMs)) return;
    asked_at_ = now_;
    want_ = true;
    if (link_ == Link::closed) retry_at_ = now_;       // he need not wait for the next try either
}

void OnlineList::fetch() {
    want_ = false;
    fetch_id_ = next_id_++;
    fetch_at_ = now_;
    since_.clear();
    net::WebRequest r;
    r.path = "/rest/v1/listings?select=room_id,name,build,map,players,seats,planning_seconds,joinable,locked,revision"
             "&order=joinable.desc,room_id&limit=" + std::to_string(kMost);
    r.headers = {{"apikey", key_}, {"Accept", "application/json"}, {"Accept-Profile", kSchema}};
    web_->request(fetch_id_, std::move(r));
}

void OnlineList::find_code(const std::string& typed) {
    const std::string code = clean_code(typed);
    if (code_state_ == CodeState::asking) return;
    if (code.empty()) {
        code_state_ = CodeState::unknown;
        return;
    }
    if (!web()) {
        code_state_ = CodeState::failed;
        return;
    }
    code_state_ = CodeState::asking;
    code_id_ = next_id_++;
    code_by_ = now_ + kAnswerMs;
    net::WebRequest r;
    r.path = "/rest/v1/rpc/find_by_code";
    r.headers = {{"apikey", key_}, {"Accept", "application/json"}, {"Content-Type", "application/json"},
                 {"Content-Profile", kSchema}};
    r.body = "{\"code\":" + net::json_quote(code) + "}";
    web_->request(code_id_, std::move(r));
}

// ---- answers ------------------------------------------------------------------------------------------

void OnlineList::apply(const Change& c) {
    const auto at = std::find_if(games_.begin(), games_.end(), [&](const OnlineGame& g) { return g.id == c.game.id; });
    if (c.removed) {
        if (at != games_.end()) games_.erase(at);
    } else if (at == games_.end()) {
        if (games_.size() < kMost) games_.push_back(c.game);
    } else if (at->revision < c.game.revision) {
        *at = c.game;
    }
}

void OnlineList::on_list(const WebEvent& e) {
    fetch_id_ = 0;
    Json rows;
    if (e.status != 200 || !net::parse_json(e.text, rows) || !rows.is(Json::Kind::array)) {
        if (!failed_)
            std::printf("[online] no game list: %s %ld %.160s\n", e.status ? "answer" : "no answer", e.status, e.text.c_str());
        failed_ = true;
        ++fails_;
        next_fetch_ = now_ + std::min(kRecheckMs, kPollMs << std::min(fails_ - 1, 3));
        return;
    }
    failed_ = false;
    fails_ = 0;
    good_at_ = now_;
    games_.clear();
    for (const Json& row : rows.items)
        if (auto g = read_online_game(row)) apply({false, std::move(*g)});
    // The answer may be older than what has come in since the question.
    for (const Change& c : since_) apply(c);
    since_.clear();
    have_list_ = true;
    // Only a list asked for after the link joined has no gap before the first change.
    if (link_ == Link::joined && fetch_at_ >= joined_at_) fresh_ = true;
    next_fetch_ = now_ + (link_ == Link::joined ? kRecheckMs : kPollMs);
}

void OnlineList::on_code(const WebEvent& e) {
    code_id_ = 0;
    code_state_ = CodeState::failed;
    Json rows;
    if (e.status != 200 || !net::parse_json(e.text, rows) || rows.items.size() != 1) {
        std::printf("[online] invite code: answer %ld %.160s\n", e.status, e.text.c_str());
        return;
    }
    const std::string& s = rows.items[0]["status"].text;
    if (s == "unknown") code_state_ = CodeState::unknown;
    if (s == "expired") code_state_ = CodeState::expired;
    if (s != "open" && s != "full" && s != "started") return;
    const auto g = read_online_game(rows.items[0]);
    if (!g) return;
    code_game_ = *g;
    code_state_ = s == "open" ? CodeState::open : s == "full" ? CodeState::full : CodeState::started;
}

// ---- live updates (Supabase Realtime, protocol 1.0.0) -------------------------------------------------------

void OnlineList::drop_link(const char* why) {
    std::printf("[online] live updates off: %s\n", why);
    web_->close_socket();
    link_ = Link::closed;
    fresh_ = false;
    retry_at_ = now_ + std::min(kRetryMostMs, kRetryMs << std::min(drops_, 6));
    ++drops_;
    next_fetch_ = std::min(next_fetch_, now_ + kPollMs);
}

void OnlineList::on_message(const std::string& text) {
    Json m;
    if (!net::parse_json(text, m)) return;
    const std::string& event = m["event"].text;
    const Json& p = m["payload"];
    if (m["topic"].text == "phoenix") {
        if (event == "phx_reply") beat_open_ = false;
        return;
    }
    if (m["topic"].text != kTopic) return;
    if (event == "phx_reply" && link_ == Link::joining) {
        if (p["status"].text != "ok") drop_link("the server refused the subscription");
    } else if (event == "phx_close" || event == "phx_error") {
        drop_link("the server closed the subscription");
    } else if (event == "system" && p["extension"].text == "postgres_changes") {
        if (p["status"].text != "ok") {
            drop_link(p["message"].text.substr(0, 160).c_str());
        } else if (link_ == Link::joining) {
            // From here on every change is sent: a list asked for now has no gap after it.
            link_ = Link::joined;
            joined_at_ = now_;
            want_ = true;
        }
    } else if (event == "postgres_changes") {
        const Json& d = p["data"];
        if (d["schema"].text != kSchema || d["table"].text != "listings") return;
        Change c;
        c.removed = d["type"].text == "DELETE";
        if (c.removed) {
            c.game.id = d["old_record"]["room_id"].text;
        } else if (auto g = read_online_game(d["record"])) {
            c.game = std::move(*g);
        } else {
            want_ = true;        // a row that came incomplete or odd: ask for the list again
            return;
        }
        if (have_list_) apply(c);
        if (fetch_id_ == 0) return;
        if (since_.size() < 4 * kMost) since_.push_back(std::move(c));
        else want_ = true;       // too much to remember: this answer will not do
    }
}

void OnlineList::update(std::uint64_t now_ms) {
    now_ = now_ms;
    if (!web_) return;
    std::vector<WebEvent> events;
    web_->poll(events);
    for (const WebEvent& e : events) {
        if (e.kind == WebEvent::Kind::reply) {
            if (e.id == code_id_ && code_id_ != 0) on_code(e);
            else if (e.id == fetch_id_ && fetch_id_ != 0) on_list(e);
            continue;
        }
        if (!on_ || link_ == Link::closed || e.id != link_id_) continue;
        if (e.kind == WebEvent::Kind::socket_open) {
            link_ = Link::joining;
            link_by_ = now_ + kJoinMs;
            beat_at_ = now_ + kHeartbeatMs;
            beat_open_ = false;
            web_->send_text(std::string("{\"topic\":\"") + kTopic +
                            "\",\"event\":\"phx_join\",\"payload\":{\"config\":{\"broadcast\":{\"ack\":false,\"self\":false},"
                            "\"presence\":{\"enabled\":false},\"private\":false,\"postgres_changes\":[{\"event\":\"*\","
                            "\"schema\":\"opengangsters\",\"table\":\"listings\"}]}},\"ref\":\"1\",\"join_ref\":\"1\"}");
            ref_ = 1;
        } else if (e.kind == WebEvent::Kind::socket_text) {
            on_message(e.text);
        } else {
            drop_link("the connection ended");
        }
    }
    if (code_state_ == CodeState::asking && now_ >= code_by_) {
        code_state_ = CodeState::failed;
        code_id_ = 0;
    }
    if (!on_) return;

    if (link_ == Link::closed && now_ >= retry_at_) {
        link_ = Link::opening;
        link_id_ = next_id_++;
        link_by_ = now_ + kAnswerMs;
        web_->open_socket(link_id_, "/realtime/v1/websocket?apikey=" + key_ + "&vsn=1.0.0");
    } else if ((link_ == Link::opening || link_ == Link::joining) && now_ >= link_by_) {
        drop_link("no answer in time");
    } else if ((link_ == Link::joining || link_ == Link::joined) && now_ >= beat_at_) {
        if (beat_open_) {
            drop_link("the server went silent");
        } else {
            beat_open_ = true;
            beat_at_ = now_ + kHeartbeatMs;
            web_->send_text("{\"topic\":\"phoenix\",\"event\":\"heartbeat\",\"payload\":{},\"ref\":\"" +
                            std::to_string(++ref_) + "\"}");
        }
    }
    if (link_ == Link::joined && now_ - joined_at_ >= kRecheckMs) drops_ = 0;

    if (fetch_id_ != 0 && now_ - fetch_at_ >= kAnswerMs) on_list({WebEvent::Kind::reply, fetch_id_, 0, {}});
    if (fetch_id_ == 0 && (want_ || now_ >= next_fetch_)) fetch();
    if (failed_ && have_list_ && now_ - good_at_ >= kStaleMs) {
        games_.clear();
        have_list_ = false;
    }
    settle();
}

void OnlineList::settle() {
    if (failed_) state_ = State::offline;
    else if (!have_list_) state_ = State::loading;
    else state_ = link_ == Link::joined && fresh_ ? State::live : State::polling;
}

}  // namespace goc::game::mp
