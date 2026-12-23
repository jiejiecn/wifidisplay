// SPDX-License-Identifier: GPL-3.0-only
#include "ed/stats/clock_sync.h"

#include <gtest/gtest.h>

using ed::stats::ClockSync;

TEST(ClockSync, EmptyHasNoEstimate) {
    ClockSync c;
    EXPECT_FALSE(c.offsetUs().has_value());
    EXPECT_FALSE(c.networkUs(1000, 1000).has_value());
    c.add(100, 5000, 50);  // t1 < t0: ignored
    EXPECT_FALSE(c.offsetUs().has_value());
}

TEST(ClockSync, OffsetFromMidpoint) {
    ClockSync c;
    c.add(1000, 51100, 1200);  // midpoint 1100
    EXPECT_EQ(c.offsetUs(), 50000);
}

TEST(ClockSync, HostClockBehindLocal) {
    ClockSync c;
    c.add(1000000, 500, 1000200);
    EXPECT_EQ(c.offsetUs(), 500 - 1000100);
    EXPECT_EQ(c.networkUs(1000300, 400), 300u);
}

TEST(ClockSync, MinimumRttSampleWins) {
    ClockSync c;
    c.add(0, 1000, 800);  // offset 600, rtt 800
    c.add(0, 1000, 100);  // offset 950, rtt 100
    c.add(0, 1000, 400);  // offset 800, rtt 400
    EXPECT_EQ(c.offsetUs(), 950);
}

TEST(ClockSync, KeepsOnlyTheLastSixteen) {
    ClockSync c;
    c.add(0, 1000, 2);  // best RTT, offset 999
    for (int i = 0; i < 15; ++i) c.add(0, 2000, 100);
    EXPECT_EQ(c.offsetUs(), 999);
    c.add(0, 2000, 100);  // pushes the first sample out
    EXPECT_EQ(c.offsetUs(), 1950);
    c.reset();
    EXPECT_FALSE(c.offsetUs().has_value());
}

TEST(ClockSync, NetworkSegmentClampsNegative) {
    ClockSync c;
    c.add(0, 0, 0);
    EXPECT_EQ(c.networkUs(5000, 4000), 1000u);
    EXPECT_EQ(c.networkUs(4000, 5000), 0u);
}

TEST(ClockSync, NetworkSegmentHandles32BitWrap) {
    ClockSync c;
    c.add(0, 0, 0);
    // Sent just before the wrap, received just after it.
    EXPECT_EQ(c.networkUs((std::uint64_t{1} << 32) + 500, 0xFFFFFF00u), 500u + 0x100u);
    // Arrival apparently just before a wrapped send time: negative, so 0.
    EXPECT_EQ(c.networkUs(0xFFFFFF00u, 100), 0u);
    // Far beyond 32 bits on the local side.
    EXPECT_EQ(c.networkUs((std::uint64_t{7} << 32) + 2000, 1500), 500u);
}
