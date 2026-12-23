#include "platform/update_check.h"

#include <algorithm>
#include <cstring>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <dlfcn.h>
#endif

#if GOC_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace goc::platform {

namespace {

// Only https:// pages go to the browser (the caller builds the URL from a
// checked release link; this is the last guard).
bool is_https_url(const std::string& url) {
    return url.rfind("https://", 0) == 0 && url.size() > 8 &&
           url.find_first_of(" \t\r\n\"'<>\\") == std::string::npos;
}

#if defined(_WIN32)

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                      static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                            w.data(), n);
    return w;
}

// Closes a WinHTTP handle on scope exit.
struct InetHandle {
    HINTERNET h = nullptr;
    explicit InetHandle(HINTERNET v) : h(v) {}
    InetHandle(const InetHandle&) = delete;
    InetHandle& operator=(const InetHandle&) = delete;
    ~InetHandle() {
        if (h) WinHttpCloseHandle(h);
    }
};

#else

// The few libcurl entry points the request needs, resolved from the system
// library at run time. The option / info numbers are libcurl's public ABI
// (curl.h: CURLOPTTYPE_LONG 0, _OBJECTPOINT 10000, _FUNCTIONPOINT 20000;
// CURLINFO_LONG 0x200000), stable since libcurl 7.x; no curl header is needed
// to build.
using CurlHandle = void;
using CurlSlist = void;
using CurlCode = int;
constexpr int kOptWriteData = 10001;        // CURLOPT_WRITEDATA
constexpr int kOptUrl = 10002;              // CURLOPT_URL
constexpr int kOptUserAgent = 10018;        // CURLOPT_USERAGENT
constexpr int kOptHttpHeader = 10023;       // CURLOPT_HTTPHEADER
constexpr int kOptWriteFunction = 20011;    // CURLOPT_WRITEFUNCTION
constexpr int kOptFollowLocation = 52;      // CURLOPT_FOLLOWLOCATION
constexpr int kOptNoSignal = 99;            // CURLOPT_NOSIGNAL
constexpr int kOptTimeoutMs = 155;          // CURLOPT_TIMEOUT_MS
constexpr int kOptConnectTimeoutMs = 156;   // CURLOPT_CONNECTTIMEOUT_MS
constexpr int kOptProtocols = 181;          // CURLOPT_PROTOCOLS
constexpr long kProtoHttps = 1L << 1;       // CURLPROTO_HTTPS
constexpr int kInfoResponseCode = 0x200000 + 2;   // CURLINFO_RESPONSE_CODE

struct Curl {
    CurlHandle* (*easy_init)() = nullptr;
    CurlCode (*easy_setopt)(CurlHandle*, int, ...) = nullptr;
    CurlCode (*easy_perform)(CurlHandle*) = nullptr;
    CurlCode (*easy_getinfo)(CurlHandle*, int, ...) = nullptr;
    void (*easy_cleanup)(CurlHandle*) = nullptr;
    CurlSlist* (*slist_append)(CurlSlist*, const char*) = nullptr;
    void (*slist_free_all)(CurlSlist*) = nullptr;
    void* lib = nullptr;

    bool load() {
#if defined(__APPLE__)
        lib = dlopen("/usr/lib/libcurl.4.dylib", RTLD_NOW | RTLD_LOCAL);   // part of macOS
#else
        lib = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
#endif
        if (!lib) return false;
        bool all = true;
        const auto sym = [&](auto& fn, const char* name) {
            void* p = dlsym(lib, name);
            if (!p) all = false;
            // POSIX: a dlsym object pointer holds the function's address.
            static_assert(sizeof(fn) == sizeof(p));
            std::memcpy(&fn, &p, sizeof(p));
        };
        sym(easy_init, "curl_easy_init");
        sym(easy_setopt, "curl_easy_setopt");
        sym(easy_perform, "curl_easy_perform");
        sym(easy_getinfo, "curl_easy_getinfo");
        sym(easy_cleanup, "curl_easy_cleanup");
        sym(slist_append, "curl_slist_append");
        sym(slist_free_all, "curl_slist_free_all");
        return all;
    }
    ~Curl() {
        if (lib) dlclose(lib);
    }
};

struct Sink {
    std::string* body;
    std::size_t cap;
};

