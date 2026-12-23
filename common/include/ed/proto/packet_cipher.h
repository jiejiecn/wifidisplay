// SPDX-License-Identifier: GPL-3.0-only
// Cipher of sealed media packets (docs/03-protocol.md section 4.1) and the receiver's replay
// window. The platform implements the cipher (ed/net/aes_gcm.h).
#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ed::proto {

// AES-128-GCM with a 16 byte tag; the implementation builds the IV from its salt and packetSeq.
// Not thread safe: one object per session and side.
class IPacketCipher {
 public:
  virtual ~IPacketCipher() = default;
  // out.size() == plain.size() + 16: ciphertext || tag.
  virtual bool seal(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                    std::span<const std::uint8_t> plain, std::span<std::uint8_t> out) = 0;
  // out.size() == sealed.size() - 16. False (and `out` unusable) if authentication fails.
  virtual bool open(std::uint64_t packetSeq, std::span<const std::uint8_t> aad,
                    std::span<const std::uint8_t> sealed, std::span<std::uint8_t> out) = 0;
};

// Sliding window of 1024 packetSeq values. Call add() only for authenticated packets.
class ReplayWindow {
 public:
  static constexpr std::uint64_t kSize = 1024;

  // Not seen before and not older than the window.
  bool fresh(std::uint64_t seq) const {
    if (!any_ || seq > highest_) return true;
    return highest_ - seq < kSize && !seen_[seq % kSize];
  }
  void add(std::uint64_t seq) {
    if (!any_) {
      any_ = true;
      highest_ = seq;
    } else if (seq > highest_) {
      if (seq - highest_ >= kSize) {
        seen_.reset();
      } else {
        for (std::uint64_t s = highest_ + 1; s <= seq; ++s) seen_.reset(s % kSize);
      }
      highest_ = seq;
    }
    seen_.set(seq % kSize);
  }

 private:
  std::bitset<kSize> seen_;
  std::uint64_t highest_ = 0;
  bool any_ = false;
};

}  // namespace ed::proto
