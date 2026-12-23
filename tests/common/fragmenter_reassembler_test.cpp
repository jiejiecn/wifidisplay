// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

#include "ed/proto/fragmenter.h"
#include "ed/proto/reassembler.h"

using namespace ed::proto;
using Bytes = std::vector<std::uint8_t>;

namespace {
constexpr std::uint32_t kSession = 0xCAFEBABE;

Bytes randomBytes(std::mt19937& rng, std::size_t n) {
  Bytes b(n);
  for (auto& x : b) x = static_cast<std::uint8_t>(rng());
  return b;
}

std::vector<Bytes> packetize(const Bytes& frame, std::uint32_t frameId, bool key,
                             std::uint32_t session = kSession, std::uint32_t ts = 1234) {
  std::vector<Bytes> out;
  FragmentParams p;
  p.sessionId = session;
  p.frameId = frameId;
  p.keyframe = key;
  p.sendTimestampUs = ts;
  EXPECT_EQ(fragment(frame, p, [&](std::span<const std::uint8_t> pk) { out.emplace_back(pk.begin(), pk.end()); }),
            FragmentError::None);
  return out;
}

Reassembler makeRe(std::size_t inflight = 8, std::size_t maxBytes = 4 * 1024 * 1024) {
  ReassemblerConfig c;
  c.sessionId = kSession;
  c.maxInFlightFrames = inflight;
  c.maxFrameBytes = maxBytes;
  return Reassembler(c);
}

void pushAll(Reassembler& r, const std::vector<Bytes>& pk) {
  for (const auto& p : pk) r.push(p);
}
}  // namespace

TEST(Fragmenter, RejectsEmptyAndHuge) {
  int calls = 0;
  const PacketSink sink = [&](std::span<const std::uint8_t>) { ++calls; };
  EXPECT_EQ(fragment({}, {}, sink), FragmentError::EmptyFrame);
  Bytes huge(kMaxFrameBytes + 1);
  EXPECT_EQ(fragment(huge, {}, sink), FragmentError::FrameTooLarge);
  EXPECT_EQ(calls, 0);
  huge.resize(kMaxFrameBytes);  // exactly 65535 chunks is allowed
  EXPECT_EQ(fragment(huge, {}, sink), FragmentError::None);
  EXPECT_EQ(calls, 65535);
}

TEST(Fragmenter, ChunkingAndFlags) {
  std::mt19937 rng(1);
  const Bytes frame = randomBytes(rng, 3 * 1400 + 7);
  const auto pk = packetize(frame, 9, true);
  ASSERT_EQ(pk.size(), 4u);
  EXPECT_EQ(chunkCountFor(frame.size()), 4u);
  for (std::size_t i = 0; i < pk.size(); ++i) {
    const auto r = parse(pk[i]);
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.header.keyframe());
    EXPECT_EQ(r.header.lastChunk(), i == 3);
    EXPECT_EQ(r.header.chunkIndex, i);
    EXPECT_EQ(r.header.chunkCount, 4);
    EXPECT_EQ(r.header.frameId, 9u);
    EXPECT_EQ(r.header.sessionId, kSession);
    EXPECT_EQ(r.payload.size(), i == 3 ? 7u : 1400u);
  }
  EXPECT_FALSE(parse(packetize(frame, 9, false)[0]).header.keyframe());
}

