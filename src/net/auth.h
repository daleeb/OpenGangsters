// What a password check and a seat key stand on. The algorithms are the operating system's own
// (Windows CNG; OpenSSL elsewhere, which the network library already links): nothing is written here.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace goc::net {

using Key32 = std::array<std::uint8_t, 32>;
using Key16 = std::array<std::uint8_t, 16>;

// All return false when the system offers no cryptography (a build without multiplayer).
bool random_bytes(std::span<std::uint8_t> out);
bool sha256(std::span<const std::uint8_t> data, Key32& out);
bool hmac_sha256(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data, Key32& out);
bool pbkdf2_sha256(const std::string& password, std::span<const std::uint8_t> salt, std::uint32_t rounds, Key32& out);

// Takes the same time wherever the first difference is.
bool same_secret(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b);
// Overwrites a secret before its memory is given back.
void forget(std::string& s);
void forget(std::span<std::uint8_t> s);

// The room password. The host sends `salt` (one per room) and `nonce` (one per attempt); the guest
// answers with proof(derive(password, salt), nonce, ...). The password itself never leaves either PC.
inline constexpr std::uint32_t kPasswordRounds = 200000;
bool password_proof(const Key32& derived, const Key32& nonce, std::uint64_t room, Key32& out);

}  // namespace goc::net
