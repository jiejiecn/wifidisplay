// SPDX-License-Identifier: GPL-3.0-only
// On the real desktop, only with ED_TEST_VDD=1: virtual screens come and go without changing the physical
// displays; a virtual screen is captured, encoded and decoded. The main thread runs the application's run
// loop while the work happens on another, as in the Host.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <thread>
#include <tuple>

#include "decode.h"
#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"
#include "ed/host/mac_permissions.h"
#include "ed/host/virtual_display.h"

namespace ed::host {
namespace {

constexpr std::uint32_t kOwnVendor = 0x4544;

void onWorker(const std::function<void()>& work) {
    std::atomic<bool> done{false};
    std::thread worker([&] {
        @autoreleasepool {
            work();
        }
        done = true;
    });
    while (!done) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
    worker.join();
}

void onMain(void (^block)(void)) { dispatch_sync(dispatch_get_main_queue(), block); }

// id -> mode, position, mirroring of every physical display.
using Monitors = std::map<CGDirectDisplayID, std::tuple<std::size_t, std::size_t, int, int, int, CGDirectDisplayID>>;

struct Displays {
    Monitors physical;
    int own = 0;
};

Displays displays() {
    __block Displays result;
    onMain(^{
        CGDirectDisplayID ids[32];
        std::uint32_t count = 0;
        CGGetOnlineDisplayList(32, ids, &count);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (CGDisplayVendorNumber(ids[i]) == kOwnVendor) {
                ++result.own;
                continue;
            }
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(ids[i]);
            const CGPoint origin = CGDisplayBounds(ids[i]).origin;
            result.physical[ids[i]] = {CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode),
                                       static_cast<int>(CGDisplayModeGetRefreshRate(mode)),
                                       static_cast<int>(origin.x), static_cast<int>(origin.y),
                                       CGDisplayMirrorsDisplay(ids[i])};
            CGDisplayModeRelease(mode);
        }
    });
    return result;
}

std::string describe(const Monitors& monitors) {
    std::string text;
    for (const auto& [id, m] : monitors)
        text += std::to_string(id) + ": " + std::to_string(std::get<0>(m)) + "x" + std::to_string(std::get<1>(m)) +
                "@" + std::to_string(std::get<2>(m)) + " at " + std::to_string(std::get<3>(m)) + "," +
                std::to_string(std::get<4>(m)) + "; ";
    return text;
}

class Live : public testing::Test {
protected:
    void SetUp() override {
        const char* on = std::getenv("ED_TEST_VDD");
        if (!on || std::string(on) != "1") GTEST_SKIP() << "set ED_TEST_VDD=1 to change the desktop";
        if (!virtualDisplaysSupported()) GTEST_SKIP() << "no virtual displays on this system";
        if (CGDisplayIsAsleep(CGMainDisplayID())) GTEST_SKIP() << "the display is asleep: it takes no mode now";
    }
};

