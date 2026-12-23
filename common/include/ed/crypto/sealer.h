// SPDX-License-Identifier: GPL-3.0-only
// Sealing of control frames after AuthResult (docs/03-protocol.md section 3.1):
// XChaCha20-Poly1305, nonce = 8 byte little-endian frame counter followed by 16 zero bytes, no AAD,
// frame body = ciphertext || 16 byte tag.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "ed/crypto/keys.h"

namespace ed::crypto {

inline constexpr std::size_t kSealTagBytes = 16;

// One direction of one connection: either only seal() or only open() is used. Not thread safe; the
// order of seal() calls must be the order on the wire. Not copyable (a copy would reuse nonces).
class Sealer {
public:
    explicit Sealer(const Key32& key) : key_(key) {}
    Sealer(const Sealer&) = delete;
    Sealer& operator=(const Sealer&) = delete;
    ~Sealer() { wipe(key_); }

    std::vector<std::uint8_t> seal(ByteView plain);
    // nullopt for a forged, damaged, reordered or repeated frame. The first failure is final: the
    // connection must be closed and every later call fails.
    std::optional<std::vector<std::uint8_t>> open(ByteView sealed);

private:
    std::array<std::uint8_t, 24> nextNonce() const;

    Key32 key_;
    std::uint64_t counter_ = 0;
    bool failed_ = false;
};

}  // namespace ed::crypto
