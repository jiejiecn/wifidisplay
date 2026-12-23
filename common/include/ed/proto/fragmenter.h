// SPDX-License-Identifier: GPL-3.0-only
// Splits one encoded frame into media packets with <= 1400-byte payload (docs/03-protocol.md s4).
#pragma once

#include <cstdint>
#include <functional>
#include <span>

#include "ed/proto/media_packet.h"
#include "ed/proto/packet_cipher.h"

namespace ed::proto {

inline constexpr std::size_t kMaxChunksPerFrame = 65535;
inline constexpr std::size_t kMaxFrameBytes = kMaxChunksPerFrame * kMaxPayload;

// Encryption state of one media session's sender: keep it for the session's lifetime, so that no
// packetSeq (and with it no IV) is used twice with the same key.
struct PacketEncryption {
  IPacketCipher* cipher = nullptr;
  std::uint64_t nextSeq = 0;
};

struct FragmentParams {
  std::uint32_t sessionId = 0;
  std::uint32_t frameId = 0;
  bool keyframe = false;
  bool encrypted = false;  // sets the Encrypted flag only; payload is passed through unchanged
  PacketType type = PacketType::Video;
  std::uint32_t sendTimestampUs = 0;
  // Non-null: every packet is sealed (32-byte header, Encrypted flag, chunks of at most 1384
  // bytes) and `encrypted` is ignored. Not owned.
  PacketEncryption* encryption = nullptr;
};

// CipherFailed may follow packets already emitted; the others emit nothing.
enum class FragmentError : std::uint8_t { None = 0, EmptyFrame, FrameTooLarge, CipherFailed };

// Receives each complete packet (header + payload). The span is only valid during the call
// (one reusable stack buffer is used: no per-packet allocation).
using PacketSink = std::function<void(std::span<const std::uint8_t> packet)>;

// Number of chunks needed for `frameBytes` (0 for an empty frame).
std::size_t chunkCountFor(std::size_t frameBytes);

// Emits packets in chunk order.
FragmentError fragment(std::span<const std::uint8_t> frame, const FragmentParams& params,
                       const PacketSink& sink);

}  // namespace ed::proto
