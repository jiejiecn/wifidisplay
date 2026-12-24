// SPDX-License-Identifier: GPL-3.0-only
// 在线屏幕提示: readiness, the order of the rows and the time functions of their animations (screen_order.h).
#include <gtest/gtest.h>

#include <vector>

#include "screen_order.h"

namespace ed::host {
namespace {

ScreenInfo screen(int id, ScreenState state = ScreenState::Disconnected, bool ready = false) {
  ScreenInfo s;
  s.id = id;
  s.state = state;
  s.ready = ready;
  return s;
}

std::vector<bool> readiness(const std::vector<ScreenInfo>& screens) {
  std::vector<bool> out;
  for (const auto& s : screens) out.push_back(s.ready);
  return out;
}

TEST(ScreenReady, SeenSavedAndIdle) {
  std::vector<ScreenInfo> list{screen(1), screen(2), screen(3, ScreenState::Connecting), screen(4)};
  list[3].needsPairing = true;
  markReady(list, {1, 3, 4}, 1, 2);
  // 2 is not seen, 3 is being connected to, 4 has to be paired again.
  EXPECT_EQ(readiness(list), (std::vector<bool>{true, false, false, false}));
  markReady(list, {}, 1, 2);
  EXPECT_EQ(readiness(list), (std::vector<bool>{false, false, false, false}));
}

TEST(ScreenReady, NoneAtTheConnectionLimit) {
  std::vector<ScreenInfo> list{screen(1), screen(2, ScreenState::Connected)};
  markReady(list, {1}, 1, 2);
  EXPECT_TRUE(list[0].ready);
  // The other connection may be one that is not in the list (not saved yet).
  markReady(list, {1}, 2, 2);
  EXPECT_FALSE(list[0].ready);
}

TEST(ScreenReady, OnlyWhileDisconnected) {
  EXPECT_TRUE(canConnect(screen(1, ScreenState::Disconnected, true)));
  EXPECT_FALSE(canConnect(screen(1, ScreenState::Connected, true)));
  EXPECT_FALSE(canConnect(screen(1)));
}

TEST(ScreenOrder, ReadyThenInUseThenTheRestAsSaved) {
  const std::vector<ScreenInfo> list{screen(1),
                                     screen(2, ScreenState::Reconnecting),
                                     screen(3, ScreenState::Disconnected, true),
                                     screen(4, ScreenState::Connected),
                                     screen(5),
                                     screen(6, ScreenState::Disconnected, true),
                                     screen(7, ScreenState::Connecting)};
  EXPECT_EQ(screenOrder(list), (std::vector<int>{3, 6, 2, 4, 7, 1, 5}));
  EXPECT_TRUE(screenOrder({}).empty());
}

TEST(ScreenOrder, HeldRowsStayNewOnesFollowRemovedOnesGo) {
  const std::vector<ScreenInfo> list{screen(1), screen(3, ScreenState::Disconnected, true), screen(4),
                                     screen(5, ScreenState::Disconnected, true)};
  EXPECT_EQ(keptOrder({3, 2, 1}, list), (std::vector<int>{3, 1, 4, 5}));
  EXPECT_EQ(keptOrder({1, 3, 4, 5}, list), (std::vector<int>{1, 3, 4, 5}));
}

TEST(ScreenOrder, OnlyAChangeOfPlacesCounts) {
  EXPECT_FALSE(reordered({}, {1, 2}));
  EXPECT_FALSE(reordered({1, 2, 3}, {1, 3}));
  EXPECT_FALSE(reordered({1, 2}, {3, 1, 2}));
  EXPECT_TRUE(reordered({1, 2}, {2, 1}));
  EXPECT_TRUE(reordered({1, 2, 3}, {3, 1}));
}

TEST(ScreenOrder, TheScreensFollowTheIds) {
  const auto out = inOrder({screen(1), screen(2)}, {2, 1});
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].id, 2);
  EXPECT_EQ(out[1].id, 1);
}

TEST(ScreenMotion, TheSlideStartsFastAndEndsInPlace) {
  EXPECT_EQ(slideProgress(0), 0.0f);
  EXPECT_GT(slideProgress(kSlideSeconds / 2), 0.5f);
  EXPECT_LT(slideProgress(kSlideSeconds / 2), 1.0f);
  EXPECT_EQ(slideProgress(kSlideSeconds), 1.0f);
  EXPECT_EQ(slideProgress(10), 1.0f);
  float last = 0;
  for (int i = 1; i <= 20; ++i) {
    const float now = slideProgress(kSlideSeconds * i / 20);
    EXPECT_GT(now, last);
    last = now;
  }
}

TEST(ScreenMotion, ThePingSpreadsThreeTimesAndEnds) {
  for (int round = 0; round < 3; ++round) {
    const auto start = pingAt(round * 1.6 + 1e-6);
    ASSERT_TRUE(start.has_value()) << round;
    EXPECT_NEAR(start->scale, 1.0f, 0.001f);
    EXPECT_NEAR(start->opacity, 0.8f, 0.001f);
    const auto end = pingAt(round * 1.6 + 1.5999);
    ASSERT_TRUE(end.has_value()) << round;
    EXPECT_NEAR(end->scale, 2.4f, 0.001f);
    EXPECT_NEAR(end->opacity, 0.0f, 0.001f);
  }
  EXPECT_FALSE(pingAt(4.8001).has_value());
  EXPECT_FALSE(pingAt(-0.1).has_value());
}

}  // namespace
}  // namespace ed::host
