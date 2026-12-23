// SPDX-License-Identifier: GPL-3.0-only
// The VideoToolbox encoder on pictures made in memory.
#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <functional>

#include "decode.h"
#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "test_hooks.h"

namespace ed::host {
namespace {

using codec::EncoderKind;

// An NV12 buffer; `luma` gives Y, chroma is grey.
FrameTexture picture(int width, int height, const std::function<int(int, int)>& luma) {
    CVPixelBufferRef buffer = nullptr;
    NSDictionary* attributes = @{(__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{}};
    CVPixelBufferCreate(nullptr, static_cast<std::size_t>(width), static_cast<std::size_t>(height),
                        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, (__bridge CFDictionaryRef)attributes, &buffer);
    CVPixelBufferLockBaseAddress(buffer, 0);
    for (std::size_t p = 0; p < 2; ++p) {
        auto* base = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, p));
        const std::size_t stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, p);
        for (std::size_t y = 0; y < CVPixelBufferGetHeightOfPlane(buffer, p); ++y)
            for (std::size_t x = 0; x < static_cast<std::size_t>(width); ++x)
                base[y * stride + x] =
                    p ? 128 : static_cast<std::uint8_t>(luma(static_cast<int>(x), static_cast<int>(y)));
    }
    CVPixelBufferUnlockBaseAddress(buffer, 0);
    FrameTexture texture(buffer);
    CVPixelBufferRelease(buffer);
    return texture;
}

FrameTexture noise(int n) {
    return picture(1280, 720, [n](int x, int y) {
        return 16 + static_cast<int>((static_cast<unsigned>((x / 16 + n * 3) * 7919 + (y / 16) * 104729)) % 200);
    });
}

CapturedFrame frameOf(const FrameTexture& texture) { return {texture, qpcNowUs(), true}; }

std::vector<EncodedFrame> encodeOne(IEncoder& encoder, const CapturedFrame& frame, bool* ok = nullptr) {
    std::vector<EncodedFrame> out;
    const bool encoded = encoder.encode(frame, [&](EncodedFrame&& f) { out.push_back(std::move(f)); });
    if (ok) *ok = encoded;
    else EXPECT_TRUE(encoded);
    return out;
}

std::vector<int> nalTypes(const EncodedFrame& frame) {
    std::vector<int> types;
    for (const NalUnit& unit : splitAnnexB(frame.annexB)) types.push_back(unit.type);
    return types;
}

class Encoder : public ::testing::TestWithParam<EncoderKind> {
protected:
    bool open(int width = 1280, int height = 720, int kbps = 5000, int fps = 60) {
        EncodeConfig config;
        config.encoder = GetParam();
        config.width = width;
        config.height = height;
        config.kbps = kbps;
        config.fps = fps;
        std::string error;
        const bool opened = encoder->configure(nullptr, config, &error);
        EXPECT_TRUE(opened) << error;
        return opened;
    }
    std::unique_ptr<IEncoder> encoder = createVideoToolboxEncoder();
};

TEST_P(Encoder, DeliversBeforeItReturnsWithParameterSetsBeforeEveryIdr) {
    ASSERT_TRUE(open());
    test::Decoder decoder;
    for (int i = 0; i < 6; ++i) {
        if (i == 3) encoder->requestIdr();
        const CapturedFrame frame = frameOf(noise(i));
        const auto out = encodeOne(*encoder, frame);
        ASSERT_EQ(out.size(), 1u) << i;
        EXPECT_EQ(out[0].captureUs, frame.captureUs);
        EXPECT_GE(out[0].encodedUs, out[0].captureUs);
        const bool idr = i == 0 || i == 3;
        EXPECT_EQ(out[0].keyframe, idr) << i;
        const auto types = nalTypes(out[0]);
        if (idr) {
            ASSERT_GE(types.size(), 3u);
            EXPECT_EQ(types[0], 7);
            EXPECT_EQ(types[1], 8);
            EXPECT_EQ(std::count(types.begin(), types.end(), 5) > 0, true);  // SEI may stand before it
        }
        test::Picture decoded;
        ASSERT_TRUE(decoder.decode(out[0].annexB, decoded)) << i;
        EXPECT_EQ(decoded.width, 1280);
        EXPECT_EQ(decoded.height, 720);
    }
}

TEST_P(Encoder, ProfileIsHighOrMain) {
    ASSERT_TRUE(open());
    const auto out = encodeOne(*encoder, frameOf(noise(0)));
    ASSERT_EQ(out.size(), 1u);
    for (const NalUnit& unit : splitAnnexB(out[0].annexB)) {
        if (unit.type != 7) continue;
        std::size_t at = unit.offset;
        while (out[0].annexB[at] == 0) ++at;
        const int profile = out[0].annexB[at + 2];
        EXPECT_TRUE(profile == 100 || profile == 77) << profile;
        return;
    }
    FAIL() << "no SPS";
}

