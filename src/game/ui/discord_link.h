// The main menu's link to the OpenGangsters Discord server: Discord's mark and a line of text over the "by
// KeenAsGreen" line (not in the original; the user asked for it, 2026-12-29). The menu treats it as a button; a
// click opens the invite in the web browser. The game itself never contacts Discord.
#pragma once

#include "game/ui/page_space.h"
#include "game/ui/widget.h"
#include "present/views/iso_view.h"

namespace goc::game {
class SprFont;
}

namespace goc::game::ui {

inline constexpr const char* kDiscordUrl = "https://discord.gg/YncaKDpaSv";
inline constexpr const char* kDiscordLabel = "Join us on Discord";
// What the menu says when no browser opened: the address, to be typed.
inline constexpr const char* kDiscordNoBrowser = "No web browser opened. The address is\nhttps://discord.gg/YncaKDpaSv";

// The link's place in window px: centred between Quit and the last line.
WidgetRect discord_link_rect(const PageSpace& ps, const SprFont* font);
void draw_discord_link(present::Framebuffer& fb, const PageSpace& ps, const SprFont* font, const WidgetRect& r,
                       bool hover, bool pressed);

}  // namespace goc::game::ui
