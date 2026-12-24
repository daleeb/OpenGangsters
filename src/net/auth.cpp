#include "net/auth.h"

#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#elif GOC_MULTIPLAYER
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

namespace goc::net {

#if defined(_WIN32)

namespace {
struct Algorithm {
    BCRYPT_ALG_HANDLE h = nullptr;
    Algorithm(const wchar_t* id, ULONG flags) {
        if (BCryptOpenAlgorithmProvider(&h, id, nullptr, flags) < 0) h = nullptr;
    }
    ~Algorithm() {
        if (h) BCryptCloseAlgorithmProvider(h, 0);
    }
    Algorithm(const Algorithm&) = delete;
    Algorithm& operator=(const Algorithm&) = delete;
};
PUCHAR bytes(std::span<const std::uint8_t> s) { return const_cast<PUCHAR>(s.data()); }
bool digest(ULONG flags, std::span<const std::uint8_t> key, std::span<const std::uint8_t> data, Key32& out) {
    const Algorithm a(BCRYPT_SHA256_ALGORITHM, flags);
    return a.h && BCryptHash(a.h, bytes(key), static_cast<ULONG>(key.size()), bytes(data),
                             static_cast<ULONG>(data.size()), out.data(), static_cast<ULONG>(out.size())) >= 0;
}
}  // namespace

bool random_bytes(std::span<std::uint8_t> out) {
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
}
bool sha256(std::span<const std::uint8_t> data, Key32& out) { return digest(0, {}, data, out); }
bool hmac_sha256(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data, Key32& out) {
    return digest(BCRYPT_ALG_HANDLE_HMAC_FLAG, key, data, out);
}
bool pbkdf2_sha256(const std::string& password, std::span<const std::uint8_t> salt, std::uint32_t rounds, Key32& out) {
    const Algorithm a(BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    return a.h && BCryptDeriveKeyPBKDF2(a.h, reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
                                        static_cast<ULONG>(password.size()), bytes(salt),
                                        static_cast<ULONG>(salt.size()), rounds, out.data(),
                                        static_cast<ULONG>(out.size()), 0) >= 0;
}

#elif GOC_MULTIPLAYER

bool random_bytes(std::span<std::uint8_t> out) { return RAND_bytes(out.data(), static_cast<int>(out.size())) == 1; }
bool sha256(std::span<const std::uint8_t> data, Key32& out) {
    unsigned n = 0;
    return EVP_Digest(data.data(), data.size(), out.data(), &n, EVP_sha256(), nullptr) == 1 && n == out.size();
}
bool hmac_sha256(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data, Key32& out) {
    unsigned n = 0;
    return HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &n) &&
           n == out.size();
}
bool pbkdf2_sha256(const std::string& password, std::span<const std::uint8_t> salt, std::uint32_t rounds, Key32& out) {
    return PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(),
                             static_cast<int>(salt.size()), static_cast<int>(rounds), EVP_sha256(),
                             static_cast<int>(out.size()), out.data()) == 1;
}

#else

bool random_bytes(std::span<std::uint8_t>) { return false; }
bool sha256(std::span<const std::uint8_t>, Key32&) { return false; }
bool hmac_sha256(std::span<const std::uint8_t>, std::span<const std::uint8_t>, Key32&) { return false; }
bool pbkdf2_sha256(const std::string&, std::span<const std::uint8_t>, std::uint32_t, Key32&) { return false; }

#endif

bool same_secret(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) {
    if (a.size() != b.size()) return false;
    unsigned d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) d |= static_cast<unsigned>(a[i] ^ b[i]);
    return d == 0;
}

void forget(std::span<std::uint8_t> s) {
    volatile std::uint8_t* p = s.data();
    for (std::size_t i = 0; i < s.size(); ++i) p[i] = 0;
}
void forget(std::string& s) {
    forget(std::span(reinterpret_cast<std::uint8_t*>(s.data()), s.size()));
    s.clear();
}

bool password_proof(const Key32& derived, const Key32& nonce, std::uint64_t room, Key32& out) {
    static constexpr char kFor[] = "OpenGangsters room password 1";
    std::vector<std::uint8_t> m(kFor, kFor + sizeof kFor);
    m.insert(m.end(), nonce.begin(), nonce.end());
    for (int i = 0; i < 8; ++i) m.push_back(static_cast<std::uint8_t>(room >> (8 * i)));
    return hmac_sha256(derived, m, out);
}

}  // namespace goc::net
