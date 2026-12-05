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

}  // namespace goc::platform
