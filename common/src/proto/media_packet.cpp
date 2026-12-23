// SPDX-License-Identifier: GPL-3.0-only
#include "ed/proto/media_packet.h"

namespace ed::proto {
namespace {
void put16(std::uint8_t* p, std::uint16_t v) {
  p[0] = static_cast<std::uint8_t>(v);
  p[1] = static_cast<std::uint8_t>(v >> 8);
}
void put32(std::uint8_t* p, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
std::uint16_t get16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
std::uint32_t get32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
}  // namespace

const char* toString(ParseError e) {
  switch (e) {
    case ParseError::None: return "none";
    case ParseError::TooShort: return "too short";
    case ParseError::BadMagic: return "bad magic";
    case ParseError::UnsupportedVersion: return "unsupported version";
    case ParseError::BadHeaderLen: return "bad headerLen";
    case ParseError::UnknownType: return "unknown type";
    case ParseError::ReservedFlags: return "reserved flags set";
    case ParseError::ZeroChunkCount: return "chunkCount is zero";
    case ParseError::ChunkIndexOutOfRange: return "chunkIndex out of range";
    case ParseError::PayloadTooLarge: return "payload too large";
  }
  return "?";
}

bool writeHeader(const PacketHeader& h, std::span<std::uint8_t> out) {
  if (out.size() < kHeaderSize) return false;
  std::uint8_t* p = out.data();
  p[0] = kMagic0;
  p[1] = kMagic1;
  p[2] = kPacketVersion;
  p[3] = static_cast<std::uint8_t>(h.type);
  p[4] = h.flags;
  p[5] = 0;
  put16(p + 6, static_cast<std::uint16_t>(kHeaderSize));
  put32(p + 8, h.sessionId);
  put32(p + 12, h.frameId);
  put16(p + 16, h.chunkIndex);
  put16(p + 18, h.chunkCount);
  put32(p + 20, h.sendTimestampUs);
  return true;
}

bool writeEncryptedHeader(const PacketHeader& h, std::uint64_t packetSeq,
                          std::span<std::uint8_t> out) {
  if (out.size() < kEncryptedHeaderSize || !writeHeader(h, out)) return false;
  put16(out.data() + 6, static_cast<std::uint16_t>(kEncryptedHeaderSize));
  put32(out.data() + 24, static_cast<std::uint32_t>(packetSeq));
  put32(out.data() + 28, static_cast<std::uint32_t>(packetSeq >> 32));
  return true;
}

std::uint64_t readPacketSeq(std::span<const std::uint8_t> packet) {
  return get32(packet.data() + 24) | (static_cast<std::uint64_t>(get32(packet.data() + 28)) << 32);
}

ParseResult parse(std::span<const std::uint8_t> packet) {
  ParseResult r;
  auto fail = [&r](ParseError e) {
    r.error = e;
    return r;
  };
  if (packet.size() < kHeaderSize) return fail(ParseError::TooShort);
  const std::uint8_t* p = packet.data();
  if (p[0] != kMagic0 || p[1] != kMagic1) return fail(ParseError::BadMagic);
  if (p[2] != kPacketVersion) return fail(ParseError::UnsupportedVersion);
  const std::uint16_t headerLen = get16(p + 6);
  if (headerLen < kHeaderSize || headerLen > packet.size()) return fail(ParseError::BadHeaderLen);
  if (p[3] > static_cast<std::uint8_t>(PacketType::Config)) return fail(ParseError::UnknownType);
  if ((p[4] & PacketFlags::ReservedMask) != 0) return fail(ParseError::ReservedFlags);

  PacketHeader h;
  h.type = static_cast<PacketType>(p[3]);
  h.flags = p[4];
  h.headerLen = headerLen;
  h.sessionId = get32(p + 8);
  h.frameId = get32(p + 12);
  h.chunkIndex = get16(p + 16);
  h.chunkCount = get16(p + 18);
  h.sendTimestampUs = get32(p + 20);
  if (h.chunkCount == 0) return fail(ParseError::ZeroChunkCount);
  if (h.chunkIndex >= h.chunkCount) return fail(ParseError::ChunkIndexOutOfRange);
  if (packet.size() - headerLen > kMaxPayload) return fail(ParseError::PayloadTooLarge);

  r.header = h;
  r.payload = packet.subspan(headerLen);
  return r;
}

}  // namespace ed::proto