TEST(Reassembler, RoundTripShuffledWithDuplicates) {
  std::mt19937 rng(42);
  Reassembler re = makeRe();
  std::uint32_t id = 100;
  for (std::size_t size : {std::size_t{1}, std::size_t{1399}, std::size_t{1400}, std::size_t{1401}, std::size_t{2800},
                           std::size_t{200000}, std::size_t{3731}, std::size_t{70000}}) {
    const Bytes frame = randomBytes(rng, size);
    auto pk = packetize(frame, id, size % 2 == 0, kSession, 777 + id);
    // duplicate a few, shuffle everything
    const std::size_t orig = pk.size();
    for (std::size_t i = 0; i < std::min<std::size_t>(3, orig); ++i) pk.push_back(pk[rng() % orig]);
    std::shuffle(pk.begin(), pk.end(), rng);
    std::size_t completed = 0;
    for (const auto& p : pk) {
      const auto res = re.push(p);
      if (res == PushResult::FrameCompleted) ++completed;
    }
    // Duplicates arriving after completion are Stale (frame is done), before completion Duplicate.
    EXPECT_EQ(completed, 1u) << size;
    auto f = re.pop();
    ASSERT_TRUE(f.has_value()) << size;
    EXPECT_EQ(f->frameId, id);
    EXPECT_EQ(f->keyframe, size % 2 == 0);
    EXPECT_EQ(f->sendTimestampUs, 777 + id);
    EXPECT_EQ(f->data, frame) << size;
    EXPECT_FALSE(re.pop().has_value());
    ++id;
  }
  EXPECT_EQ(re.stats().framesDropped, 0u);
  EXPECT_EQ(re.stats().malformedPackets, 0u);
  EXPECT_EQ(re.stats().framesCompleted, 8u);
  EXPECT_FALSE(re.keyframeNeeded());
  EXPECT_EQ(re.inFlightFrames(), 0u);
}

TEST(Reassembler, DuplicateBeforeCompletionIsCounted) {
  std::mt19937 rng(3);
  Reassembler re = makeRe();
  const auto pk = packetize(randomBytes(rng, 3000), 1, false);
  EXPECT_EQ(re.push(pk[0]), PushResult::Accepted);
  EXPECT_EQ(re.push(pk[0]), PushResult::Duplicate);
  EXPECT_EQ(re.push(pk[1]), PushResult::Accepted);
  EXPECT_EQ(re.push(pk[2]), PushResult::FrameCompleted);
  EXPECT_EQ(re.push(pk[2]), PushResult::Stale);
  EXPECT_EQ(re.stats().duplicatePackets, 1u);
  EXPECT_EQ(re.stats().stalePackets, 1u);
  EXPECT_EQ(re.stats().packetsReceived, 5u);
}

TEST(Reassembler, LossDropsOlderFrameAndRequestsKeyframe) {
  std::mt19937 rng(5);
  Reassembler re = makeRe();
  pushAll(re, packetize(randomBytes(rng, 5000), 1, true));
  ASSERT_TRUE(re.pop().has_value());
  EXPECT_FALSE(re.keyframeNeeded());

  auto lossy = packetize(randomBytes(rng, 5000), 2, false);
  lossy.erase(lossy.begin() + 1);  // lose a chunk of frame 2
  pushAll(re, lossy);
  EXPECT_EQ(re.inFlightFrames(), 1u);

  EXPECT_EQ(re.push(packetize(randomBytes(rng, 100), 3, false)[0]), PushResult::FrameCompleted);
  EXPECT_EQ(re.inFlightFrames(), 0u);  // frame 2 discarded
  EXPECT_EQ(re.stats().framesDropped, 1u);
  EXPECT_TRUE(re.keyframeNeeded());
  ASSERT_TRUE(re.pop().has_value());  // frame 3 still delivered
  // late chunk of the dropped frame is stale
  EXPECT_EQ(re.push(lossy[0]), PushResult::Stale);

  pushAll(re, packetize(randomBytes(rng, 100), 4, false));
  EXPECT_TRUE(re.keyframeNeeded());  // P-frame does not clear it
  pushAll(re, packetize(randomBytes(rng, 100), 5, true));
  EXPECT_FALSE(re.keyframeNeeded());
  EXPECT_EQ(re.stats().framesCompleted, 4u);
}

TEST(Reassembler, SkippedFrameIdsCountAsLost) {
  std::mt19937 rng(6);
  Reassembler re = makeRe();
  pushAll(re, packetize(randomBytes(rng, 10), 10, true));
  pushAll(re, packetize(randomBytes(rng, 10), 14, false));  // 11,12,13 never seen
  EXPECT_EQ(re.stats().framesDropped, 3u);
  EXPECT_TRUE(re.keyframeNeeded());
}

