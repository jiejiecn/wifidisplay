// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include "ed/stats/stats.h"

using namespace ed::stats;

TEST(Jitter, MatchesHandComputedRfc3550Sequence) {
  // send:    0     20000  40000  60000
  // arrival: 1000  22000  40500  63000
  // D1 = 21000-20000 = 1000  -> J = 1000/16                 = 62.5
  // D2 = 18500-20000 = -1500 -> J = 62.5 + (1500-62.5)/16   = 152.34375
  // D3 = 22500-20000 = 2500  -> J = 152.34375 + (2500-152.34375)/16 = 299.072265625
  JitterEstimator j;
  j.update(0, 1000);
  EXPECT_DOUBLE_EQ(j.jitterUs(), 0.0);
  j.update(20000, 22000);
  EXPECT_DOUBLE_EQ(j.jitterUs(), 62.5);
  j.update(40000, 40500);
  EXPECT_DOUBLE_EQ(j.jitterUs(), 152.34375);
  j.update(60000, 63000);
  EXPECT_DOUBLE_EQ(j.jitterUs(), 299.072265625);
  EXPECT_EQ(j.samples(), 4u);
}

TEST(Jitter, ConstantTransitGivesZeroAndHandlesTimestampWrap) {
  JitterEstimator j;
  std::uint32_t send = 0xFFFFFF00u;
  std::int64_t arr = 5000000;
  for (int i = 0; i < 50; ++i) {
    j.update(send, arr);
    send += 33333;  // wraps through 2^32
    arr += 33333;
  }
  EXPECT_DOUBLE_EQ(j.jitterUs(), 0.0);
  j.reset();
  EXPECT_EQ(j.samples(), 0u);
}

TEST(BitrateMeter, WindowedBitsPerSecond) {
  BitrateMeter m(1'000'000);
  for (int i = 0; i < 10; ++i) m.addBytes(i * 100'000, 12'500);  // 12.5 kB / 100 ms
  // at t=900ms window covers all 10 samples (t > -100000): 125000 bytes = 1 Mbit in 1 s
  EXPECT_DOUBLE_EQ(m.bitsPerSecond(900'000), 1'000'000.0);
  // at t=1'000'000 the sample at t=0 falls out (t <= now - window)
  EXPECT_DOUBLE_EQ(m.bitsPerSecond(1'000'000), 9 * 12'500 * 8.0);
  EXPECT_DOUBLE_EQ(m.bitsPerSecond(5'000'000), 0.0);
}

TEST(BitrateMeter, CustomWindow) {
  BitrateMeter m(500'000);
  m.addBytes(0, 1000);
  EXPECT_DOUBLE_EQ(m.bitsPerSecond(100'000), 1000 * 8 * 2.0);
}

TEST(FpsMeter, CountsFramesInWindow) {
  FpsMeter f(1'000'000);
  for (int i = 0; i < 30; ++i) f.tick(i * 33'333);
  EXPECT_DOUBLE_EQ(f.fps(999'990), 30.0);
  EXPECT_DOUBLE_EQ(f.fps(1'000'000 + 33'333 * 5 / 2), 27.0);  // first 3 ticks aged out
  EXPECT_DOUBLE_EQ(f.fps(10'000'000), 0.0);
}

TEST(LossTracker, RateOverWindow) {
  LossTracker l(1'000'000);
  EXPECT_DOUBLE_EQ(l.lossRate(0), 0.0);
  l.add(0, 90, 10);
  l.add(500'000, 90, 10);
  EXPECT_DOUBLE_EQ(l.lossRate(600'000), 0.1);
  EXPECT_DOUBLE_EQ(l.lossRate(1'200'000), 0.1);  // first sample aged out, second remains
  EXPECT_DOUBLE_EQ(l.lossRate(2'000'000), 0.0);
  EXPECT_EQ(l.totalReceived(), 180u);
  EXPECT_EQ(l.totalLost(), 20u);
}

TEST(LatencyWindow, MedianAndP95) {
  LatencyWindow w(10'000'000);
  EXPECT_DOUBLE_EQ(w.medianUs(0), 0.0);
  for (int i = 1; i <= 100; ++i) w.add(i, i * 1000.0);  // 1..100 ms
  EXPECT_EQ(w.count(100), 100u);
  EXPECT_DOUBLE_EQ(w.medianUs(100), 50'500.0);  // mean of 50 and 51
  EXPECT_DOUBLE_EQ(w.p95Us(100), 95'000.0);     // nearest rank: 95th
  LatencyWindow o(1'000'000);
  o.add(0, 30.0);
  o.add(1, 10.0);
  o.add(2, 20.0);
  EXPECT_DOUBLE_EQ(o.medianUs(3), 20.0);
  EXPECT_DOUBLE_EQ(o.p95Us(3), 30.0);
  EXPECT_EQ(o.count(1'000'001), 1u);  // only the sample at t=2 is left
  EXPECT_DOUBLE_EQ(o.medianUs(1'000'001), 20.0);
}
