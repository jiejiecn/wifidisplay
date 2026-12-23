// SPDX-License-Identifier: GPL-3.0-only
// When the physical displays are put back (docs/02-architecture.md section 3.4).
#include <gtest/gtest.h>

#include "restore_guard.h"

namespace ed::host::mac {
namespace {

constexpr std::uint64_t kSecond = 1'000'000;

PhysicalDisplay display(std::uint32_t id, int width, int height, int x = 0, int y = 0) {
    PhysicalDisplay d;
    d.id = id;
    d.mode = {width, height, width, height, 60};
    d.x = x;
    d.y = y;
    return d;
}

TEST(RestoreGuard, RestoresAChangedModeWithinTheWindowOnly) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900)}, 10 * kSecond);
    EXPECT_TRUE(guard.differing({display(1, 1600, 900)}, 11 * kSecond).empty());
    const auto restores = guard.differing({display(1, 1920, 1080)}, 11 * kSecond);
    ASSERT_EQ(restores.size(), 1u);
    EXPECT_EQ(restores[0].wanted.mode.width, 1600);
    EXPECT_TRUE(restores[0].origin);
    // Afterwards the user's choice stands.
    EXPECT_TRUE(guard.differing({display(1, 1920, 1080)}, 15 * kSecond + 1).empty());
    EXPECT_FALSE(guard.active(15 * kSecond));
}

TEST(RestoreGuard, PositionMirroringAndRefreshRateCount) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900), display(2, 1920, 1080, 1600, 0)}, 0);
    EXPECT_EQ(guard.differing({display(1, 1600, 900), display(2, 1920, 1080, -1920, 0)}, 1).size(), 1u);
    PhysicalDisplay mirror = display(2, 1920, 1080, 0, 0);
    mirror.mirrorOf = 1;
    EXPECT_EQ(guard.differing({display(1, 1600, 900), mirror}, 1).size(), 1u);
    PhysicalDisplay faster = display(1, 1600, 900);
    faster.mode.hz = 75;
    EXPECT_EQ(guard.differing({faster, display(2, 1920, 1080, 1600, 0)}, 1).size(), 1u);
}

TEST(RestoreGuard, ASecondChangeKeepsTheBaselineWhileARestoreIsPending) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900)}, 0);
    guard.begin({display(1, 1920, 1080)}, kSecond);  // macOS has changed it and it is not yet back
    const auto restores = guard.differing({display(1, 1920, 1080)}, 2 * kSecond);
    ASSERT_EQ(restores.size(), 1u);
    EXPECT_EQ(restores[0].wanted.mode.width, 1600);
    EXPECT_TRUE(guard.active(5 * kSecond + 1));  // the window runs from the latest change
}

TEST(RestoreGuard, ANewWindowTakesTheCurrentState) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900)}, 0);
    guard.begin({display(1, 1920, 1080)}, 10 * kSecond);
    EXPECT_TRUE(guard.differing({display(1, 1920, 1080)}, 11 * kSecond).empty());
}

TEST(RestoreGuard, AnUnpluggedDisplayIsNotForcedAndWithoutTheMainOneNoPositionIs) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900), display(2, 1920, 1080, 1600, 0)}, 0);
    EXPECT_TRUE(guard.differing({display(1, 1600, 900)}, 1).empty());
    // The main display is gone: the other has moved to 0,0, which is right.
    EXPECT_TRUE(guard.differing({display(2, 1920, 1080, 0, 0)}, 1).empty());
    const auto restores = guard.differing({display(2, 1280, 720, 0, 0)}, 1);
    ASSERT_EQ(restores.size(), 1u);
    EXPECT_FALSE(restores[0].origin);
    EXPECT_EQ(restores[0].wanted.x, 0);
}

TEST(RestoreGuard, APluggedInDisplayIsLeftAlone) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900)}, 0);
    EXPECT_TRUE(guard.differing({display(1, 1600, 900), display(3, 800, 600, 1600, 0)}, 1).empty());
}

TEST(RestoreGuard, GivesUpAfterAFewRestores) {
    RestoreGuard guard;
    guard.begin({display(1, 1600, 900)}, 0);
    for (int i = 0; i < RestoreGuard::kMaxRestores; ++i) EXPECT_TRUE(guard.allowRestore());
    EXPECT_FALSE(guard.allowRestore());
    guard.begin({display(1, 1600, 900)}, 10 * kSecond);
    EXPECT_TRUE(guard.allowRestore());
}

}  // namespace
}  // namespace ed::host::mac
