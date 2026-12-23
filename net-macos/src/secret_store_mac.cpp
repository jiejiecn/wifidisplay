// SPDX-License-Identifier: GPL-3.0-only
// No encryption here (ADR-008): without a Developer ID the keychain would ask again after every build, so
// identity.json stays private through its permissions (identity.cpp). The blob is the secret between a
// magic number and a checksum, so that a damaged or foreign one is refused as DPAPI refuses it.
#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <array>

#include "ed/net/secret_store.h"

namespace ed::net {
namespace {

constexpr std::array<std::uint8_t, 4> kMagic{'E', 'D', 'S', '1'};
constexpr std::size_t kDigest = CC_SHA256_DIGEST_LENGTH;

std::array<std::uint8_t, kDigest> digestOf(std::span<const std::uint8_t> data) {
    std::array<std::uint8_t, kDigest> digest{};
    CC_SHA256(data.data(), static_cast<CC_LONG>(data.size()), digest.data());
    return digest;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> protectSecret(std::span<const std::uint8_t> plain) {
    std::vector<std::uint8_t> blob(kMagic.size() + plain.size() + kDigest);
    const auto body = std::copy(kMagic.begin(), kMagic.end(), blob.begin());
    const auto tail = std::copy(plain.begin(), plain.end(), body);
    const auto digest = digestOf({blob.data(), kMagic.size() + plain.size()});
    std::copy(digest.begin(), digest.end(), tail);
    return blob;
}

std::optional<std::vector<std::uint8_t>> unprotectSecret(std::span<const std::uint8_t> blob) {
    if (blob.size() < kMagic.size() + kDigest || !std::equal(kMagic.begin(), kMagic.end(), blob.begin()))
        return std::nullopt;
    const auto signedPart = blob.first(blob.size() - kDigest);
    const auto digest = digestOf(signedPart);
    if (!std::equal(digest.begin(), digest.end(), blob.end() - kDigest)) return std::nullopt;
    return std::vector<std::uint8_t>(signedPart.begin() + kMagic.size(), signedPart.end());
}

}  // namespace ed::net
