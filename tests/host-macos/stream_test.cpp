// SPDX-License-Identifier: GPL-3.0-only
// The pure parts around capture, encoder output and placement.
#include <gtest/gtest.h>

#include <unistd.h>

#include <thread>

#include <CoreVideo/CoreVideo.h>

#include "frame_mailbox.h"
#include "h264_stream.h"
#include "placement.h"

namespace ed::host {
namespace {

TEST(AnnexB, ReplacesLengthsByStartCodes) {
    const std::vector<std::uint8_t> avcc{0, 0, 0, 2, 0x65, 0x11, 0, 0, 0, 1, 0x41};
    std::vector<std::uint8_t> out;
    ASSERT_TRUE(mac::appendAnnexB(avcc, 4, out));
    EXPECT_EQ(out, (std::vector<std::uint8_t>{0, 0, 0, 1, 0x65, 0x11, 0, 0, 0, 1, 0x41}));
    out.clear();
    const std::vector<std::uint8_t> shortPrefix{0, 1, 0x41};
    ASSERT_TRUE(mac::appendAnnexB(shortPrefix, 2, out));
    EXPECT_EQ(out, (std::vector<std::uint8_t>{0, 0, 0, 1, 0x41}));
}

TEST(AnnexB, RefusesLengthsThatDoNotAddUp) {
    std::vector<std::uint8_t> out;
    EXPECT_FALSE(mac::appendAnnexB(std::vector<std::uint8_t>{0, 0, 0, 9, 1}, 4, out));
    EXPECT_FALSE(mac::appendAnnexB(std::vector<std::uint8_t>{0, 0, 0, 0}, 4, out));
    EXPECT_FALSE(mac::appendAnnexB(std::vector<std::uint8_t>{0, 0}, 4, out));
    EXPECT_FALSE(mac::appendAnnexB(std::vector<std::uint8_t>{1}, 0, out));
}

FrameTexture pixels() {
    CVPixelBufferRef buffer = nullptr;
    CVPixelBufferCreate(nullptr, 64, 64, kCVPixelFormatType_32BGRA, nullptr, &buffer);
    FrameTexture texture(buffer);
    CVPixelBufferRelease(buffer);
    return texture;
}

TEST(FrameMailbox, IsEmptyUntilTheFirstPictureThenRepeatsIt) {
    mac::FrameMailbox mailbox;
    const std::uint64_t before = qpcNowUs();
    EXPECT_FALSE(mailbox.take(30));
    EXPECT_GE(qpcNowUs() - before, 25'000u);

    const FrameTexture first = pixels();
    const std::uint64_t captured = qpcNowUs() - 1000;
    mailbox.put(first, captured);
    auto frame = mailbox.take(0);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(frame->changed);
    EXPECT_EQ(frame->captureUs, captured);
    EXPECT_EQ(frame->texture.get(), first.get());

    const std::uint64_t again = qpcNowUs();
    frame = mailbox.take(20);
    ASSERT_TRUE(frame);
    EXPECT_FALSE(frame->changed);
    EXPECT_EQ(frame->texture.get(), first.get());
    EXPECT_GE(frame->captureUs, again + 15'000);  // the time of the call: still current
}

TEST(FrameMailbox, KeepsOnlyTheNewestAndClampsTimesAheadOfNow) {
    mac::FrameMailbox mailbox;
    mailbox.put(pixels(), qpcNowUs());
    const FrameTexture newest = pixels();
    mailbox.put(newest, qpcNowUs() + 10'000'000);
    const auto frame = mailbox.take(0);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->texture.get(), newest.get());
    EXPECT_LE(frame->captureUs, qpcNowUs());
}

TEST(FrameMailbox, WakesOnArrival) {
    mac::FrameMailbox mailbox;
    std::thread producer([&] {
        usleep(30'000);
        mailbox.put(pixels(), qpcNowUs());
    });
    const std::uint64_t before = qpcNowUs();
    const auto frame = mailbox.take(5000);
    producer.join();
    ASSERT_TRUE(frame);
    EXPECT_LT(qpcNowUs() - before, 1'000'000u);
}

TEST(Placement, RightOfThePrimaryTopAlignedUnlessRememberedStillFits) {
    const std::vector<RECT> others{{0, 0, 1600, 900}};
    const RECT first = placeScreen(others, 1920, 1080, std::nullopt);
    EXPECT_EQ(first.left, 1600);
    EXPECT_EQ(first.top, 0);
    const RECT remembered = placeScreen(others, 1920, 1080, POINT{-1920, 0});
    EXPECT_EQ(remembered.left, -1920);
    const RECT covered = placeScreen(others, 1920, 1080, POINT{100, 0});
    EXPECT_EQ(covered.left, 1600);
}

}  // namespace
}  // namespace ed::host