TEST_P(Encoder, AnotherShapeIsScaledWithBlackBars) {
    ASSERT_TRUE(open(1280, 720));
    const FrameTexture white = picture(640, 512, [](int, int) { return 235; });  // 5:4 -> 900x720, bars 190 wide
    const auto out = encodeOne(*encoder, frameOf(white));
    ASSERT_EQ(out.size(), 1u);
    test::Decoder decoder;
    test::Picture decoded;
    ASSERT_TRUE(decoder.decode(out[0].annexB, decoded));
    for (const int x : {40, 1240}) {
        EXPECT_NEAR(decoded.at(x, 360).y, 16, 4) << x;
        EXPECT_NEAR(decoded.at(x, 360).cb, 128, 4) << x;
        EXPECT_NEAR(decoded.at(x, 360).cr, 128, 4) << x;
    }
    EXPECT_NEAR(decoded.at(640, 360).y, 235, 6);
    EXPECT_NEAR(decoded.at(240, 360).y, 235, 8);
    EXPECT_NEAR(decoded.at(640, 8).y, 235, 8);
}

TEST_P(Encoder, FollowsTheBitRateWhileRunning) {
    ASSERT_TRUE(open(1280, 720, 8000));
    std::vector<FrameTexture> pictures;
    for (int i = 0; i < 8; ++i) pictures.push_back(noise(i));
    const auto run = [&](int frames) {
        std::size_t bytes = 0;
        for (int i = 0; i < frames; ++i) {
            const std::uint64_t start = qpcNowUs();
            for (const EncodedFrame& f : encodeOne(*encoder, frameOf(pictures[static_cast<std::size_t>(i) % 8])))
                bytes += f.annexB.size();
            while (qpcNowUs() < start + 16'667) usleep(500);
        }
        return bytes;
    };
    const std::size_t high = run(90);
    std::printf("8000 kbps: %zu bytes in 1.5 s\n", high);
    EXPECT_FALSE(encoder->setBitrate(50));
    EXPECT_FALSE(encoder->setBitrate(500'000));
    ASSERT_TRUE(encoder->setBitrate(2000));
    run(30);  // to settle
    const std::size_t low = run(90);
    std::printf("2000 kbps: %zu bytes in 1.5 s\n", low);
    EXPECT_LT(low * 2, high) << high << " then " << low;
    // 1.5 s at 2000 kbps, with room for the rate control's slack.
    EXPECT_LT(low, 2000u * 1000 / 8 * 3 / 2 * 2) << low;  // the software encoder overshoots most
}

INSTANTIATE_TEST_SUITE_P(Kinds, Encoder, ::testing::Values(EncoderKind::Auto, EncoderKind::Software),
                         [](const auto& info) { return std::string(codec::toId(info.param)); });

TEST(EncoderSelection, FailureFallsBackToTheNextOneWithAnIdr) {
    auto encoder = createVideoToolboxEncoder();
    EXPECT_EQ(encoder->active(), EncoderKind::Auto);
    std::string error;
    ASSERT_TRUE(encoder->configure(nullptr, {}, &error)) << error;
    const EncoderKind first = encoder->active();
    encodeOne(*encoder, frameOf(noise(0)));
    testing::failNextEncode(*encoder);
    const auto out = encodeOne(*encoder, frameOf(noise(1)));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(out[0].keyframe);
    EXPECT_EQ(encoder->active(), EncoderKind::Software) << codec::toId(first);
}

TEST(EncoderSelection, SoftwareIsUsedWhenAsked) {
    auto encoder = createVideoToolboxEncoder();
    EncodeConfig config;
    config.encoder = EncoderKind::Software;
    std::string error;
    ASSERT_TRUE(encoder->configure(nullptr, config, &error)) << error;
    EXPECT_EQ(encoder->active(), EncoderKind::Software);
}

TEST(EncoderSelection, RefusesWhatItCannotEncode) {
    auto encoder = createVideoToolboxEncoder();
    std::string error;
    for (const auto& change : std::initializer_list<std::function<void(EncodeConfig&)>>{
             [](EncodeConfig& c) { c.width = 1281; }, [](EncodeConfig& c) { c.height = 0; },
             [](EncodeConfig& c) { c.fps = 0; }, [](EncodeConfig& c) { c.kbps = 1; }}) {
        EncodeConfig config;
        change(config);
        error.clear();
        EXPECT_FALSE(encoder->configure(nullptr, config, &error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(encoder->active(), EncoderKind::Auto);
        bool ok = true;
        encodeOne(*encoder, frameOf(noise(0)), &ok);
        EXPECT_FALSE(ok);
    }
}

// One keyframe by itself after 10 s, however many frames that is.
TEST(EncoderKeyframes, OneEveryTenSeconds) {
    auto encoder = createVideoToolboxEncoder();
    EncodeConfig config;
    config.width = 640;
    config.height = 360;
    std::string error;
    ASSERT_TRUE(encoder->configure(nullptr, config, &error)) << error;
    const FrameTexture still = picture(640, 360, [](int x, int) { return 16 + x % 200; });
    std::vector<std::uint64_t> keyframes;
    const std::uint64_t start = qpcNowUs();
    while (qpcNowUs() - start < 10'500'000) {
        for (const EncodedFrame& f : encodeOne(*encoder, frameOf(still)))
            if (f.keyframe) keyframes.push_back(f.encodedUs - start);
        usleep(100'000);
    }
    ASSERT_EQ(keyframes.size(), 2u);
    EXPECT_NEAR(static_cast<double>(keyframes[1] - keyframes[0]), 10'000'000, 300'000);
}

}  // namespace
}  // namespace ed::host