TEST_F(Live, TwoScreensComeAndGoAndThePhysicalDisplaysStay) {
    onWorker([] {
        const Displays before = displays();
        ASSERT_EQ(before.own, 0) << "virtual screens are left over from another run";
        std::map<int, POINT> saved;
        VirtualDisplayOptions options;
        options.positionChanged = [&](int slot, POINT p) { saved[slot] = p; };
        auto backend = createCgVirtualBackend(options);
        std::string error;

        std::uint64_t t = qpcNowUs();
        const auto first = backend->add(0, 1920, 1080, 60, &error);
        ASSERT_TRUE(first) << error;
        std::printf("add 0: %llu ms\n", (qpcNowUs() - t) / 1000);
        EXPECT_EQ(first->width, 1920);
        EXPECT_EQ(first->height, 1080);
        EXPECT_EQ(first->refreshHz, 60);
        // The second while the guard of the first is still at work.
        t = qpcNowUs();
        const auto second = backend->add(1, 1280, 720, 75, &error);
        ASSERT_TRUE(second) << error;
        std::printf("add 1: %llu ms\n", (qpcNowUs() - t) / 1000);
        EXPECT_EQ(second->refreshHz, 75);
        EXPECT_NE(second->deviceName, first->deviceName);

        sleep(6);
        Displays now = displays();
        EXPECT_EQ(now.own, 2);
        EXPECT_EQ(now.physical, before.physical) << describe(before.physical) << "\nnow " << describe(now.physical);

        ASSERT_TRUE(backend->setMode(0, 1920, 1080, 75, &error)) << error;
        EXPECT_EQ(backend->find(0)->refreshHz, 75);
        ASSERT_TRUE(backend->setMode(0, 1600, 900, 60, &error)) << error;
        EXPECT_EQ(backend->find(0)->width, 1600);
        EXPECT_EQ(backend->find(1)->width, 1280);

        int virtualMonitors = 0;
        for (const MonitorInfo& m : backend->monitors()) virtualMonitors += m.virtualSlot >= 0;
        EXPECT_EQ(virtualMonitors, 2);

        t = qpcNowUs();
        backend->remove(1);
        std::printf("remove 1: %llu ms\n", (qpcNowUs() - t) / 1000);
        EXPECT_FALSE(backend->find(1));
        EXPECT_TRUE(backend->find(0));
        t = qpcNowUs();
        backend->remove(0);
        std::printf("remove 0: %llu ms\n", (qpcNowUs() - t) / 1000);
        sleep(6);
        now = displays();
        EXPECT_EQ(now.own, 0);
        EXPECT_EQ(now.physical, before.physical) << describe(before.physical) << "\nnow " << describe(now.physical);
        EXPECT_EQ(saved.size(), 2u);
    });
}

// Left red, right blue; `animate` moves a white bar across it 60 times a second.
NSWindow* showOn(CGDirectDisplayID id) {
    __block NSWindow* window = nil;
    onMain(^{
        const CGRect cg = CGDisplayBounds(id);
        const CGFloat mainHeight = CGDisplayBounds(CGMainDisplayID()).size.height;
        window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(cg.origin.x, mainHeight - cg.origin.y - cg.size.height, cg.size.width,
                                           cg.size.height)
                      styleMask:NSWindowStyleMaskBorderless
                        backing:NSBackingStoreBuffered
                          defer:NO];
        window.releasedWhenClosed = NO;
        window.level = NSScreenSaverWindowLevel;
        NSView* view = window.contentView;
        view.wantsLayer = YES;
        view.layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
        const auto half = [&](CGFloat x, CGFloat r, CGFloat b) {
            CALayer* layer = [CALayer layer];
            layer.frame = CGRectMake(x, 0, cg.size.width / 2, cg.size.height);
            CGColorRef color = CGColorCreateSRGB(r, 0, b, 1);
            layer.backgroundColor = color;
            CGColorRelease(color);
            [view.layer addSublayer:layer];
        };
        half(0, 1, 0);
        half(cg.size.width / 2, 0, 1);
        [window orderFrontRegardless];
    });
    return window;
}

std::atomic<int> gTicks{0};

NSTimer* animate(NSWindow* window) {
    __block NSTimer* timer = nil;
    onMain(^{
        CALayer* bar = [CALayer layer];
        bar.frame = CGRectMake(0, 0, 200, 200);
        CGColorRef white = CGColorCreateSRGB(1, 1, 1, 1);
        bar.backgroundColor = white;
        CGColorRelease(white);
        [window.contentView.layer addSublayer:bar];
        __block int step = 0;
        timer = [NSTimer scheduledTimerWithTimeInterval:1.0 / 60
                                                repeats:YES
                                                  block:^(NSTimer*) {
                                                      [CATransaction begin];
                                                      [CATransaction setDisableActions:YES];
                                                      bar.position = CGPointMake(100 + (++step * 17) % 1700, 100);
                                                      ++gTicks;
                                                      [CATransaction commit];
                                                  }];
    });
    return timer;
}

