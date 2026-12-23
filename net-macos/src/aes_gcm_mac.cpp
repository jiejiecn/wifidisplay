// SPDX-License-Identifier: GPL-3.0-only
// ed::net::AesGcm on CryptoKit (aes_gcm.swift). CryptoKit returns new buffers, which are copied into the
// caller's.
#include <algorithm>
#include <array>

#include "ed/net/aes_gcm.h"

extern "C" {
void* ed_aesgcm_create(const std::uint8_t* key, long keyBytes);
void ed_aesgcm_destroy(void* context);
bool ed_aesgcm_seal(void* context, const std::uint8_t* iv, const std::uint8_t* aad, long aadSize,
                    const std::uint8_t* plain, long size, std::uint8_t* out, std::uint8_t* tag);
bool ed_aesgcm_open(void* context, const std::uint8_t* iv, const std::uint8_t* aad, long aadSize,
                    const std::uint8_t* sealed, long size, const std::uint8_t* tag, std::uint8_t* out);
}

namespace ed::net {
namespace {

constexpr std::size_t kTag = 16;

std::array<std::uint8_t, 12> ivOf(const std::array<std::uint8_t, 4>& salt, std::uint64_t seq) {
    std::array<std::uint8_t, 12> iv{};
    std::copy(salt.begin(), salt.end(), iv.begin());
    for (int i = 0; i < 8; ++i) iv[4 + i] = static_cast<std::uint8_t>(seq >> (8 * i));
    return iv;
}

}  // namespace

struct AesGcm::Impl {
    void* context = nullptr;
    std::array<std::uint8_t, 4> salt{};

    ~Impl() {
        if (context) ed_aesgcm_destroy(context);
        crypto::wipe(salt);
    }
};

AesGcm::AesGcm(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

AesGcm::~AesGcm() = default;

std::unique_ptr<AesGcm> AesGcm::create(const crypto::MediaKey& key) {
    auto impl = std::make_unique<Impl>();
    impl->context = ed_aesgcm_create(key.data(), 16);
    std::copy_n(key.begin() + 16, impl->salt.size(), impl->salt.begin());
    return std::unique_ptr<AesGcm>(new AesGcm(std::move(impl)));
}

bool AesGcm::seal(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                  std::span<const std::uint8_t> plain, std::span<std::uint8_t> out) {
    if (out.size() != plain.size() + kTag) return false;
    const auto iv = ivOf(impl_->salt, packetSeq);
    return ed_aesgcm_seal(impl_->context, iv.data(), aad.data(), static_cast<long>(aad.size()), plain.data(),
                          static_cast<long>(plain.size()), out.data(), out.data() + plain.size());
}

bool AesGcm::open(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                  std::span<const std::uint8_t> sealed, std::span<std::uint8_t> out) {
    if (sealed.size() < kTag || out.size() != sealed.size() - kTag) return false;
    const auto iv = ivOf(impl_->salt, packetSeq);
    return ed_aesgcm_open(impl_->context, iv.data(), aad.data(), static_cast<long>(aad.size()), sealed.data(),
                          static_cast<long>(out.size()), sealed.data() + out.size(), out.data());
}

}  // namespace ed::net
