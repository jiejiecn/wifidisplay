// SPDX-License-Identifier: GPL-3.0-only
#include "ed/crypto/pairing_code.h"

#include <gtest/gtest.h>

#include <thread>
#include <vector>

#include "crypto_test_util.h"

using namespace ed::crypto;
using namespace std::chrono_literals;
using State = PairingGate::State;

namespace {

struct Fixture : testing::Test {
    std::chrono::steady_clock::time_point time{std::chrono::hours(1000)};
    PairingCode codes{ed::test::seededRandom(1), [this] { return time; }};
    void SetUp() override { codes.setOpen(true); }
};

// A RandomFn that returns the given 32 bit values in order.
RandomFn values(std::vector<std::uint32_t> list) {
    return [list, i = std::size_t{0}](std::span<std::uint8_t> out) mutable {
        const std::uint32_t v = list[std::min(i++, list.size() - 1)];
        for (std::size_t k = 0; k < out.size(); ++k)
            out[k] = static_cast<std::uint8_t>(v >> (8 * k));
        return true;
    };
}

}  // namespace

TEST_F(Fixture, SixDigitsAndExpiry) {
    const auto first = codes.code();
    ASSERT_EQ(first.size(), 6u);
    EXPECT_EQ(first.find_first_not_of("0123456789"), std::string::npos);
    EXPECT_EQ(codes.remaining(), 120s);
    time += 119s;
    EXPECT_EQ(codes.code(), first);
    time += 1s;
    EXPECT_NE(codes.code(), first);
    EXPECT_EQ(codes.remaining(), 120s);
}

TEST(PairingCodeDraw, RejectionSampling) {
    // 4294000000 and above would favour small codes and are drawn again.
    PairingCode a(values({0xFFFFFFFF, 4294000000u, 4293999999u}));
    EXPECT_EQ(a.code(), "999999");
    PairingCode b(values({7}));
    EXPECT_EQ(b.code(), "000007");
    PairingCode stuck(values({0xFFFFFFFF}));
    EXPECT_EQ(stuck.code(), "");
    stuck.setOpen(true);
    EXPECT_EQ(stuck.takeAttempt().state, State::Closed);
}

TEST_F(Fixture, ClosedUntilOpened) {
    codes.setOpen(false);
    EXPECT_EQ(codes.takeAttempt().state, State::Closed);
    codes.setOpen(true);
    EXPECT_EQ(codes.takeAttempt().state, State::Open);
}

TEST_F(Fixture, FiveAttemptsThenNewCodeAndLock) {
    const auto first = codes.code();
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(codes.attemptsLeft(), 5 - i);
        const auto a = codes.takeAttempt();
        ASSERT_EQ(a.state, State::Open);
        EXPECT_EQ(a.code, first);
    }
    EXPECT_NE(codes.code(), first);
    EXPECT_EQ(codes.takeAttempt().state, State::Locked);
    EXPECT_EQ(codes.lockRemaining(), 60s);
    // Neither a manual new code nor reopening lifts the lock.
    codes.newCode();
    codes.setOpen(false);
    codes.setOpen(true);
    EXPECT_EQ(codes.takeAttempt().state, State::Locked);
    time += 59s;
    EXPECT_EQ(codes.takeAttempt().state, State::Locked);
    time += 1s;
    EXPECT_EQ(codes.lockRemaining(), 0s);
    EXPECT_EQ(codes.takeAttempt().state, State::Open);
    EXPECT_EQ(codes.attemptsLeft(), 4);
}

TEST_F(Fixture, SuccessClearsAttemptsAndItsLock) {
    for (int i = 0; i < 5; ++i) codes.takeAttempt();
    codes.succeeded();  // the 5th attempt had the right code
    EXPECT_EQ(codes.attemptsLeft(), 5);
    EXPECT_EQ(codes.takeAttempt().state, State::Open);
}

TEST_F(Fixture, ThreadSafeCountsExactly) {
    std::atomic<int> open{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 100; ++i)
                if (codes.takeAttempt().state == State::Open) ++open;
        });
    for (auto& t : threads) t.join();
    EXPECT_EQ(open, 5);
}
