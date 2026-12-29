// The web connection where there is no WinHTTP: HTTP/1.1 and one WebSocket over OpenSSL.
// What it promises is in web.h; web_winhttp.cpp does the same with Windows' own library.
#if !defined(_WIN32) && GOC_MULTIPLAYER

#include <fcntl.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#include "net/web.h"

namespace goc::net {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kPatience = std::chrono::seconds(8);
constexpr std::size_t kMaxHead = 64 * 1024;

// Writing to a line the other side has closed must not end the program. macOS sends that signal to the whole
// program, not to the thread, so there the line itself is told as well (Line::dial).
void no_sigpipe_here() {
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &s, nullptr);
}

// One connection, encrypted or (to this computer only) plain. No call waits past its deadline.
class Line {
public:
    static constexpr int kClosed = 0, kBroken = -1, kNothingYet = -2;

    Line() = default;
    Line(const Line&) = delete;
    Line& operator=(const Line&) = delete;
    ~Line() {
        if (ssl_) SSL_free(ssl_);
        if (ctx_) SSL_CTX_free(ctx_);
        if (fd_ >= 0) ::close(fd_);
    }

    bool open(const WebServer& s) { return dial(s) && (!s.secure || encrypt(s.host)); }

    // Bytes read, or one of the three above.
    int read_now(char* to, std::size_t n) {
        const int most = static_cast<int>(std::min<std::size_t>(n, 1 << 20));
        if (ssl_) {
            ERR_clear_error();   // SSL_get_error looks at what is left there
            const int got = SSL_read(ssl_, to, most);
            return got > 0 ? got : told(got);
        }
        const ssize_t got = ::recv(fd_, to, static_cast<std::size_t>(most), 0);
        if (got >= 0) return static_cast<int>(got);
        waits_for_ = POLLIN;
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? kNothingYet : kBroken;
    }
    int read(char* to, std::size_t n, Clock::time_point until) {
        for (;;) {
            const int got = read_now(to, n);
            if (got != kNothingYet) return got;
            if (!wait(until)) return kBroken;
        }
    }
    bool write(std::string_view all) {
        const auto until = Clock::now() + kPatience;
        while (!all.empty()) {
            int sent = 0;
            if (ssl_) {
                ERR_clear_error();
                sent = SSL_write(ssl_, all.data(), static_cast<int>(std::min<std::size_t>(all.size(), 1 << 20)));
                if (sent <= 0) sent = told(sent);
            } else {
                const ssize_t n = ::send(fd_, all.data(), all.size(), 0);
                waits_for_ = POLLOUT;
                sent = n > 0 ? static_cast<int>(n)
                       : errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? kNothingYet : kBroken;
            }
            if (sent > 0) all.remove_prefix(static_cast<std::size_t>(sent));
            else if (sent != kNothingYet || !wait(until)) return false;
        }
        return true;
    }
    // Until the line can go on where it stopped, or `other` can be read. False when the time is up.
    bool wait(std::optional<Clock::time_point> until, int other = -1) {
        std::array<pollfd, 2> f{{{fd_, waits_for_, 0}, {other, POLLIN, 0}}};
        for (;;) {
            int ms = -1;
            if (until) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(*until - Clock::now()).count();
                if (left <= 0) return false;
                ms = static_cast<int>(left) + 1;
            }
            const int n = ::poll(f.data(), other >= 0 ? 2 : 1, ms);
            if (n > 0) return true;
            if (n < 0 && errno != EINTR) return false;
        }
    }