std::size_t curl_write(char* data, std::size_t size, std::size_t n, void* user) {
    Sink* s = static_cast<Sink*>(user);
    const std::size_t len = size * n;
    if (s->body->size() + len > s->cap) return 0;   // too big: abort
    s->body->append(data, len);
    return len;
}

#endif

}  // namespace

HttpsReply https_get(const std::string& host, const std::string& path,
                     const std::string& user_agent, const std::string& accept,
                     int timeout_ms, std::size_t max_body) {
    HttpsReply r;
    if (host.empty() || path.empty() || path[0] != '/') return r;
    const int t = std::max(timeout_ms, 1000);
#if defined(_WIN32)
    // The system proxy settings apply (WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
    // Windows 8.1+), like any other program's web request.
    InetHandle session(WinHttpOpen(widen(user_agent).c_str(),
                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) return r;
    // The phases share the budget: name lookup, connect + TLS, send, receive.
    WinHttpSetTimeouts(session.h, t / 4, t / 4, t / 4, t / 4);
    InetHandle connect(WinHttpConnect(session.h, widen(host).c_str(),
                                      INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) return r;
    const std::wstring waccept = widen(accept);
    LPCWSTR accept_types[] = {waccept.c_str(), nullptr};
    InetHandle req(WinHttpOpenRequest(connect.h, L"GET", widen(path).c_str(),
                                      nullptr, WINHTTP_NO_REFERER,
                                      accept.empty() ? WINHTTP_DEFAULT_ACCEPT_TYPES
                                                     : accept_types,
                                      WINHTTP_FLAG_SECURE));
    if (!req.h) return r;
    // Nothing beyond the two headers: no cookies, no automatic logon, no
    // redirects.
    DWORD opt = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &opt, sizeof(opt));
    DWORD logon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    WinHttpSetOption(req.h, WINHTTP_OPTION_AUTOLOGON_POLICY, &logon, sizeof(logon));
    if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        return r;
    if (!WinHttpReceiveResponse(req.h, nullptr)) return r;
    DWORD status = 0, slen = sizeof(status);
    if (!WinHttpQueryHeaders(req.h,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen,
                             WINHTTP_NO_HEADER_INDEX))
        return r;
    r.status = static_cast<long>(status);
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.h, &avail)) return r;
        if (avail == 0) break;
        if (r.body.size() + avail > max_body) return r;   // too big: give up
        const std::size_t at = r.body.size();
        r.body.resize(at + avail);
        DWORD got = 0;
        if (!WinHttpReadData(req.h, r.body.data() + at, avail, &got)) return r;
        r.body.resize(at + got);
    }
    r.ok = true;
    return r;
#else
    Curl curl;
    if (!curl.load()) return r;   // no libcurl on this machine: silence
    CurlHandle* h = curl.easy_init();
    if (!h) return r;
    const std::string url = "https://" + host + path;
    const std::string accept_line = "Accept: " + accept;
    CurlSlist* headers = accept.empty() ? nullptr
                                        : curl.slist_append(nullptr, accept_line.c_str());
    Sink sink{&r.body, max_body};
    curl.easy_setopt(h, kOptUrl, url.c_str());
    curl.easy_setopt(h, kOptProtocols, kProtoHttps);
    curl.easy_setopt(h, kOptUserAgent, user_agent.c_str());
    if (headers) curl.easy_setopt(h, kOptHttpHeader, headers);
    curl.easy_setopt(h, kOptFollowLocation, 0L);
    curl.easy_setopt(h, kOptNoSignal, 1L);
    curl.easy_setopt(h, kOptConnectTimeoutMs, static_cast<long>(t / 2));
    curl.easy_setopt(h, kOptTimeoutMs, static_cast<long>(t));
    curl.easy_setopt(h, kOptWriteFunction, &curl_write);
    curl.easy_setopt(h, kOptWriteData, &sink);
    if (curl.easy_perform(h) == 0) {
        long status = 0;
        curl.easy_getinfo(h, kInfoResponseCode, &status);
        r.status = status;
        r.ok = true;
    }
    curl.easy_cleanup(h);
    if (headers) curl.slist_free_all(headers);
    return r;
#endif
}

bool open_url(const std::string& url) {
    if (!is_https_url(url)) return false;
#if GOC_HAVE_SDL3
    return SDL_OpenURL(url.c_str());
#else
    return false;
#endif
}

}  // namespace goc::platform