TEST(Reassembler, NewerIncompleteFrameSurvivesOlderCompletion) {
  std::mt19937 rng(7);
  Reassembler re = makeRe();
  auto a = packetize(randomBytes(rng, 3000), 1, true);
  auto b = packetize(randomBytes(rng, 3000), 2, false);
  re.push(b[0]);
  pushAll(re, a);  // frame 1 completes while frame 2 is in flight
  EXPECT_EQ(re.inFlightFrames(), 1u);
  EXPECT_EQ(re.stats().framesDropped, 0u);
  re.push(b[1]);
  re.push(b[2]);
  EXPECT_EQ(re.stats().framesCompleted, 2u);
  EXPECT_EQ(re.pop()->frameId, 1u);
  EXPECT_EQ(re.pop()->frameId, 2u);
}

TEST(Reassembler, FrameIdWraparound) {
  std::mt19937 rng(8);
  Reassembler re = makeRe();
  const std::uint32_t ids[] = {0xFFFFFFFEu, 0xFFFFFFFFu, 0u, 1u};
  for (auto id : ids) {
    const Bytes f = randomBytes(rng, 2000);
    pushAll(re, packetize(f, id, id == 0xFFFFFFFEu));
    auto out = re.pop();
    ASSERT_TRUE(out.has_value()) << id;
    EXPECT_EQ(out->frameId, id);
    EXPECT_EQ(out->data, f);
  }
  EXPECT_EQ(re.stats().framesDropped, 0u);
  EXPECT_FALSE(re.keyframeNeeded());
  // An old id after wrap is stale, not "newer".
  EXPECT_EQ(re.push(packetize(randomBytes(rng, 10), 0xFFFFFFFFu, false)[0]), PushResult::Stale);
}

TEST(Reassembler, WrapWithOutOfOrderAndLoss) {
  std::mt19937 rng(9);
  Reassembler re = makeRe();
  pushAll(re, packetize(randomBytes(rng, 10), 0xFFFFFFFFu, true));
  re.pop();
  auto one = packetize(randomBytes(rng, 10), 1, false);  // id 0 missing
  pushAll(re, one);
  EXPECT_EQ(re.stats().framesDropped, 1u);
}

TEST(Reassembler, WrongSessionRejected) {
  std::mt19937 rng(10);
  Reassembler re = makeRe();
  for (const auto& p : packetize(randomBytes(rng, 10), 1, true, kSession + 1))
    EXPECT_EQ(re.push(p), PushResult::WrongSession);
  EXPECT_EQ(re.stats().wrongSession, 1u);
  EXPECT_EQ(re.inFlightFrames(), 0u);
}

TEST(Reassembler, NonVideoIgnoredAndMalformedCounted) {
  Reassembler re = makeRe();
  Bytes pkt(kHeaderSize + 5, 1);
  PacketHeader h;
  h.sessionId = kSession;
  h.type = PacketType::Config;
  writeHeader(h, pkt);
  EXPECT_EQ(re.push(pkt), PushResult::Ignored);
  const Bytes junk(10, 0);
  EXPECT_EQ(re.push(junk), PushResult::Malformed);
  EXPECT_EQ(re.stats().ignoredNonVideo, 1u);
  EXPECT_EQ(re.stats().malformedPackets, 1u);
}

TEST(Reassembler, InconsistentChunkCountDiscardsFrame) {
  std::mt19937 rng(11);
  Reassembler re = makeRe();
  const auto a = packetize(randomBytes(rng, 3000), 1, true);  // 3 chunks
  const auto b = packetize(randomBytes(rng, 5000), 1, true);  // same id, 4 chunks
  EXPECT_EQ(re.push(a[0]), PushResult::Accepted);
  EXPECT_EQ(re.push(b[1]), PushResult::Malformed);
  EXPECT_EQ(re.inFlightFrames(), 0u);
  EXPECT_TRUE(re.keyframeNeeded());
  EXPECT_EQ(re.stats().malformedPackets, 1u);
  // The next good frame reports the discarded id as dropped.
  pushAll(re, packetize(randomBytes(rng, 10), 2, true));
  EXPECT_EQ(re.stats().framesCompleted, 1u);
}

