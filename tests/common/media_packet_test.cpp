// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "ed/proto/media_packet.h"

using namespace ed::proto;

namespace {
PacketHeader sample() {
  PacketHeader h;
  h.type = PacketType::Fec;
  h.flags = PacketFlags::Keyframe | PacketFlags::LastChunkOfFrame;
  h.sessionId = 0xA1B2C3D4;
  h.frameId = 0x01020304;
  h.chunkIndex = 2;
  h.chunkCount = 5;
  h.sendTimestampUs = 0xFFEEDDCC;
  return h;
}
std::vector<std::uint8_t> make(const PacketHeader& h, std::size_t payload) {
  std::vector<std::uint8_t> v(kHeaderSize + payload, 0x5A);
  EXPECT_TRUE(writeHeader(h, v));
  return v;
}
}  // namespace

TEST(MediaPacket, WireLayoutIsLittleEndian) {
  std::array<std::uint8_t, kHeaderSize> b{};
  ASSERT_TRUE(writeHeader(sample(), b));
  const std::array<std::uint8_t, kHeaderSize> expect = {
      'V', 'D', 1, 1, 0x03, 0, 24, 0,  //
      0xD4, 0xC3, 0xB2, 0xA1,          //
      0x04, 0x03, 0x02, 0x01,          //
      2, 0, 5, 0,                      //
      0xCC, 0xDD, 0xEE, 0xFF};
  EXPECT_EQ(b, expect);
}

TEST(MediaPacket, RoundTrip) {
  const auto pkt = make(sample(), 10);
  const auto r = parse(pkt);
  ASSERT_TRUE(r.ok());
  const auto h = sample();
  EXPECT_EQ(r.header.type, h.type);
  EXPECT_EQ(r.header.flags, h.flags);
  EXPECT_EQ(r.header.headerLen, 24);
  EXPECT_EQ(r.header.sessionId, h.sessionId);
  EXPECT_EQ(r.header.frameId, h.frameId);
  EXPECT_EQ(r.header.chunkIndex, h.chunkIndex);
  EXPECT_EQ(r.header.chunkCount, h.chunkCount);
  EXPECT_EQ(r.header.sendTimestampUs, h.sendTimestampUs);
  EXPECT_TRUE(r.header.keyframe());
  EXPECT_TRUE(r.header.lastChunk());
  EXPECT_FALSE(r.header.encrypted());
  EXPECT_EQ(r.payload.size(), 10u);
  EXPECT_EQ(r.payload.data(), pkt.data() + 24);
}

TEST(MediaPacket, WriteHeaderRejectsSmallBuffer) {
  std::array<std::uint8_t, 23> b{};
  EXPECT_FALSE(writeHeader(sample(), b));
}

TEST(MediaPacket, TooShort) {
  auto pkt = make(sample(), 0);
  for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{23}})
    EXPECT_EQ(parse(std::span(pkt).first(n)).error, ParseError::TooShort);
}

TEST(MediaPacket, BadMagicAndVersion) {
  auto pkt = make(sample(), 0);
  pkt[0] = 'X';
  EXPECT_EQ(parse(pkt).error, ParseError::BadMagic);
  pkt = make(sample(), 0);
  pkt[1] = 'X';
  EXPECT_EQ(parse(pkt).error, ParseError::BadMagic);
  pkt = make(sample(), 0);
  pkt[2] = 2;
  EXPECT_EQ(parse(pkt).error, ParseError::UnsupportedVersion);
  pkt[2] = 0;
  EXPECT_EQ(parse(pkt).error, ParseError::UnsupportedVersion);
}

TEST(MediaPacket, BadHeaderLen) {
  auto pkt = make(sample(), 4);
  pkt[6] = 23;
  EXPECT_EQ(parse(pkt).error, ParseError::BadHeaderLen);
  pkt[6] = 29;  // packet is 28 bytes
  EXPECT_EQ(parse(pkt).error, ParseError::BadHeaderLen);
  pkt[6] = 28;  // exactly the packet size: ok, empty payload
  EXPECT_TRUE(parse(pkt).ok());
}

TEST(MediaPacket, UnknownType) {
  auto pkt = make(sample(), 0);
  pkt[3] = 3;
  EXPECT_EQ(parse(pkt).error, ParseError::UnknownType);
  pkt[3] = 0xFF;
  EXPECT_EQ(parse(pkt).error, ParseError::UnknownType);
}

TEST(MediaPacket, ReservedFlagBitsRejected) {
  for (int bit = 3; bit < 8; ++bit) {
    auto pkt = make(sample(), 0);
    pkt[4] = static_cast<std::uint8_t>(1u << bit);
    EXPECT_EQ(parse(pkt).error, ParseError::ReservedFlags) << bit;
  }
  auto pkt = make(sample(), 0);
  pkt[4] = 0x07;  // all defined flags
  EXPECT_TRUE(parse(pkt).ok());
  pkt[5] = 0xEE;  // reserved byte ignored
  EXPECT_TRUE(parse(pkt).ok());
}

TEST(MediaPacket, ChunkFields) {
  auto h = sample();
  h.chunkCount = 0;
  EXPECT_EQ(parse(make(h, 0)).error, ParseError::ZeroChunkCount);
  h.chunkCount = 3;
  h.chunkIndex = 3;
  EXPECT_EQ(parse(make(h, 0)).error, ParseError::ChunkIndexOutOfRange);
  h.chunkIndex = 2;
  EXPECT_TRUE(parse(make(h, 0)).ok());
  h.chunkCount = 65535;
  h.chunkIndex = 65534;
  EXPECT_TRUE(parse(make(h, 0)).ok());
}

TEST(MediaPacket, PayloadBoundaries) {
  for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{1400}}) {
    const auto r = parse(make(sample(), n));
    ASSERT_TRUE(r.ok()) << n;
    EXPECT_EQ(r.payload.size(), n);
  }
  EXPECT_EQ(parse(make(sample(), 1401)).error, ParseError::PayloadTooLarge);
}

TEST(MediaPacket, LongerHeaderIsAcceptedAndExtraSkipped) {
  auto pkt = make(sample(), 0);
  pkt.insert(pkt.end(), {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x11, 0x22});  // 8 extra header bytes
  pkt.insert(pkt.end(), {1, 2, 3});                                          // payload
  pkt[6] = 32;
  const auto r = parse(pkt);
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r.header.headerLen, 32);
  ASSERT_EQ(r.payload.size(), 3u);
  EXPECT_EQ(r.payload[0], 1);
  // Payload bound applies after skipping the extended header.
  pkt.resize(32 + 1400);
  EXPECT_TRUE(parse(pkt).ok());
  pkt.resize(32 + 1401);
  EXPECT_EQ(parse(pkt).error, ParseError::PayloadTooLarge);
}

TEST(MediaPacket, ToStringCoversAllErrors) {
  for (int e = 0; e <= static_cast<int>(ParseError::PayloadTooLarge); ++e)
    EXPECT_STRNE(toString(static_cast<ParseError>(e)), "?");
}
