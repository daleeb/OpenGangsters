// The OS double-click time retail reads once at startup (WM_CREATE ->
// 0x72CAC0 -> input object ctor 0x764A70: this[663] = GetDoubleClickTime()).
#pragma once

namespace goc::platform {

// GetDoubleClickTime() on Windows (200-900 ms, user-set; default 500), 500 elsewhere.
unsigned system_double_click_ms();

}  // namespace goc::platform
