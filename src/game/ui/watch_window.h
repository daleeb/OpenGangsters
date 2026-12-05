// Person watch windows - the base-window geometry the watch windows share with the
// other themed windows. The recode's own hit model (watch_hit_code, 4S bands on every
// side, an exclusive outer edge) and resize clamp (watch_clamp_client) are retired: the hit is
// retail's 0x735820 (ui/chrome.h wnd_hit) and the move / resize are 0x736110 / 0x736230
// (WatchWindows::move_step / resize_step).
//
// Geometry (S2, the recode's draw_chrome_window): outer = client
// (cw x ch design px x chrome scale S) + 4S borders and the 21S title bar =>
// (cw*S + 8S) x (ch*S + 25S).
#pragma once

namespace goc::game::ui {

inline constexpr int kWatchMinClient = 96;   // 0x736230 L206: w / h < 96 reverts the axis

inline int watch_outer_w(int cw, int S) { return cw * S + 8 * S; }
inline int watch_outer_h(int ch, int S) { return ch * S + 25 * S; }

}  // namespace goc::game::ui