TEST(Reassembler, InFlightLimitIsBounded) {
  std::mt19937 rng(12);
  Reassembler re = makeRe(8);
  for (std::uint32_t id = 1; id <= 100; ++id) {
    re.push(packetize(randomBytes(rng, 3000), id, false)[0]);  // never completes
    EXPECT_LE(re.inFlightFrames(), 8u);
  }
  EXPECT_EQ(re.inFlightFrames(), 8u);
  EXPECT_TRUE(re.keyframeNeeded());
  // Oldest were evicted: id 92..100 remain; a chunk of id 50 is not resurrected.
  const auto old = packetize(randomBytes(rng, 3000), 50, false);
  EXPECT_NE(re.push(old[1]), PushResult::FrameCompleted);
  EXPECT_LE(re.inFlightFrames(), 8u);
}

TEST(Reassembler, MaxFrameBytesEnforced) {
  std::mt19937 rng(13);
  Reassembler re = makeRe(8, 10000);  // 8 chunks max (7*1400+1 <= 10000 < 8*1400+1? 9801 ok, 9 chunks 11201 no)
  EXPECT_EQ(re.push(packetize(randomBytes(rng, 8 * 1400), 1, true)[0]), PushResult::Accepted);
  EXPECT_EQ(re.push(packetize(randomBytes(rng, 9 * 1400), 2, true)[0]), PushResult::Malformed);
  EXPECT_EQ(re.inFlightFrames(), 1u);
  // Fits chunk-count-wise but exceeds the byte limit once complete.
  Reassembler re2 = makeRe(8, 8 * 1400 - 1);
  const auto pk = packetize(randomBytes(rng, 8 * 1400), 1, true);
  PushResult last = PushResult::Accepted;
  for (const auto& p : pk) last = re2.push(p);
  EXPECT_EQ(last, PushResult::Malformed);
  EXPECT_EQ(re2.stats().framesCompleted, 0u);
}

TEST(Reassembler, ResetClearsState) {
  std::mt19937 rng(14);
  Reassembler re = makeRe();
  pushAll(re, packetize(randomBytes(rng, 10), 50, true));
  re.reset();
  EXPECT_EQ(re.stats().framesCompleted, 0u);
  pushAll(re, packetize(randomBytes(rng, 10), 3, true));  // older id accepted after reset
  EXPECT_EQ(re.stats().framesCompleted, 1u);
}

TEST(Reassembler, KeyframeNeededInitiallyUntilFirstKeyframe) {
  std::mt19937 rng(20);
  Reassembler re = makeRe();
  EXPECT_TRUE(re.keyframeNeeded());
  pushAll(re, packetize(randomBytes(rng, 100), 7, false));  // joined mid-stream: P-frame first
  EXPECT_TRUE(re.keyframeNeeded());
  EXPECT_EQ(re.stats().framesDropped, 0u);
  pushAll(re, packetize(randomBytes(rng, 100), 8, true));
  EXPECT_FALSE(re.keyframeNeeded());
  re.reset();
  EXPECT_TRUE(re.keyframeNeeded());
}

TEST(Reassembler, HugeFrameIdJumpIsDiscontinuityNotLoss) {
  std::mt19937 rng(21);
  Reassembler re = makeRe();
  pushAll(re, packetize(randomBytes(rng, 100), 10, true));
  EXPECT_FALSE(re.keyframeNeeded());
  pushAll(re, packetize(randomBytes(rng, 100), 10 + 0x40000000u, false));
  EXPECT_EQ(re.stats().streamDiscontinuities, 1u);
  EXPECT_EQ(re.stats().framesDropped, 0u);
  EXPECT_TRUE(re.keyframeNeeded());
  EXPECT_EQ(re.stats().framesCompleted, 2u);
  // A jump of exactly kMaxLossGap lost frames is still counted as loss.
  pushAll(re, packetize(randomBytes(rng, 100), 10 + 0x40000000u + 1 + kMaxLossGap, true));
  EXPECT_EQ(re.stats().framesDropped, kMaxLossGap);
  EXPECT_EQ(re.stats().streamDiscontinuities, 1u);
  // One more is a discontinuity.
  pushAll(re, packetize(randomBytes(rng, 100), 10 + 0x40000000u + 3 + 2 * kMaxLossGap, true));
  EXPECT_EQ(re.stats().streamDiscontinuities, 2u);
  EXPECT_EQ(re.stats().framesDropped, kMaxLossGap);
}
