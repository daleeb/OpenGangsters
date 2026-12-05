#include "platform/shell_open.h"

#if GOC_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace goc::platform {

namespace {

// The last guard: a local file URL only, nothing a shell could split.
bool is_file_url(const std::string& url) {
    if (url.rfind("file://", 0) != 0 || url.size() <= 8) return false;
    for (const char c : url) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F || c == '"' || c == '\'' || c == '<' ||
            c == '>' || c == '\\' || c == ' ')
            return false;
    }
    return true;
}

}  // namespace

bool open_file_url(const std::string& url, std::string& error) {
    error.clear();
    if (!is_file_url(url)) {
        error = "not a plain file:// URL";
        return false;
    }
#if GOC_HAVE_SDL3
    if (SDL_OpenURL(url.c_str())) return true;
    const char* e = SDL_GetError();
    error = (e && *e) ? e : "SDL_OpenURL failed (no error text)";
    return false;
#else
    error = "this build has no SDL (headless): nothing can be opened";
    return false;
#endif
}

}  // namespace goc::platform
