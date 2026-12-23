// SPDX-License-Identifier: GPL-3.0-only
// AES-128-GCM media packet cipher on CNG (docs/03-protocol.md section 4.1), Windows 7 SP1
// compatible.
#pragma once

#include <memory>

#include "ed/crypto/keys.h"
#include "ed/proto/packet_cipher.h"

namespace ed::net {

// IV = 4 byte salt || packetSeq (8 bytes little-endian). The key handle lives as long as the
// object and seal / open allocate nothing. Not thread safe.
class AesGcm final : public proto::IPacketCipher {
 public:
    // `key`: 16 byte AES key then 4 byte salt (SessionKeys::mediaKey). nullptr on failure.
    static std::unique_ptr<AesGcm> create(const crypto::MediaKey& key);
    ~AesGcm() override;
    AesGcm(const AesGcm&) = delete;
    AesGcm& operator=(const AesGcm&) = delete;

    bool seal(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
              std::span<const std::uint8_t> plain, std::span<std::uint8_t> out) override;
    bool open(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
              std::span<const std::uint8_t> sealed, std::span<std::uint8_t> out) override;

 private:
    struct Impl;
    explicit AesGcm(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace ed::net
