// The OpenGangsters project's public address and key. The key is the
// "publishable" one, made to be shipped: it opens what lobby/migrations grants to everybody and nothing
// else. A secret key must never be put here.
#pragma once

namespace goc::game::mp {

inline constexpr const char* kLobbyUrl = "https://wlnzuaheagurylybpjvc.supabase.co";
// Empty: this build has no internet lobby, and the menu's Internet Games button stays off.
inline constexpr const char* kLobbyKey = "sb_publishable_QEQGVqGfm8wO3xP6EV8W7A_pYzSZM1k";
// These tell a PC which address its router gives it on the internet. They are asked only when two
// players connect through the lobby, and learn nothing but that address.
inline constexpr const char* kStunServers = "stun.cloudflare.com:3478,stun.l.google.com:19302";

}  // namespace goc::game::mp
