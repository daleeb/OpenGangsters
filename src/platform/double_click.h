// The OS double-click time retail reads once at startup (WM_CREATE ->
// 0x72CAC0 -> input object ctor 0x764A70: this[663] = GetDoubleClickTime()).
#pragma once

namespace goc::platform {

// GetDoubleClickTime() on Windows (200-900 ms, user-set; default 500), 500 elsewhere.
unsigned system_double_click_ms();

// The double-click rectangle (the OS listbox's WM_LBUTTONDBLCLK test): the second press
// must land within half of SM_CXDOUBLECLK / SM_CYDOUBLECLK of the first. 4 x 4 elsewhere.
void system_double_click_size(int* cx, int* cy);

}  // namespace goc::platform
