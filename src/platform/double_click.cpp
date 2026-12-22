#include "platform/double_click.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace goc::platform {

unsigned system_double_click_ms() {
#ifdef _WIN32
    const unsigned ms = static_cast<unsigned>(GetDoubleClickTime());   // @0x764AF7
    return ms != 0 ? ms : 500u;
#else
    return 500u;
#endif
}

void system_double_click_size(int* cx, int* cy) {
    int w = 4, h = 4;
#ifdef _WIN32
    w = GetSystemMetrics(SM_CXDOUBLECLK);
    h = GetSystemMetrics(SM_CYDOUBLECLK);
    if (w <= 0) w = 4;
    if (h <= 0) h = 4;
#endif
    if (cx) *cx = w;
    if (cy) *cy = h;
}

}  // namespace goc::platform
