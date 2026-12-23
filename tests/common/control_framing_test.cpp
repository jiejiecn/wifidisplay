// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <vector>

#include "ed/proto/control_framing.h"

using namespace ed::proto;
using Bytes = std::vector<std::uint8_t>;

namespace {
Bytes body(std::size_t n, std::uint8_t seed) {
  Bytes b(n);
  for (std::size_t i = 0; i < n; ++i) b[i] = static_cast<std::uint8_t>(seed + i * 7);
  return b;
}
Bytes enc(const Bytes& b) { return *encodeFrame(b); }
}  // namespace

TEST(ControlFraming, EncodeLayout) {
  const Bytes b = {9, 8, 7};
  EXPECT_EQ(enc(b), (Bytes{3, 0, 0, 0, 9, 8, 7}));
  const auto big = enc(Bytes(0x01020, 1));  // 0x1020 = 4128
  EXPECT_EQ(big[0], 0x20);
  EXPECT_EQ(big[1], 0x10);
  EXPECT_EQ(big.size(), 4u + 0x1020);
}

TEST(ControlFraming, EncodeLimits) {
  EXPECT_FALSE(encodeFrame({}).has_value());
  EXPECT_TRUE(encodeFrame(Bytes(65536, 0)).has_value());
  EXPECT_FALSE(encodeFrame(Bytes(65537, 0)).has_value());
}

TEST(ControlFraming, ByteByByte) {
  const Bytes a = body(100, 1), b = body(1, 2), c = body(300, 3);
  Bytes stream;
  for (const auto& x : {a, b, c}) {
    const auto e = enc(x);
    stream.insert(stream.end(), e.begin(), e.end());
  }
  FrameDecoder d;
  std::vector<Bytes> got;
  for (auto byte : stream) {
    d.feed(std::span(&byte, 1));
    while (auto f = d.next()) got.push_back(*f);
  }
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[0], a);
  EXPECT_EQ(got[1], b);
  EXPECT_EQ(got[2], c);
  EXPECT_FALSE(d.failed());
  EXPECT_EQ(d.bufferedBytes(), 0u);
}

TEST(ControlFraming, MultipleFramesAndHalfFrameInOneRead) {
  const Bytes a = body(10, 1), b = body(20, 2), c = body(30, 3);
  Bytes stream = enc(a);
  for (const auto& x : {b, c}) {
    const auto e = enc(x);
    stream.insert(stream.end(), e.begin(), e.end());
  }
  const std::size_t cut = stream.size() - 10;  // chop the last frame
  FrameDecoder d;
  d.feed(std::span(stream).first(cut));
  EXPECT_EQ(d.next(), a);
  EXPECT_EQ(d.next(), b);
  EXPECT_FALSE(d.next().has_value());
  d.feed(std::span(stream).subspan(cut));
  EXPECT_EQ(d.next(), c);
  EXPECT_FALSE(d.next().has_value());
}

TEST(ControlFraming, MaxSizeBody) {
  const Bytes big = body(65536, 5);
  FrameDecoder d;
  d.feed(enc(big));
  EXPECT_EQ(d.next(), big);
  EXPECT_FALSE(d.failed());
}

TEST(ControlFraming, ZeroLengthIsStickyError) {
  FrameDecoder d;
  d.feed(Bytes{0, 0, 0, 0});
  EXPECT_FALSE(d.next().has_value());
  EXPECT_EQ(d.error(), FramingError::ZeroLength);
  d.feed(enc(body(5, 1)));  // ignored after failure
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());
}

TEST(ControlFraming, OversizeErrorDetectedFromHeaderAlone) {
  FrameDecoder d;
  d.feed(Bytes{0x01, 0x00, 0x01, 0x00});  // 65537
  EXPECT_FALSE(d.next().has_value());
  EXPECT_EQ(d.error(), FramingError::Oversize);
  FrameDecoder d2;
  d2.feed(Bytes{0xFF, 0xFF, 0xFF, 0xFF});
  d2.next();
  EXPECT_EQ(d2.error(), FramingError::Oversize);
}

TEST(ControlFraming, GoodFramesBeforeBadHeaderAreDelivered) {
  const Bytes a = body(8, 1);
  Bytes s = enc(a);
  s.insert(s.end(), {0, 0, 0, 0});
  FrameDecoder d;
  d.feed(s);
  EXPECT_EQ(d.next(), a);
  EXPECT_FALSE(d.next().has_value());
  EXPECT_EQ(d.error(), FramingError::ZeroLength);
}

TEST(ControlFraming, ManySmallFramesDoNotGrowBuffer) {
  FrameDecoder d;
  for (int i = 0; i < 5000; ++i) {
    d.feed(enc(body(100, static_cast<std::uint8_t>(i))));
    ASSERT_TRUE(d.next().has_value());
  }
  EXPECT_EQ(d.bufferedBytes(), 0u);
}
