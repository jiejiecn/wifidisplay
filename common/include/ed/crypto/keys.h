// SPDX-License-Identifier: GPL-3.0-only
// Key types and primitives of docs/03-protocol.md section 2 (ADR-004): Ed25519 identity, X25519,
// HKDF / HMAC with SHA-512. Built on third_party/monocypher. No function throws except on out of
// memory.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>

namespace ed::crypto {

using ByteView = std::span<const std::uint8_t>;
using Key32 = std::array<std::uint8_t, 32>;
using Hash512 = std::array<std::uint8_t, 64>;
using Signature = std::array<std::uint8_t, 64>;
// 16 bytes AES-128 key followed by 4 bytes IV salt (section 4.1).
using MediaKey = std::array<std::uint8_t, 20>;

// Fills the span with random bytes; false if no randomness is available.
using RandomFn = std::function<bool(std::span<std::uint8_t>)>;

inline ByteView bytesOf(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

// Overwrites secrets in a way the compiler cannot remove.
void wipe(std::span<std::uint8_t> secret);

// Constant time in the contents; spans of different size are unequal.
bool constantTimeEqual(ByteView a, ByteView b);

Hash512 sha512(std::initializer_list<ByteView> parts);
Hash512 hmacSha512(ByteView key, ByteView message);
// RFC 5869 with SHA-512. hkdfExpand: false if out is empty or longer than 255 * 64 bytes.
Hash512 hkdfExtract(ByteView salt, ByteView ikm);
bool hkdfExpand(const Hash512& prk, ByteView info, std::span<std::uint8_t> out);

Key32 x25519PublicKey(const Key32& secret);
// nullopt when the result is all zero (low order peer point): the caller must abort.
std::optional<Key32> x25519(const Key32& secret, const Key32& peer);

// Long term Ed25519 identity (standard Ed25519 / SHA-512). Secrets are wiped on destruction.
class Identity {
public:
    explicit Identity(const Key32& seed);
    Identity(const Identity&) = default;
    Identity& operator=(const Identity&) = default;
    ~Identity();

    static std::optional<Identity> generate(const RandomFn& random);

    const Key32& seed() const { return seed_; }
    const Key32& publicKey() const { return public_; }
    Signature sign(ByteView message) const;

private:
    Key32 seed_{};
    Key32 public_{};
    std::array<std::uint8_t, 64> secret_{};
};

// False for a signature of the wrong length.
bool verifySignature(const Key32& publicKey, ByteView message, ByteView signature);

}  // namespace ed::crypto
