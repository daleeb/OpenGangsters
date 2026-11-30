// UC1 (OpenGangsters, user-requested 2026-11-30; no retail counterpart): the
// platform half of the opt-in update check - one HTTPS GET through a library
// the operating system already ships, and handing a web page to the browser.
//
//  - Windows: WinHTTP (winhttp.dll ships with Windows; no new DLL, no raw
//    sockets).
//  - Linux: libcurl, loaded at run time with dlopen("libcurl.so.4"). There is
//    no link-time dependency, so the tarball still starts on a machine without
//    it; there the request simply fails (ok = false) and the check is silent.
//
// The request carries exactly two headers of our own: User-Agent and Accept.
// No cookies, no credentials, no other fields; redirects are not followed and
// only https is allowed. The body is read up to `max_body` bytes.
//
// https_get BLOCKS for up to about timeout_ms: call it off the main thread
// (game/update_check.h runs it on a background thread).
#pragma once

#include <cstddef>
#include <string>

namespace goc::platform {

struct HttpsReply {
    bool ok = false;      // a complete HTTP response arrived
    long status = 0;      // its status code (200 on success)
    std::string body;     // the response body (cut at max_body)
};

// GET https://<host><path>. `host` like "api.github.com", `path` starting
// with '/'. `timeout_ms` bounds the whole exchange (about; per phase on
// WinHTTP, whose phases are each given a share).
HttpsReply https_get(const std::string& host, const std::string& path,
                     const std::string& user_agent, const std::string& accept,
                     int timeout_ms, std::size_t max_body);

// Open an https:// page in the user's browser (SDL_OpenURL). false when it
// could not be handed over, or in the headless build (no SDL: nothing opens).
bool open_url(const std::string& url);

}  // namespace goc::platform
