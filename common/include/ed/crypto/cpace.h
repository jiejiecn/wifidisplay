// SPDX-License-Identifier: GPL-3.0-only
// CPACE-X25519-SHA512, draft-irtf-cfrg-cpace-14, initiator-responder mode (docs/03-protocol.md
// section 2.2, ADR-004). Pure functions; the handshake supplies PRS, CI, sid and the scalars.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "ed/crypto/keys.h"

namespace ed::crypto {

// generator_string("CPace255", PRS, CI, sid, 128): LEB128 length-prefixed fields with zero padding
// up to the SHA-512 block size.
std::vector<std::uint8_t> cpaceGeneratorString(ByteView prs, ByteView ci, ByteView sid);

// The generator g = elligator2(SHA-512(generator string)[0..32]).
Key32 cpaceGenerator(ByteView prs, ByteView ci, ByteView sid);

// Own public share Ya / Yb = X25519(scalar, g). `scalar` is 32 random bytes.
Key32 cpaceShare(const Key32& scalar, const Key32& generator);

// K = X25519(scalar, peer share); nullopt (abort) when it is the neutral element.
inline std::optional<Key32> cpaceSharedPoint(const Key32& scalar, const Key32& peerShare) {
    return x25519(scalar, peerShare);
}

// ISK = SHA-512(lv_cat("CPace255_ISK", sid, K) || lv_cat(Ya, ADa) || lv_cat(Yb, ADb)).
Hash512 cpaceIsk(ByteView sid, const Key32& k, const Key32& ya, ByteView ada, const Key32& yb,
                 ByteView adb);

namespace detail {
// RFC 9380 map_to_curve_elligator2 for curve25519 (u coordinate only) of decodeUCoordinate(bytes):
// bit 255 is ignored, the other 255 bits are a field element. Exposed for tests.
Key32 mapToCurve(const Key32& bytes);
}  // namespace detail

}  // namespace ed::crypto