private:
    bool dial(const WebServer& s) {
        addrinfo want{}, *found = nullptr;
        want.ai_socktype = SOCK_STREAM;
        if (::getaddrinfo(s.host.c_str(), std::to_string(s.port).c_str(), &want, &found) != 0) return false;
        const auto until = Clock::now() + kPatience;
        bool open = false;
        for (const addrinfo* a = found; a && !open; a = a->ai_next) {
            fd_ = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (fd_ < 0) continue;
#ifdef SO_NOSIGPIPE
            const int quiet = 1;
            ::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &quiet, sizeof quiet);
#endif
            ::fcntl(fd_, F_SETFD, FD_CLOEXEC);
            ::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
            open = ::connect(fd_, a->ai_addr, a->ai_addrlen) == 0;
            if (!open && errno == EINPROGRESS) {
                // An address that does not answer leaves time for the next one.
                waits_for_ = POLLOUT;
                int error = 0;
                socklen_t size = sizeof error;
                open = wait(a->ai_next ? std::min(until, Clock::now() + std::chrono::seconds(3)) : until) &&
                       ::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
            }
            if (!open) ::close(std::exchange(fd_, -1));
        }
        ::freeaddrinfo(found);
        return open;
    }
    // The system's own list of trusted authorities, and the certificate must be the host's.
    bool encrypt(const std::string& host) {
        ctx_ = SSL_CTX_new(TLS_client_method());
        if (!ctx_ || SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION) != 1 ||
            SSL_CTX_set_default_verify_paths(ctx_) != 1)
            return false;
        SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_mode(ctx_, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
        ssl_ = SSL_new(ctx_);
        if (!ssl_) return false;
        SSL_set_hostflags(ssl_, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        if (SSL_set1_host(ssl_, host.c_str()) != 1 || SSL_set_tlsext_host_name(ssl_, host.c_str()) != 1 ||
            SSL_set_fd(ssl_, fd_) != 1)
            return false;
        const auto until = Clock::now() + kPatience;
        for (;;) {
            ERR_clear_error();
            const int r = SSL_connect(ssl_);
            if (r == 1) return SSL_get_verify_result(ssl_) == X509_V_OK;
            if (told(r) != kNothingYet || !wait(until)) return false;
        }
    }
    int told(int result) {
        switch (SSL_get_error(ssl_, result)) {
            case SSL_ERROR_WANT_READ: waits_for_ = POLLIN; return kNothingYet;
            case SSL_ERROR_WANT_WRITE: waits_for_ = POLLOUT; return kNothingYet;
            case SSL_ERROR_ZERO_RETURN: return kClosed;
            default: return kBroken;
        }
    }

    int fd_ = -1;
    short waits_for_ = POLLIN;
    SSL_CTX* ctx_ = nullptr;
    SSL* ssl_ = nullptr;
};

char low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool same_word(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return low(x) == low(y); });
}

// One HTTP exchange: the request, then the answer's status line and headers. What came after them is `rest`.
struct Exchange {
    Line line;
    long status = 0;
    std::string head, rest;

    bool open(const WebServer& s, const std::string& agent, const WebRequest& r, std::string_view socket_key = {}) {
        if (!line.open(s)) return false;
        std::string out = (r.body.empty() ? "GET " : "POST ") + r.path + " HTTP/1.1\r\nHost: " + s.host;
        if (s.port != (s.secure ? 443 : 80)) out += ":" + std::to_string(s.port);
        out += "\r\nUser-Agent: " + agent + "\r\n";
        if (std::none_of(r.headers.begin(), r.headers.end(), [](const auto& h) { return same_word(h.first, "Accept"); }))
            out += "Accept: */*\r\n";
        if (socket_key.empty()) out += "Connection: close\r\n";
        else out += "Connection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                    std::string(socket_key) + "\r\n";
        for (const auto& [name, value] : r.headers) out += name + ": " + value + "\r\n";
        if (!r.body.empty()) out += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
        out += "\r\n" + r.body;
        if (!line.write(out)) return false;
        do {   // "100 Continue" and its like come before the real answer
            if (!read_head()) return false;
        } while (status >= 100 && status < 200 && status != 101);
        return true;
    }
    std::string_view header(std::string_view name) const {
        std::string_view all = head;
        for (std::size_t at = all.find("\r\n"); at != std::string_view::npos;) {
            const std::size_t begin = at + 2, end = std::min(all.find("\r\n", begin), all.size());
            const std::string_view one = all.substr(begin, end - begin);
            const std::size_t colon = one.find(':');
            if (colon != std::string_view::npos && same_word(one.substr(0, colon), name)) {
                std::string_view v = one.substr(colon + 1);
                while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
                return v;
            }
            at = end < all.size() ? end : std::string_view::npos;
        }
        return {};
    }
    // The whole body, no more than kMaxReply.
    bool read_body(std::string& body) {
        const auto until = Clock::now() + kPatience;
        if (status == 204 || status == 304) return true;
        if (same_word(header("Transfer-Encoding"), "chunked")) return read_chunks(body, until);
        if (const std::string_view n = header("Content-Length"); !n.empty()) {
            std::size_t size = 0;
            const auto r = std::from_chars(n.data(), n.data() + n.size(), size);
            if (r.ec != std::errc{} || r.ptr != n.data() + n.size() || size > Web::kMaxReply || !fill(size, until))
                return false;
            body = rest.substr(0, size);
            return true;
        }
        for (;;) {   // to the end of the connection
            if (rest.size() > Web::kMaxReply) return false;
            const int got = more(until);
            if (got == Line::kClosed) break;
            if (got < 0) return false;
        }
        body = std::move(rest);
        return true;
    }

private:
    int more(Clock::time_point until) {
        std::array<char, 16 * 1024> part;
        const int got = line.read(part.data(), part.size(), until);
        if (got > 0) rest.append(part.data(), static_cast<std::size_t>(got));
        return got;
    }
    bool fill(std::size_t size, Clock::time_point until) {
        while (rest.size() < size)
            if (more(until) <= 0) return false;
        return true;
    }
    bool read_head() {
        const auto until = Clock::now() + kPatience;
        std::size_t end;
        while ((end = rest.find("\r\n\r\n")) == std::string::npos)
            if (rest.size() > kMaxHead || more(until) <= 0) return false;
        head = rest.substr(0, end);
        rest.erase(0, end + 4);
        // "HTTP/1.1 200 OK"
        status = 0;
        if (!head.starts_with("HTTP/1.") || head.size() < 12) return false;
        const auto r = std::from_chars(head.data() + 9, head.data() + 12, status);
        return r.ec == std::errc{} && r.ptr == head.data() + 12;
    }
    bool read_chunks(std::string& body, Clock::time_point until) {
        for (;;) {
            std::size_t end;
            while ((end = rest.find("\r\n")) == std::string::npos)
                if (rest.size() > kMaxHead || more(until) <= 0) return false;
            std::size_t size = 0;
            const auto r = std::from_chars(rest.data(), rest.data() + end, size, 16);
            if (r.ec != std::errc{} || r.ptr == rest.data() || size > Web::kMaxReply - body.size()) return false;
            rest.erase(0, end + 2);
            if (size == 0) return true;   // trailers do not matter, the connection ends here
            if (!fill(size + 2, until) || rest[size] != '\r' || rest[size + 1] != '\n') return false;
            body.append(rest, 0, size);
            rest.erase(0, size + 2);
        }
    }
};

