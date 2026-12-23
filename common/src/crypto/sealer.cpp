// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/sealer.h"

#include "monocypher.h"

namespace ed::crypto {

std::array<std::uint8_t, 24> Sealer::nextNonce() const {
    std::array<std::uint8_t, 24> nonce{};
    for (int i = 0; i < 8; ++i) nonce[i] = static_cast<std::uint8_t>(counter_ >> (8 * i));
    return nonce;
}

std::vector<std::uint8_t> Sealer::seal(ByteView plain) {
    std::vector<std::uint8_t> out(plain.size() + kSealTagBytes);
    const auto nonce = nextNonce();
    crypto_aead_lock(out.data(), out.data() + plain.size(), key_.data(), nonce.data(), nullptr, 0,
                     plain.data(), plain.size());
    ++counter_;
    return out;
}

std::optional<std::vector<std::uint8_t>> Sealer::open(ByteView sealed) {
    if (failed_ || sealed.size() < kSealTagBytes) {
        failed_ = true;
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(sealed.size() - kSealTagBytes);
    const auto nonce = nextNonce();
    if (crypto_aead_unlock(out.data(), sealed.data() + out.size(), key_.data(), nonce.data(),
                           nullptr, 0, sealed.data(), out.size()) != 0) {
        failed_ = true;
        return std::nullopt;
    }
    ++counter_;
    return out;
}

}  // namespace ed::crypto
