// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/keys.h"

#include "monocypher-ed25519.h"
#include "monocypher.h"

namespace ed::crypto {
namespace {

// Monocypher takes pointers; an empty span may hold a null one.
const std::uint8_t* data(ByteView v) {
    static const std::uint8_t kNone = 0;
    return v.empty() ? &kNone : v.data();
}

}  // namespace

void wipe(std::span<std::uint8_t> secret) {
    if (!secret.empty()) crypto_wipe(secret.data(), secret.size());
}

bool constantTimeEqual(ByteView a, ByteView b) {
    if (a.size() != b.size()) return false;
    unsigned diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned>(a[i] ^ b[i]);
    return diff == 0;
}

Hash512 sha512(std::initializer_list<ByteView> parts) {
    crypto_sha512_ctx ctx;
    crypto_sha512_init(&ctx);
    for (const ByteView part : parts) crypto_sha512_update(&ctx, data(part), part.size());
    Hash512 out;
    crypto_sha512_final(&ctx, out.data());
    return out;
}

Hash512 hmacSha512(ByteView key, ByteView message) {
    Hash512 out;
    crypto_sha512_hmac(out.data(), data(key), key.size(), data(message), message.size());
    return out;
}

Hash512 hkdfExtract(ByteView salt, ByteView ikm) { return hmacSha512(salt, ikm); }

bool hkdfExpand(const Hash512& prk, ByteView info, std::span<std::uint8_t> out) {
    if (out.empty() || out.size() > 255 * 64) return false;
    crypto_sha512_hkdf_expand(out.data(), out.size(), prk.data(), prk.size(), data(info),
                              info.size());
    return true;
}

Key32 x25519PublicKey(const Key32& secret) {
    Key32 out;
    crypto_x25519_public_key(out.data(), secret.data());
    return out;
}

std::optional<Key32> x25519(const Key32& secret, const Key32& peer) {
    Key32 out;
    crypto_x25519(out.data(), secret.data(), peer.data());
    if (constantTimeEqual(out, Key32{})) return std::nullopt;
    return out;
}

Identity::Identity(const Key32& seed) : seed_(seed) {
    Key32 consumed = seed;  // Monocypher wipes the seed it is given
    crypto_ed25519_key_pair(secret_.data(), public_.data(), consumed.data());
}

Identity::~Identity() {
    wipe(seed_);
    wipe(secret_);
}

std::optional<Identity> Identity::generate(const RandomFn& random) {
    Key32 seed{};
    if (!random || !random(seed)) return std::nullopt;
    std::optional<Identity> identity(std::in_place, seed);
    wipe(seed);
    return identity;
}

Signature Identity::sign(ByteView message) const {
    Signature out;
    crypto_ed25519_sign(out.data(), secret_.data(), data(message), message.size());
    return out;
}

bool verifySignature(const Key32& publicKey, ByteView message, ByteView signature) {
    if (signature.size() != 64) return false;
    return crypto_ed25519_check(signature.data(), publicKey.data(), data(message),
                                message.size()) == 0;
}

}  // namespace ed::crypto