std::string base64(const unsigned char* data, std::size_t n) {
    std::string out(4 * ((n + 2) / 3) + 1, '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), data, static_cast<int>(n));
    out.resize(static_cast<std::size_t>(std::max(size, 0)));
    return out;
}

// What the server must answer to a socket's key (RFC 6455, 4.2.2).
std::string answer_to(const std::string& key) {
    const std::string text = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::array<unsigned char, EVP_MAX_MD_SIZE> hash{};
    unsigned int size = 0;
    if (EVP_Digest(text.data(), text.size(), hash.data(), &size, EVP_sha1(), nullptr) != 1) return {};
    return base64(hash.data(), size);
}

// Where the threads leave their events. It outlives the Web: a thread that is still waiting for the network when
// the player leaves finishes on its own, into nothing.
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

// One WebSocket. Its thread opens it, reads and writes; the pipe wakes it when there is something to send.
struct Socket {
    enum Op : unsigned { kMore = 0, kText = 1, kBinary = 2, kClose = 8, kPing = 9, kPong = 10 };

    std::mutex m;
    std::deque<std::string> out;
    bool open = false, stop = false;
    std::array<int, 2> pipe{-1, -1};

    Socket() {
        if (::pipe(pipe.data()) != 0) pipe = {-1, -1};
        for (const int fd : pipe) {
            if (fd < 0) continue;
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        }
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() {
        for (const int fd : pipe)
            if (fd >= 0) ::close(fd);
    }
    void wake() {
        if (pipe[1] >= 0) (void)!::write(pipe[1], "", 1);   // a full pipe wakes as well
    }
    void end() {
        {
            const std::lock_guard lock(m);
            stop = true;
        }
        wake();
    }

    void run(const WebServer& s, const std::string& agent, const std::string& path, int id, Inbox& in) {
        std::array<unsigned char, 16> random{};
        if (pipe[0] < 0 || RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) return;
        const std::string key = base64(random.data(), random.size());
        Exchange x;
        if (!x.open(s, agent, {path, {}, {}}, key) || x.status != 101 || !same_word(x.header("Upgrade"), "websocket") ||
            x.header("Sec-WebSocket-Accept") != answer_to(key))
            return;
        {
            const std::lock_guard lock(m);
            if (stop) return;
            open = true;
        }
        in.put({WebEvent::Kind::socket_open, id, 0, {}});
        talk(x, id, in);
        const std::lock_guard lock(m);
        open = false;
    }

private:
    static bool send(Line& line, Op op, std::string_view text) {
        std::array<unsigned char, 4> mask{};
        if (RAND_bytes(mask.data(), static_cast<int>(mask.size())) != 1) return false;
        std::string f;
        f.reserve(text.size() + 14);
        f += static_cast<char>(0x80u | op);
        const std::size_t n = text.size();
        const int wide = n < 126 ? 0 : n < 65536 ? 2 : 8;
        f += static_cast<char>(0x80u | (wide == 0 ? n : wide == 2 ? 126u : 127u));
        for (int i = wide - 1; i >= 0; --i) f += static_cast<char>((static_cast<std::uint64_t>(n) >> (8 * i)) & 0xFF);
        for (const unsigned char c : mask) f += static_cast<char>(c);
        for (std::size_t i = 0; i < n; ++i) f += static_cast<char>(static_cast<unsigned char>(text[i]) ^ mask[i % 4]);
        return line.write(f);
    }
    void talk(Exchange& x, int id, Inbox& in) {
        std::string text;            // the message so far
        bool in_message = false, binary = false;
        std::array<char, 16 * 1024> part;
        for (;;) {
            std::deque<std::string> mine;
            bool leave = false;
            {
                const std::lock_guard lock(m);
                leave = stop;
                mine.swap(out);
            }
            if (leave) {
                (void)send(x.line, kClose, "\x03\xE8");   // 1000: done
                return;
            }
            for (const std::string& t : mine)
                if (!send(x.line, kText, t)) return;
            // Every whole frame that is here.
            for (;;) {
                const auto at = [&x](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(x.rest[i])); };
                if (x.rest.size() < 2) break;
                const unsigned op = at(0) & 15u;
                const bool last = (at(0) & 0x80u) != 0;
                std::uint64_t size = at(1) & 127u;
                std::size_t from = 2;
                const std::size_t wide = size == 126 ? 2 : size == 127 ? 8 : 0;
                // No extension was agreed on, and a server does not mask.
                if ((at(0) & 0x70u) != 0 || (at(1) & 0x80u) != 0) return;
                if (x.rest.size() < from + wide) break;
                if (wide) {
                    size = 0;
                    for (std::size_t i = 0; i < wide; ++i) size = size << 8 | at(from + i);
                    from += wide;
                }
                if (op >= 8 ? size > 125 || !last : size > Web::kMaxText || text.size() + size > Web::kMaxText) return;
                if (x.rest.size() < from + size) break;
                const std::string body = x.rest.substr(from, static_cast<std::size_t>(size));
                x.rest.erase(0, from + static_cast<std::size_t>(size));
                if (op == kClose) {
                    (void)send(x.line, kClose, std::string_view(body).substr(0, 2));
                    return;
                }
                if (op == kPing && !send(x.line, kPong, body)) return;
                if (op == kPing || op == kPong) continue;
                if (op > kBinary || (op == kMore) != in_message) return;
                if (op != kMore) binary = op == kBinary;
                in_message = !last;
                text += body;
                if (last && !binary) in.put({WebEvent::Kind::socket_text, id, 0, std::exchange(text, {})});
                if (last) text.clear();   // the lobby sends no binary ones
            }
            const int got = x.line.read_now(part.data(), part.size());
            if (got > 0) {
                x.rest.append(part.data(), static_cast<std::size_t>(got));
                continue;
            }
            // A quiet line is normal; the list's own heartbeat finds a dead one.
            if (got != Line::kNothingYet || !x.line.wait(std::nullopt, pipe[0])) return;
            std::array<char, 64> drain;
            while (::read(pipe[0], drain.data(), drain.size()) > 0) {}
        }
    }
};

class OpensslWeb final : public Web {
public:
    OpensslWeb(WebServer s, std::string agent) : server_(std::move(s)), agent_(std::move(agent)) {}
    ~OpensslWeb() override { OpensslWeb::close_socket(); }

    void request(int id, WebRequest r) override {
        std::thread([in = inbox_, s = server_, a = agent_, id, r = std::move(r)] {
            no_sigpipe_here();
            WebEvent e{WebEvent::Kind::reply, id, 0, {}};
            Exchange x;
            if (x.open(s, a, r)) {
                e.status = x.status;
                if (!x.read_body(e.text)) e = {WebEvent::Kind::reply, id, 0, {}};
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
            no_sigpipe_here();
            sock->run(s, a, path, id, *in);
            in->put({WebEvent::Kind::socket_closed, id, 0, {}});
        }).detach();
    }
    void send_text(std::string text) override {
        if (!socket_) return;
        {
            const std::lock_guard lock(socket_->m);
            if (socket_->stop || !socket_->open) return;
            socket_->out.push_back(std::move(text));
        }
        socket_->wake();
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

bool keep_openssl() {
    static const bool ready = OPENSSL_init_ssl(OPENSSL_INIT_NO_ATEXIT, nullptr) == 1;
    return ready;
}

std::unique_ptr<Web> make_web(const WebServer& server, const std::string& user_agent) {
    if (!keep_openssl()) return nullptr;
    return std::make_unique<OpensslWeb>(server, user_agent);
}

}  // namespace goc::net

#endif
