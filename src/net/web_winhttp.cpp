#include <charconv>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "net/web.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace goc::net {

bool parse_web_server(std::string_view url, WebServer& out) {
    WebServer s;
    if (url.starts_with("https://")) {
        url.remove_prefix(8);
    } else if (url.starts_with("http://")) {
        url.remove_prefix(7);
        s.secure = false;
        s.port = 80;
    } else {
        return false;
    }
    if (url.ends_with('/')) url.remove_suffix(1);
    if (const auto colon = url.find(':'); colon != std::string_view::npos) {
        const std::string_view digits = url.substr(colon + 1);
        const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), s.port);
        if (digits.empty() || r.ec != std::errc{} || r.ptr != digits.data() + digits.size() || s.port == 0) return false;
        url = url.substr(0, colon);
    }
    if (url.empty() || url.size() > 253) return false;
    for (const char c : url)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return false;
    s.host = url;
    if (!s.secure && s.host != "127.0.0.1" && s.host != "localhost") return false;
    out = s;
    return true;
}

#if defined(_WIN32)

namespace {

constexpr int kTimeoutMs = 8000;

std::wstring widen(std::string_view s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET v) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};

// Where the threads leave their events. It outlives the Web: a thread that is still waiting for the
// network when the player leaves finishes on its own, into nothing.
struct Inbox {
    std::mutex m;
    std::vector<WebEvent> events;
    int socket = 0;                      // the current one's id; others' events are dropped
    void put(WebEvent e) {
        const std::lock_guard lock(m);
        if (e.kind != WebEvent::Kind::reply && e.id != socket) return;
        events.push_back(std::move(e));
    }
};

