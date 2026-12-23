// SPDX-License-Identifier: GPL-3.0-only
// UDP media packet header, docs/03-protocol.md section 4. All fields little-endian.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ed::proto {

inline constexpr std::size_t kHeaderSize = 24;
inline constexpr std::size_t kMaxPayload = 1400;
inline constexpr std::size_t kMaxPacketSize = kHeaderSize + kMaxPayload;
inline constexpr std::uint8_t kPacketVersion = 1;  // header byte 2
// Encrypted packets (section 4.1): 32 byte header (the 24 above plus u64 packetSeq), body =
// ciphertext || 16 byte tag. The body stays within kMaxPayload, so a chunk holds less plaintext.
inline constexpr std::size_t kEncryptedHeaderSize = 32;
inline constexpr std::size_t kPacketTagSize = 16;
inline constexpr std::size_t kMaxEncryptedChunk = kMaxPayload - kPacketTagSize;
inline constexpr std::size_t kMaxEncryptedPacketSize = kEncryptedHeaderSize + kMaxPayload;
inline constexpr std::uint8_t kMagic0 = 'V';
inline constexpr std::uint8_t kMagic1 = 'D';

enum class PacketType : std::uint8_t { Video = 0, Fec = 1, Config = 2 };

namespace PacketFlags {
inline constexpr std::uint8_t Keyframe = 1u << 0;
inline constexpr std::uint8_t LastChunkOfFrame = 1u << 1;
inline constexpr std::uint8_t Encrypted = 1u << 2;
// Bits 3..7 are reserved. Policy: a receiver rejects packets with any reserved flag bit set
// (ParseError::ReservedFlags) so future flag meanings cannot be silently misread; a sender always
// writes them as 0. The reserved *byte* at offset 5 is ignored on parse and written as 0.
inline constexpr std::uint8_t ReservedMask = 0xF8;
}  // namespace PacketFlags

struct PacketHeader {
  PacketType type = PacketType::Video;
  std::uint8_t flags = 0;
  std::uint16_t headerLen = static_cast<std::uint16_t>(kHeaderSize);  // >= 24 after parse
  std::uint32_t sessionId = 0;
  std::uint32_t frameId = 0;
  std::uint16_t chunkIndex = 0;
  std::uint16_t chunkCount = 1;
  std::uint32_t sendTimestampUs = 0;

  bool keyframe() const { return (flags & PacketFlags::Keyframe) != 0; }
  bool lastChunk() const { return (flags & PacketFlags::LastChunkOfFrame) != 0; }
  bool encrypted() const { return (flags & PacketFlags::Encrypted) != 0; }
};

enum class ParseError : std::uint8_t {
  None = 0,
  TooShort,  // fewer than 24 bytes
  BadMagic,
  UnsupportedVersion,
  BadHeaderLen,  // headerLen < 24 or > packet size
  UnknownType,
  ReservedFlags,
  ZeroChunkCount,
  ChunkIndexOutOfRange,  // chunkIndex >= chunkCount
  PayloadTooLarge,       // payload > 1400
};

const char* toString(ParseError e);

struct ParseResult {
  ParseError error = ParseError::None;
  PacketHeader header{};
  std::span<const std::uint8_t> payload{};  // view into the input buffer
  bool ok() const { return error == ParseError::None; }
};

// Serialises `h` as a 24-byte header (headerLen is always written as 24, magic/version fixed,
// reserved byte 0). Returns false if `out` is smaller than 24 bytes.
bool writeHeader(const PacketHeader& h, std::span<std::uint8_t> out);

// The 32-byte header of an encrypted packet (headerLen 32, packetSeq at offset 24). The Encrypted
// flag is the caller's. False if `out` is smaller than 32 bytes.
bool writeEncryptedHeader(const PacketHeader& h, std::uint64_t packetSeq,
                          std::span<std::uint8_t> out);
// packetSeq of a packet of at least 32 bytes.
std::uint64_t readPacketSeq(std::span<const std::uint8_t> packet);

// Validates and parses one datagram. Never throws; headerLen > 24 is accepted and the extra header
// bytes are skipped (forward compatibility): the payload starts at headerLen.
ParseResult parse(std::span<const std::uint8_t> packet);

}  // namespace ed::proto
