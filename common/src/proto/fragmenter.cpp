// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/fragmenter.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace ed::proto {
namespace {

FragmentError fragmentEncrypted(std::span<const std::uint8_t> frame, const FragmentParams& params,
                                const PacketSink& sink) {
  PacketEncryption& enc = *params.encryption;
  if (!enc.cipher) return FragmentError::CipherFailed;
  const std::size_t chunks = (frame.size() + kMaxEncryptedChunk - 1) / kMaxEncryptedChunk;
  if (chunks > kMaxChunksPerFrame) return FragmentError::FrameTooLarge;

  std::array<std::uint8_t, kMaxEncryptedPacketSize> buf;
  PacketHeader h;
  h.type = params.type;
  h.sessionId = params.sessionId;
  h.frameId = params.frameId;
  h.chunkCount = static_cast<std::uint16_t>(chunks);
  h.sendTimestampUs = params.sendTimestampUs;
  std::uint8_t baseFlags = PacketFlags::Encrypted;
  if (params.keyframe) baseFlags |= PacketFlags::Keyframe;

  for (std::size_t i = 0; i < chunks; ++i) {
    const std::size_t off = i * kMaxEncryptedChunk;
    const std::size_t len = std::min(kMaxEncryptedChunk, frame.size() - off);
    h.chunkIndex = static_cast<std::uint16_t>(i);
    h.flags = baseFlags;
    if (i + 1 == chunks) h.flags |= PacketFlags::LastChunkOfFrame;
    const std::uint64_t seq = enc.nextSeq++;  // consumed even if sealing fails
    writeEncryptedHeader(h, seq, buf);
    const std::span<std::uint8_t> all(buf);
    if (!enc.cipher->seal(seq, all.first(kEncryptedHeaderSize), frame.subspan(off, len),
                          all.subspan(kEncryptedHeaderSize, len + kPacketTagSize)))
      return FragmentError::CipherFailed;
    sink(all.first(kEncryptedHeaderSize + len + kPacketTagSize));
  }
  return FragmentError::None;
}

}  // namespace

std::size_t chunkCountFor(std::size_t frameBytes) {
  return (frameBytes + kMaxPayload - 1) / kMaxPayload;
}

FragmentError fragment(std::span<const std::uint8_t> frame, const FragmentParams& params,
                       const PacketSink& sink) {
  if (frame.empty()) return FragmentError::EmptyFrame;
  if (params.encryption) return fragmentEncrypted(frame, params, sink);
  const std::size_t chunks = chunkCountFor(frame.size());
  if (chunks > kMaxChunksPerFrame) return FragmentError::FrameTooLarge;

  std::array<std::uint8_t, kMaxPacketSize> buf;
  PacketHeader h;
  h.type = params.type;
  h.sessionId = params.sessionId;
  h.frameId = params.frameId;
  h.chunkCount = static_cast<std::uint16_t>(chunks);
  h.sendTimestampUs = params.sendTimestampUs;
  std::uint8_t baseFlags = 0;
  if (params.keyframe) baseFlags |= PacketFlags::Keyframe;
  if (params.encrypted) baseFlags |= PacketFlags::Encrypted;

  for (std::size_t i = 0; i < chunks; ++i) {
    const std::size_t off = i * kMaxPayload;
    const std::size_t len = std::min(kMaxPayload, frame.size() - off);
    h.chunkIndex = static_cast<std::uint16_t>(i);
    h.flags = baseFlags;
    if (i + 1 == chunks) h.flags |= PacketFlags::LastChunkOfFrame;
    writeHeader(h, buf);
    std::memcpy(buf.data() + kHeaderSize, frame.data() + off, len);
    sink(std::span<const std::uint8_t>(buf.data(), kHeaderSize + len));
  }
  return FragmentError::None;
}

}  // namespace ed::proto
