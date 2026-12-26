// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-host-probe (macOS): developer tool for ed_host_core. Capture and encode run on a worker thread while
// the main thread runs the application's run loop, as in the Host.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "ed/host/clock.h"
#include "ed/host/encoder.h"
#include "ed/host/frame_source.h"
#include "ed/host/gpu.h"
#include "ed/host/mac_permissions.h"
#include "ed/host/virtual_display.h"
#include "test_hooks.h"

namespace {

using namespace ed;

struct Options {
    bool list = false;
    std::string record;
    int seconds = 5;
    int fps = codec::kDefaultFps;
    int kbps = codec::kDefaultKbps;
    int width = 1920;
    int height = 1080;
    std::string encoder = "auto";
    int output = -1;
    int idrEveryMs = 0;
    int bitrateStep = 0;
    int virtualWidth = 0, virtualHeight = 0;  // --virtual: capture a virtual screen of this size
    bool virtualBoth = false;
    bool animate = false;
    std::optional<bool> lowLatency;
    bool completeFrames = false;
};

int usage() {
    std::fputs("wifidisplay-host-probe --list\n"
               "wifidisplay-host-probe --record <out.h264> [--seconds N] [--fps F] [--kbps K] [--size WxH]\n"
               "              [--encoder auto|mft|software] [--output <index>] [--idr-every-ms N]\n"
               "              [--bitrate-step <kbps, applied halfway>] [--low-latency on|off]\n"
               "              [--complete-frames on] [--animate on]\n"
               "wifidisplay-host-probe --virtual <WxH> [--record <out.h264>] [record options]\n"
               "wifidisplay-host-probe --virtual-both [--virtual <WxH>] [record options]\n"
               "              adds the virtual screen(s), captures the first and removes them again.\n"
               "              --animate shows changing pictures on the captured virtual screen only.\n",
               stderr);
    return 2;
}

std::optional<Options> parse(int argc, const char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--list") {
            o.list = true;
            continue;
        }
        if (a == "--virtual-both") {
            o.virtualBoth = true;
            continue;
        }
        if (i + 1 >= argc) return std::nullopt;
        const char* v = argv[++i];
        if (a == "--record") o.record = v;
        else if (a == "--seconds") o.seconds = std::atoi(v);
        else if (a == "--fps") o.fps = std::atoi(v);
        else if (a == "--kbps") o.kbps = std::atoi(v);
        else if (a == "--encoder") o.encoder = v;
        else if (a == "--output") o.output = std::atoi(v);
        else if (a == "--idr-every-ms") o.idrEveryMs = std::atoi(v);
        else if (a == "--bitrate-step") o.bitrateStep = std::atoi(v);
        else if (a == "--low-latency") o.lowLatency = std::string_view(v) == "on";
        else if (a == "--complete-frames") o.completeFrames = std::string_view(v) == "on";
        else if (a == "--animate") o.animate = std::string_view(v) == "on";
        else if (a == "--size") {
            if (std::sscanf(v, "%dx%d", &o.width, &o.height) != 2) return std::nullopt;
        } else if (a == "--virtual") {
            if (std::sscanf(v, "%dx%d", &o.virtualWidth, &o.virtualHeight) != 2) return std::nullopt;
        } else
            return std::nullopt;
    }
    if (o.virtualBoth && o.virtualWidth == 0) {
        o.virtualWidth = 1920;
        o.virtualHeight = 1080;
    }
    if (!o.list && o.record.empty() && o.virtualWidth == 0) return std::nullopt;
    if (o.seconds < 1 || o.fps < 1 || o.fps > 240) return std::nullopt;
    return o;
}

std::string utf8(const std::wstring& text) {
    NSString* s = [[NSString alloc] initWithBytes:text.data()
                                           length:text.size() * sizeof(wchar_t)
                                         encoding:NSUTF32LittleEndianStringEncoding];
    return s.UTF8String;
}

void list() {
    std::printf("GPUs:\n");
    for (const host::GpuInfo& g : host::enumerateGpus())
        std::printf("  %s  H.264 hardware encoder: %s\n", utf8(g.name).c_str(), g.h264Encoder ? "yes" : "no");
    std::printf("Outputs:\n");
    const auto outputs = host::enumerateOutputs();
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const auto& o = outputs[i];
        std::printf("  [%zu] %s  %dx%d at (%d,%d)%s\n", i, utf8(o.deviceName).c_str(), o.rect.right - o.rect.left,
                    o.rect.bottom - o.rect.top, o.rect.left, o.rect.top, o.primary ? "  primary" : "");
    }
    std::printf("Screen recording allowed: %s\nVirtual displays supported: %s\n",
                host::screenCaptureAllowed() ? "yes" : "no", host::virtualDisplaysSupported() ? "yes" : "no");
}