// Session, connection and request, as far as sending the headers.
struct Call {
    Handle session, connect, request;
    bool open(const WebServer& s, const std::string& agent, const WebRequest& r, bool socket) {
        session.h = WinHttpOpen(widen(agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session.h) return false;
        WinHttpSetTimeouts(session.h, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
        connect.h = WinHttpConnect(session.h, widen(s.host).c_str(), s.port, 0);
        if (!connect.h) return false;
        request.h = WinHttpOpenRequest(connect.h, r.body.empty() ? L"GET" : L"POST", widen(r.path).c_str(), nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       s.secure ? WINHTTP_FLAG_SECURE : 0);
        if (!request.h) return false;
        DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
        DWORD logon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        WinHttpSetOption(request.h, WINHTTP_OPTION_AUTOLOGON_POLICY, &logon, sizeof(logon));
        if (socket && !WinHttpSetOption(request.h, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) return false;
        for (const auto& [name, value] : r.headers)
            if (!WinHttpAddRequestHeaders(request.h, widen(name + ": " + value).c_str(), static_cast<DWORD>(-1),
                                          WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
                return false;
        const auto n = static_cast<DWORD>(r.body.size());
        return WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                  n ? const_cast<char*>(r.body.data()) : WINHTTP_NO_REQUEST_DATA, n, n, 0) &&
               WinHttpReceiveResponse(request.h, nullptr);
    }
    long status() const {
        DWORD v = 0, size = sizeof(v);
        return WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                   WINHTTP_HEADER_NAME_BY_INDEX, &v, &size, WINHTTP_NO_HEADER_INDEX)
                   ? static_cast<long>(v) : 0;
    }
};

bool read_body(HINTERNET h, std::string& body) {
    for (;;) {
        DWORD ready = 0;
        if (!WinHttpQueryDataAvailable(h, &ready)) return false;
        if (ready == 0) return true;
        if (body.size() + ready > Web::kMaxReply) return false;
        const std::size_t at = body.size();
        body.resize(at + ready);
        DWORD got = 0;
        if (!WinHttpReadData(h, body.data() + at, ready, &got)) return false;
        body.resize(at + got);
    }
}

// One WebSocket: this thread opens it and reads, a second one writes, so that neither the game nor the
// reading ever waits for a slow line.
struct Socket {
    std::mutex m;
    std::condition_variable wake;
    std::deque<std::string> out;
    HINTERNET ws = nullptr;              // set once open; closing it ends the read
    bool stop = false;

    void end() {
        const std::lock_guard lock(m);
        stop = true;
        if (ws) WinHttpCloseHandle(ws);
        ws = nullptr;
        wake.notify_all();
    }
    void write_all() {
        std::unique_lock lock(m);
        for (;;) {
            wake.wait(lock, [&] { return stop || !out.empty(); });
            if (stop) return;
            const std::string text = std::move(out.front());
            out.pop_front();
            const HINTERNET h = ws;
            lock.unlock();
            const DWORD e = WinHttpWebSocketSend(h, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                                 const_cast<char*>(text.data()), static_cast<DWORD>(text.size()));
            lock.lock();
            if (e != NO_ERROR) return;   // the reader notices as well
        }
    }
    void read_all(int id, Inbox& in) {
        std::string text;
        std::vector<char> part(16 * 1024);
        for (;;) {
            HINTERNET h;
            {
                const std::lock_guard lock(m);
                if (stop) return;
                h = ws;
            }
            DWORD got = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
            if (WinHttpWebSocketReceive(h, part.data(), static_cast<DWORD>(part.size()), &got, &type) != NO_ERROR) return;
            if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return;
            text.append(part.data(), got);
            if (text.size() > Web::kMaxText) return;
            if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
                in.put({WebEvent::Kind::socket_text, id, 0, std::exchange(text, {})});
            else if (type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE)
                text.clear();            // the lobby sends none
        }
    }
};

class WinHttpWeb final : public Web {
public:
    WinHttpWeb(WebServer s, std::string agent) : server_(std::move(s)), agent_(std::move(agent)) {}
    ~WinHttpWeb() override { WinHttpWeb::close_socket(); }

    void request(int id, WebRequest r) override {
        std::thread([in = inbox_, s = server_, a = agent_, id, r = std::move(r)] {
            WebEvent e{WebEvent::Kind::reply, id, 0, {}};
            Call c;
            if (c.open(s, a, r, false)) {
                e.status = c.status();
                if (!read_body(c.request.h, e.text)) e = {WebEvent::Kind::reply, id, 0, {}};
            }
            in->put(std::move(e));
        }).detach();
    }

    void open_socket(int id, std::string path) override {
        close_socket();
        {
            const std::lock_guard lock(inbox_->m);
            inbox_->socket = id;
        }
        socket_ = std::make_shared<Socket>();
        std::thread([in = inbox_, sock = socket_, s = server_, a = agent_, id, path = std::move(path)] {
            {
                Call c;
                if (c.open(s, a, {path, {}, {}}, true) && c.status() == HTTP_STATUS_SWITCH_PROTOCOLS) {
                    const HINTERNET h = WinHttpWebSocketCompleteUpgrade(c.request.h, 0);
                    bool open = false;
                    {
                        const std::lock_guard lock(sock->m);
                        if (h && sock->stop) WinHttpCloseHandle(h);
                        else if (h) open = true;
                        if (open) sock->ws = h;
                    }
                    if (open) {
                        // A quiet line is normal; the list's own heartbeat finds a dead one.
                        DWORD forever = 0;
                        WinHttpSetOption(h, WINHTTP_OPTION_RECEIVE_TIMEOUT, &forever, sizeof(forever));
                        in->put({WebEvent::Kind::socket_open, id, 0, {}});
                        std::thread writer([sock] { sock->write_all(); });
                        sock->read_all(id, *in);
                        sock->end();
                        writer.join();
                    }
                }
            }
            in->put({WebEvent::Kind::socket_closed, id, 0, {}});
        }).detach();
    }

    void send_text(std::string text) override {
        if (!socket_) return;
        const std::lock_guard lock(socket_->m);
        if (socket_->stop || !socket_->ws) return;
        socket_->out.push_back(std::move(text));
        socket_->wake.notify_all();
    }

    void close_socket() override {
        if (!socket_) return;
        {
            const std::lock_guard lock(inbox_->m);
            inbox_->socket = 0;
            std::erase_if(inbox_->events, [](const WebEvent& e) { return e.kind != WebEvent::Kind::reply; });
        }
        socket_->end();
        socket_.reset();
    }

    void poll(std::vector<WebEvent>& out) override {
        const std::lock_guard lock(inbox_->m);
        out.insert(out.end(), std::make_move_iterator(inbox_->events.begin()),
                   std::make_move_iterator(inbox_->events.end()));
        inbox_->events.clear();
    }

private:
    WebServer server_;
    std::string agent_;
    std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
    std::shared_ptr<Socket> socket_;
};

}  // namespace

std::unique_ptr<Web> make_web(const WebServer& server, const std::string& user_agent) {
    return std::make_unique<WinHttpWeb>(server, user_agent);
}
bool keep_openssl() { return true; }

#elif !GOC_MULTIPLAYER   // else web_openssl.cpp

std::unique_ptr<Web> make_web(const WebServer&, const std::string&) { return nullptr; }
bool keep_openssl() { return true; }

#endif

}  // namespace goc::net
