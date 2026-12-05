#include "platform/host_language.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace goc::platform {

bool host_is_german() {
#ifdef _WIN32
    return (GetSystemDefaultLangID() & 0x3FF) == LANG_GERMAN;   // 0x729EF0
#else
    return false;
#endif
}

}  // namespace goc::platform