// A borderless window over the display that shows another noisy picture 60 times a second.
NSWindow* animateOn(CGDirectDisplayID id) {
    __block NSWindow* window = nil;
    dispatch_sync(dispatch_get_main_queue(), ^{
        const CGRect cg = CGDisplayBounds(id);
        // AppKit counts from the bottom of the main display.
        const CGFloat mainHeight = CGDisplayBounds(CGMainDisplayID()).size.height;
        const NSRect frame = NSMakeRect(cg.origin.x, mainHeight - cg.origin.y - cg.size.height, cg.size.width,
                                        cg.size.height);
        window = [[NSWindow alloc] initWithContentRect:frame
                                             styleMask:NSWindowStyleMaskBorderless
                                               backing:NSBackingStoreBuffered
                                                 defer:NO];
        window.releasedWhenClosed = NO;
        window.level = NSScreenSaverWindowLevel;
        window.contentView.wantsLayer = YES;
        const std::size_t w = 480, h = 270;
        NSMutableArray* images = [NSMutableArray array];
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        for (int n = 0; n < 16; ++n) {
            std::vector<std::uint32_t> pixels(w * h);
            // Blocks that move from picture to picture, with some grain.
            for (std::size_t y = 0; y < h; ++y)
                for (std::size_t x = 0; x < w; ++x) {
                    const std::size_t bx = (x + static_cast<std::size_t>(n) * 7) / 24, by = y / 24;
                    pixels[y * w + x] = static_cast<std::uint32_t>((bx * 73 + by * 151) * 0x010307 + arc4random_uniform(8) * 0x010101);
                }
            CGContextRef context = CGBitmapContextCreate(pixels.data(), w, h, 8, w * 4, space,
                                                         static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast));
            [images addObject:CFBridgingRelease(CGBitmapContextCreateImage(context))];
            CGContextRelease(context);
        }
        CGColorSpaceRelease(space);
        CALayer* layer = window.contentView.layer;
        layer.contents = images[0];
        __block NSUInteger index = 0;
        [NSTimer scheduledTimerWithTimeInterval:1.0 / 60
                                        repeats:YES
                                          block:^(NSTimer* timer) {
                                              if (!window.visible) {
                                                  [timer invalidate];
                                                  return;
                                              }
                                              [CATransaction begin];
                                              [CATransaction setDisableActions:YES];
                                              layer.contents = images[++index % images.count];
                                              [CATransaction commit];
                                          }];
        [window orderFrontRegardless];
    });
    return window;
}

std::uint64_t processCpuUs() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto us = [](const timeval& t) {
        return static_cast<std::uint64_t>(t.tv_sec) * 1'000'000 + static_cast<std::uint64_t>(t.tv_usec);
    };
    return us(usage.ru_utime) + us(usage.ru_stime);
}

void percentiles(const char* name, std::vector<double>& values) {
    if (values.empty()) return;
    std::sort(values.begin(), values.end());
    std::printf("  %-28s median %6.1f ms  p95 %6.1f ms  max %6.1f ms (n=%zu)\n", name, values[values.size() / 2],
                values[values.size() * 95 / 100], values.back(), values.size());
}

int record(const Options& o, const host::OutputInfo& output) {
    std::string error;
    auto source = host::createScreenCaptureSource();
    if (!source->start(output, &error)) {
        std::fprintf(stderr, "capture: %s\n", error.c_str());
        return 1;
    }
    auto encoder = host::createVideoToolboxEncoder();
    if (o.lowLatency) host::testing::setLowLatency(*encoder, *o.lowLatency);
    host::testing::setCompleteFrames(*encoder, o.completeFrames);
    const host::EncodeConfig config{codec::encoderKindFromId(o.encoder), std::nullopt, o.width, o.height, o.fps, o.kbps};
    if (!encoder->configure(source->device(), config, &error)) {
        std::fprintf(stderr, "encoder: %s\n", error.c_str());
        return 1;
    }
    std::ofstream file(o.record, std::ios::binary);
    std::vector<double> delivery, encode, total;
    std::size_t bytes = 0, halfBytes = 0;
    int frames = 0, changed = 0, keyframes = 0, halfFrames = 0, dropped = 0;
    const std::uint64_t interval = 1'000'000 / static_cast<std::uint64_t>(o.fps);
    const std::uint64_t start = host::qpcNowUs(), cpu = processCpuUs();
    const std::uint64_t end = start + static_cast<std::uint64_t>(o.seconds) * 1'000'000;
    std::uint64_t slot = 0, lastIdrRequest = start;
    bool stepped = false;
    while (host::qpcNowUs() < end) {
        // The pacing of the session: not before an interval has passed, then a new picture at once.
        if (slot) {
            const std::uint64_t now = host::qpcNowUs();
            if (slot + interval > now + 2'000) usleep(static_cast<useconds_t>(slot + interval - 2'000 - now));
        }
        const std::uint64_t due = slot + interval, now = host::qpcNowUs();
        const int timeoutMs = slot == 0 ? 50 : now < due ? static_cast<int>((due - now + 500) / 1000) : 0;
        const auto frame = source->acquire(timeoutMs);
        if (!frame) continue;
        if (slot && !frame->changed && host::qpcNowUs() + 1'000 < due) continue;
        const std::uint64_t acquired = host::qpcNowUs();
        slot = slot != 0 && acquired < due + interval / 4 ? due : acquired;
        if (o.idrEveryMs && acquired - lastIdrRequest >= static_cast<std::uint64_t>(o.idrEveryMs) * 1000) {
            encoder->requestIdr();
            lastIdrRequest = acquired;
        }
        if (o.bitrateStep && !stepped && acquired - start >= (end - start) / 2) {
            stepped = true;
            encoder->setBitrate(o.bitrateStep);
            halfBytes = bytes;
            halfFrames = frames;
        }
        const int before = frames;
        const bool ok = encoder->encode(*frame, [&](host::EncodedFrame&& out) {
            file.write(reinterpret_cast<const char*>(out.annexB.data()),
                       static_cast<std::streamsize>(out.annexB.size()));
            bytes += out.annexB.size();
            ++frames;
            keyframes += out.keyframe;
            encode.push_back(static_cast<double>(out.encodedUs - acquired) / 1000);
            if (frame->changed) {
                ++changed;
                delivery.push_back(static_cast<double>(acquired - out.captureUs) / 1000);
                total.push_back(static_cast<double>(out.encodedUs - out.captureUs) / 1000);
            }
        });
        if (ok && frames == before) ++dropped;
        if (!ok) {
            std::fprintf(stderr, "encoding failed\n");
            return 1;
        }
    }
    const double seconds = static_cast<double>(host::qpcNowUs() - start) / 1e6;
    const double cpuPercent = static_cast<double>(processCpuUs() - cpu) / (seconds * 1e6) /
                              static_cast<double>(NSProcessInfo.processInfo.activeProcessorCount) * 100;
    std::printf("%s: %d frames (%.1f fps), %d changed, %d dropped by rate control, %d keyframes, %.0f kbps, process CPU "
                "%.1f%% of the machine\n",
                codec::toId(encoder->active()).data(), frames, frames / seconds, changed, dropped, keyframes,
                static_cast<double>(bytes) * 8 / seconds / 1000, cpuPercent);
    if (stepped && frames > halfFrames)
        std::printf("  after the step to %d kbps: %.0f kbps\n", o.bitrateStep,
                    static_cast<double>(bytes - halfBytes) * 8 / (seconds / 2) / 1000);
    percentiles("capture to acquire", delivery);
    percentiles("acquire to encoded", encode);
    percentiles("capture to encoded", total);
    return 0;
}