TEST_F(Live, AVirtualScreenIsCapturedEncodedAndDecoded) {
    if (!screenCaptureAllowed()) GTEST_SKIP() << "screen recording is not allowed";
    NSDictionary* session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    if ([session[@"CGSSessionScreenIsLocked"] boolValue]) GTEST_SKIP() << "the screen is locked: no window shows";
    onWorker([] {
        const Displays before = displays();
        ASSERT_EQ(before.own, 0);
        {
            auto backend = createCgVirtualBackend();
            std::string error;
            const auto screen = backend->add(0, 1920, 1080, 60, &error);
            ASSERT_TRUE(screen) << error;
            const auto id = static_cast<CGDirectDisplayID>(std::wcstoul(screen->deviceName.c_str(), nullptr, 10));
            NSWindow* window = showOn(id);

            auto source = createScreenCaptureSource();
            OutputInfo output;
            output.deviceName = screen->deviceName;
            ASSERT_TRUE(source->start(output, &error)) << error;
            auto encoder = createVideoToolboxEncoder();
            EncodeConfig config;
            ASSERT_TRUE(encoder->configure(source->device(), config, &error)) << error;

            // Until the window is in the picture.
            test::Decoder decoder;
            test::Picture picture;
            bool seen = false;
            const std::uint64_t giveUp = qpcNowUs() + 5'000'000;
            while (!seen && qpcNowUs() < giveUp) {
                const auto frame = source->acquire(100);
                if (!frame) continue;
                ASSERT_TRUE(encoder->encode(*frame, [&](EncodedFrame&& out) {
                    ASSERT_TRUE(decoder.decode(out.annexB, picture));
                }));
                if (picture.width == 0) continue;
                // BT.709, video range: red is Y 63 Cr 240, blue is Y 32 Cb 240.
                const test::Yuv left = picture.at(400, 540), right = picture.at(1500, 540);
                seen = std::abs(left.y - 63) < 12 && left.cr > 220 && std::abs(right.y - 32) < 12 && right.cb > 220;
            }
            EXPECT_TRUE(seen) << picture.at(400, 540).y << " " << picture.at(400, 540).cr << " "
                              << picture.at(1500, 540).y << " " << picture.at(1500, 540).cb;
            EXPECT_EQ(picture.width, 1920);
            EXPECT_EQ(picture.height, 1080);
            EXPECT_FALSE(source->lost());

            // Changing pictures: capture to encoded.
            NSTimer* timer = animate(window);
            std::vector<double> latency;
            std::vector<std::vector<std::uint8_t>> recorded;  // decoded afterwards: not to slow the capture
            int failed = 0;
            const std::uint64_t start = qpcNowUs();
            while (qpcNowUs() - start < 4'000'000) {
                const auto frame = source->acquire(20);
                if (!frame || !frame->changed) continue;
                if (!encoder->encode(*frame, [&](EncodedFrame&& out) {
                        latency.push_back(static_cast<double>(out.encodedUs - out.captureUs) / 1000);
                        recorded.push_back(std::move(out.annexB));
                    }))
                    ++failed;
            }
            for (const auto& unit : recorded)
                if (!decoder.decode(unit, picture)) ++failed;
            onMain(^{
                [timer invalidate];
                [window orderOut:nil];
            });
            std::sort(latency.begin(), latency.end());
            EXPECT_GT(latency.size(), 180u);  // 60 a second, with room for a slow start
            std::printf("%d animation steps, %zu changed frames in 4 s, capture to encoded median %.1f ms, p95 %.1f ms\n",
                        gTicks.load(), latency.size(),
                        latency[latency.size() / 2], latency[latency.size() * 95 / 100]);
            EXPECT_LT(latency[latency.size() / 2], 40);
            EXPECT_EQ(failed, 0);

            // The screen goes while it is captured: the last picture stays and the source says so.
            backend->remove(0);
            const std::uint64_t until = qpcNowUs() + 3'000'000;
            while (!source->lost() && qpcNowUs() < until) source->acquire(100);
            EXPECT_TRUE(source->lost());
            EXPECT_TRUE(source->acquire(0));
        }
        sleep(1);
        const Displays after = displays();
        EXPECT_EQ(after.own, 0);
        EXPECT_EQ(after.physical, before.physical) << describe(before.physical) << "\nnow " << describe(after.physical);
    });
}

}  // namespace
}  // namespace ed::host

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    }
    return RUN_ALL_TESTS();
}
