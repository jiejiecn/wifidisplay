// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/aes_gcm.h"

#include <windows.h>

#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <vector>

namespace ed::net {
namespace {

constexpr std::size_t kTag = 16;

std::array<std::uint8_t, 12> ivOf(const std::array<std::uint8_t, 4>& salt, std::uint64_t seq) {
    std::array<std::uint8_t, 12> iv{};
    std::copy(salt.begin(), salt.end(), iv.begin());
    for (int i = 0; i < 8; ++i) iv[4 + i] = static_cast<std::uint8_t>(seq >> (8 * i));
    return iv;
}

// CNG takes non-const pointers for inputs it does not modify.
PUCHAR in(const std::uint8_t* p) { return const_cast<PUCHAR>(p); }

}  // namespace

struct AesGcm::Impl {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    std::vector<std::uint8_t> keyObject;
    std::array<std::uint8_t, 4> salt{};

    ~Impl() {
        if (key) BCryptDestroyKey(key);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        crypto::wipe(keyObject);
        crypto::wipe(salt);
    }

    bool init(const crypto::MediaKey& material) {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0)
            return false;
        if (BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
                              reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                              sizeof(BCRYPT_CHAIN_MODE_GCM), 0) < 0)
            return false;
        DWORD size = 0, got = 0;
        if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size),
                              sizeof size, &got, 0) < 0)
            return false;
        keyObject.resize(size);
        std::copy_n(material.begin() + 16, salt.size(), salt.begin());
        return BCryptGenerateSymmetricKey(algorithm, &key, keyObject.data(), size,
                                          in(material.data()), 16, 0) >= 0;
    }

    bool run(bool encrypt, std::uint64_t seq, std::span<const std::uint8_t> aad,
             const std::uint8_t* input, std::size_t size, std::uint8_t* output,
             std::uint8_t* tag) {
        auto iv = ivOf(salt, seq);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = iv.data();
        info.cbNonce = static_cast<ULONG>(iv.size());
        info.pbAuthData = aad.empty() ? nullptr : in(aad.data());
        info.cbAuthData = static_cast<ULONG>(aad.size());
        info.pbTag = tag;
        info.cbTag = kTag;
        // A null output pointer would make CNG only report the size and skip the tag.
        std::uint8_t none = 0;
        if (size == 0) input = output = &none;
        ULONG done = 0;
        const auto n = static_cast<ULONG>(size);
        const NTSTATUS status =
            encrypt ? BCryptEncrypt(key, in(input), n, &info, nullptr, 0, output, n, &done, 0)
                    : BCryptDecrypt(key, in(input), n, &info, nullptr, 0, output, n, &done, 0);
        return status >= 0 && done == n;
    }
};

AesGcm::AesGcm(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

AesGcm::~AesGcm() = default;

std::unique_ptr<AesGcm> AesGcm::create(const crypto::MediaKey& key) {
    auto impl = std::make_unique<Impl>();
    if (!impl->init(key)) return nullptr;
    return std::unique_ptr<AesGcm>(new AesGcm(std::move(impl)));
}

bool AesGcm::seal(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                  std::span<const std::uint8_t> plain, std::span<std::uint8_t> out) {
    if (out.size() != plain.size() + kTag) return false;
    return impl_->run(true, packetSeq, aad, plain.data(), plain.size(), out.data(),
                      out.data() + plain.size());
}

bool AesGcm::open(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                  std::span<const std::uint8_t> sealed, std::span<std::uint8_t> out) {
    if (sealed.size() < kTag || out.size() != sealed.size() - kTag) return false;
    std::array<std::uint8_t, kTag> tag{};
    std::copy_n(sealed.begin() + static_cast<std::ptrdiff_t>(out.size()), kTag, tag.begin());
    return impl_->run(false, packetSeq, aad, sealed.data(), out.size(), out.data(), tag.data());
}

}  // namespace ed::net