int run(const Options& o) {
    if (o.list) list();
    if (o.record.empty() && o.virtualWidth == 0) return 0;

    std::unique_ptr<host::IVirtualDisplayBackend> backend;
    std::wstring target;
    if (o.virtualWidth) {
        backend = host::createCgVirtualBackend();
        for (int slot = 0; slot < (o.virtualBoth ? 2 : 1); ++slot) {
            std::string error;
            const std::uint64_t before = host::qpcNowUs();
            const auto screen =
                backend->add(slot, o.virtualWidth, o.virtualHeight, host::refreshFor(o.fps), &error);
            if (!screen) {
                std::fprintf(stderr, "virtual screen %d: %s\n", slot, error.c_str());
                return 1;
            }
            std::printf("virtual screen %d: display %s %dx%d@%d at (%d,%d), added in %.0f ms\n", slot,
                        utf8(screen->deviceName).c_str(), screen->width, screen->height, screen->refreshHz,
                        screen->rect.left, screen->rect.top, static_cast<double>(host::qpcNowUs() - before) / 1000);
            if (slot == 0) target = screen->deviceName;
        }
    }
    int result = 0;
    if (!o.record.empty()) {
        const auto outputs = host::enumerateOutputs();
        const host::OutputInfo* chosen = nullptr;
        for (std::size_t i = 0; i < outputs.size(); ++i) {
            if (!target.empty() ? outputs[i].deviceName == target
                : o.output >= 0 ? static_cast<int>(i) == o.output
                                : outputs[i].primary)
                chosen = &outputs[i];
        }
        if (!chosen) {
            std::fprintf(stderr, "no such output\n");
            result = 1;
        } else {
            NSWindow* window = nil;
            if (o.animate && !target.empty())
                window = animateOn(static_cast<CGDirectDisplayID>(std::wcstoul(target.c_str(), nullptr, 10)));
            result = record(o, *chosen);
            if (window)
                dispatch_sync(dispatch_get_main_queue(), ^{
                    [window orderOut:nil];
                });
        }
    }
    if (backend) {
        const std::uint64_t before = host::qpcNowUs();
        backend->removeAll();
        std::printf("virtual screens removed in %.0f ms\n", static_cast<double>(host::qpcNowUs() - before) / 1000);
    }
    return result;
}

}  // namespace

int main(int argc, const char** argv) {
    @autoreleasepool {
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        const auto options = parse(argc, argv);
        if (!options) return usage();
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        int result = 1;
        std::thread worker([&] {
            @autoreleasepool {
                result = run(*options);
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                [NSApp stop:nil];
                // stop: takes effect with the next event.
                [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                                    location:NSZeroPoint
                                               modifierFlags:0
                                                   timestamp:0
                                                windowNumber:0
                                                     context:nil
                                                     subtype:0
                                                       data1:0
                                                       data2:0]
                         atStart:YES];
            });
        });
        [NSApp run];
        worker.join();
        return result;
    }
}
