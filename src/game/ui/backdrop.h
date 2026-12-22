// The Loading / Prison backdrop (0x62F890 chooser, 0x62C4D0 bind,
// 0x62C960 blit). Retail shows it at the three session-edge sites: the book
// opening (0x738AA0), the session end (0x72C570) and the
// Begin exit (0x5E4500). Pure helpers; the app owns the "up" state.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "assets/bmp/bmp.h"
#include "core/sim/world.h"
#include "game/ui/book_layout.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

// word_7C0028 (screen width) mapped onto the recode's window: 1024 when the
// window holds the 1024x768 composition, 800 on the hi rung, else 640.
inline int backdrop_rung(int fbw, int fbh) {
    if (fbw >= 1024 && fbh >= 768) return 1024;
    return hi_rung_active(fbw, fbh) ? 800 : 640;
}

// 0x62F890 (exe strings): Graphics\Prison / Loading + 640 / 800 / 1024.
inline std::string backdrop_name(int rung, bool held) {
    return std::string(held ? "Prison" : "Loading") +
           (rung == 1024 ? "1024" : rung == 800 ? "800" : "640") + ".bmp";
}

// 0x62F890 @0x62F8A9: the local command (city+0x210) has +0x84 & 0x80
// (arrested). The local command is the human gang's designated command.
inline bool backdrop_command_held(const core::World& world) {
    const auto& gangs = world.gangs();
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        if (!gangs[g].human) continue;
        const std::uint32_t i1 = world.designated_boss_index1(g);
        return i1 != 0 && world.entities().all()[i1 - 1].arrested;
    }
    return false;
}

// Art slot index: [0..2] Loading 640 / 800 / 1024, [3..5] Prison.
inline std::size_t backdrop_slot(int rung, bool held) {
    return (held ? 3u : 0u) + (rung == 1024 ? 2u : rung == 800 ? 1u : 0u);
}

// 0x62C960: the art full screen (the recode: the largest integer scale that
// fits, centred, black outside). No art = black (fill).
inline void draw_backdrop(present::Framebuffer& fb,
                          const std::optional<assets::Bmp8>* art) {
    fb.clear(assets::Rgba{0, 0, 0, 255});
    if (art == nullptr || !*art || (*art)->image.w <= 0) return;
    const assets::Tile& t = (*art)->image;
    int s = std::min(fb.w / t.w, fb.h / t.h);
    if (s < 1) s = 1;
    const int ox = (fb.w - t.w * s) / 2, oy = (fb.h - t.h * s) / 2;
    for (int y = 0; y < fb.h; ++y) {
        const int by = (y - oy) / s;
        if (y < oy || by >= t.h) continue;
        for (int x = 0; x < fb.w; ++x) {
            const int bx = (x - ox) / s;
            if (x < ox || bx >= t.w) continue;
            fb.px[static_cast<std::size_t>(y) * fb.w + x] =
                t.pixels[static_cast<std::size_t>(by) * t.w + bx];
        }
    }
}

}  // namespace goc::game::ui
