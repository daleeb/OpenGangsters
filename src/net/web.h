// The seam between the online game list and the web: short HTTPS requests and one WebSocket to
// one server. The real one is WinHTTP, which ships with Windows (web_winhttp.cpp), or the system's OpenSSL
// (web_openssl.cpp); tests put their own in its place. Nothing is contacted before the first request() or
// open_socket().
//
// No call waits for the network. Answers arrive through poll(), on the caller's thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace goc::net {

struct WebServer {
    std::string host;
    std::uint16_t port = 443;
    bool secure = true;
};
// "https://name", with ":port" if it is not 443. Plain "http://" only to this computer, for tests.
bool parse_web_server(std::string_view url, WebServer& out);

struct WebRequest {
    std::string path;                                           // "/rest/v1/..."
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;                                           // empty: GET, else POST
};

struct WebEvent {
    enum class Kind : std::uint8_t { reply, socket_open, socket_text, socket_closed };
    Kind kind{};
    int id = 0;             // the request's or the socket's
    long status = 0;        // reply: HTTP status, 0 = no answer
    std::string text;       // reply: the body; socket_text: one whole message
};

class Web {
public:
    static constexpr std::size_t kMaxReply = 1024 * 1024;
    static constexpr std::size_t kMaxText = 1024 * 1024;

    virtual ~Web() = default;
    virtual void request(int id, WebRequest r) = 0;
    // One socket at a time: opening another, or close_socket(), ends the one before without an event.
    virtual void open_socket(int id, std::string path) = 0;
    virtual void send_text(std::string text) = 0;
    virtual void close_socket() = 0;
    virtual void poll(std::vector<WebEvent>& out) = 0;
};

// First thing in the program (B138). A thread can still wait for the network when it ends: OpenSSL must not be
// taken down under it, and only its first user can see to that. Nothing where OpenSSL is not used.
bool keep_openssl();

// Null where this build has no web connection (not Windows, and built without multiplayer).
std::unique_ptr<Web> make_web(const WebServer& server, const std::string& user_agent);

}  // namespace goc::net
