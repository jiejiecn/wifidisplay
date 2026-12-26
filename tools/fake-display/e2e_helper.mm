// SPDX-License-Identifier: GPL-3.0-only
// The screen side of tools/e2e-macos.sh.
//
//   wifidisplay-e2e-helper displays            one line per online display; "virtual" marks the Host's screens
//   wifidisplay-e2e-helper locked              0 when the session is locked: the lock screen covers every window then
//   wifidisplay-e2e-helper animate             moving pictures in borderless windows, on the Host's virtual screens
//                                     only, until SIGTERM
//   wifidisplay-e2e-helper colors <png>        the share of the picture that has the background of screen 1 and 2
//   wifidisplay-e2e-helper discover <name=state>...   looks for displays as the Host does (ed::net::MdnsBrowser); 0
//                                     when every named one is there in that state within 5 s
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "ed/net/mdns.h"

namespace {

// host-macos/core/src/virtual_display_mac.mm: vendor "ED", serial number = slot + 1.
constexpr std::uint32_t kVendor = 0x4544;
constexpr int kColors[2][3] = {{200, 40, 160}, {30, 150, 90}};

bool isOurs(CGDirectDisplayID id) { return CGDisplayVendorNumber(id) == kVendor; }

int listDisplays() {
    CGDirectDisplayID ids[32];
    std::uint32_t count = 0;
    if (CGGetOnlineDisplayList(32, ids, &count) != kCGErrorSuccess) return 1;
    for (std::uint32_t i = 0; i < count; ++i) {
        const CGRect r = CGDisplayBounds(ids[i]);
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(ids[i]);
        std::printf("%s id=%u at=%g,%g size=%gx%g pixels=%zux%zu hz=%g main=%d mirrorOf=%u\n",
                    isOurs(ids[i]) ? "virtual" : "physical", ids[i], r.origin.x, r.origin.y, r.size.width,
                    r.size.height, mode ? CGDisplayModeGetPixelWidth(mode) : 0,
                    mode ? CGDisplayModeGetPixelHeight(mode) : 0, mode ? CGDisplayModeGetRefreshRate(mode) : 0.0,
                    CGDisplayIsMain(ids[i]) ? 1 : 0, CGDisplayMirrorsDisplay(ids[i]));
        if (mode) CGDisplayModeRelease(mode);
    }
    return 0;
}

bool locked() {
    NSDictionary* session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return [session[@"CGSSessionScreenIsLocked"] boolValue];
}

int colors(const char* path) {
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
    CGImageSourceRef source = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    if (source) CFRelease(source);
    if (!image) return 1;
    const std::size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    std::vector<std::uint8_t> pixels(width * height * 4);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixels.data(), width, height, 8, width * 4, space,
                                                 static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)), image);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    CGImageRelease(image);
    double share[2] = {};
    for (int screen = 0; screen < 2; ++screen) {
        std::size_t matching = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4) {
            bool close = true;
            // Wide: the picture went through colour conversion and video coding.
            for (std::size_t c = 0; c < 3; ++c) close = close && std::abs(pixels[i + c] - kColors[screen][c]) < 45;
            matching += close;
        }
        share[screen] = static_cast<double>(matching) / static_cast<double>(width * height);
    }
    std::printf("%zux%zu %.3f %.3f\n", width, height, share[0], share[1]);
    return 0;
}

int discover(const std::vector<std::string>& wanted) {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<ed::net::DiscoveredDevice> found;
    const auto all = [&] {
        for (const std::string& want : wanted) {
            bool there = false;
            for (const auto& d : found)
                there = there || d.info.name + "=" + ed::discovery::toString(d.info.state) == want;
            if (!there) return false;
        }
        return true;
    };
    ed::net::MdnsBrowser browser;
    browser.start([&](const std::vector<ed::net::DiscoveredDevice>& devices) {
        std::lock_guard lock(mutex);
        found = devices;
        changed.notify_all();
    });
    browser.setActive(true);
    bool ok = false;
    std::vector<ed::net::DiscoveredDevice> seen;
    {
        std::unique_lock lock(mutex);
        ok = changed.wait_for(lock, std::chrono::seconds(5), all);
        seen = found;
    }
    browser.stop();
    for (const auto& d : seen)
        std::printf("%s state=%s at=%s\n", d.info.name.c_str(), ed::discovery::toString(d.info.state),
                    d.endpoint.toString().c_str());
    if (!ok && !browser.lastError().empty()) std::printf("browser: %s\n", browser.lastError().c_str());
    return ok ? 0 : 1;
}

}  // namespace

@interface EDAnimator : NSObject <NSApplicationDelegate>
@end

@implementation EDAnimator {
    NSMutableDictionary<NSNumber*, NSWindow*>* _windows;  // by display
    NSDate* _quietUntil;
}

static void reconfigured(CGDirectDisplayID, CGDisplayChangeSummaryFlags flags, void* context) {
    // A window of a screen that goes away would be moved onto a physical one: all go before any change.
    if (flags & kCGDisplayBeginConfigurationFlag) [(__bridge EDAnimator*)context hideAll];
}

- (void)hideAll {
    for (NSWindow* window in _windows.allValues) [window orderOut:nil];
    [_windows removeAllObjects];
    _quietUntil = [NSDate dateWithTimeIntervalSinceNow:0.4];
}

- (void)applicationDidFinishLaunching:(NSNotification*)note {
    _windows = [NSMutableDictionary dictionary];
    CGDisplayRegisterReconfigurationCallback(reconfigured, (__bridge void*)self);
    [NSTimer scheduledTimerWithTimeInterval:0.2
                                     target:self
                                   selector:@selector(place)
                                   userInfo:nil
                                    repeats:YES];
}

- (void)place {
    if (_quietUntil.timeIntervalSinceNow > 0) return;
    NSMutableSet<NSNumber*>* present = [NSMutableSet set];
    for (NSScreen* screen in NSScreen.screens) {
        NSNumber* number = screen.deviceDescription[@"NSScreenNumber"];
        const CGDirectDisplayID id = number.unsignedIntValue;
        if (!isOurs(id) || CGDisplayMirrorsDisplay(id) != kCGNullDirectDisplay || screen.frame.size.width <= 1)
            continue;
        [present addObject:number];
        NSWindow* window = _windows[number];
        if (window && NSEqualRects(window.frame, screen.frame)) continue;
        [window orderOut:nil];
        _windows[number] = [self windowOn:screen color:(CGDisplaySerialNumber(id) == 1 ? 0 : 1)];
    }
    for (NSNumber* number in _windows.allKeys) {
        if ([present containsObject:number]) continue;
        [_windows[number] orderOut:nil];
        [_windows removeObjectForKey:number];
    }
}

- (NSWindow*)windowOn:(NSScreen*)screen color:(int)index {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:screen.frame
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    window.releasedWhenClosed = NO;
    window.level = NSStatusWindowLevel + 1;
    window.ignoresMouseEvents = YES;
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    NSView* view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, screen.frame.size.width, screen.frame.size.height)];
    view.wantsLayer = YES;
    const int* c = kColors[index];
    view.layer.backgroundColor =
        [NSColor colorWithSRGBRed:c[0] / 255.0 green:c[1] / 255.0 blue:c[2] / 255.0 alpha:1].CGColor;
    // Core Animation moves it on every refresh of the screen, without work here.
    CALayer* block = [CALayer layer];
    block.frame = CGRectMake(0, screen.frame.size.height / 2 - 150, 300, 300);
    block.backgroundColor = NSColor.whiteColor.CGColor;
    CABasicAnimation* move = [CABasicAnimation animationWithKeyPath:@"position.x"];
    move.fromValue = @150;
    move.toValue = @(screen.frame.size.width - 150);
    move.duration = 1.5;
    move.autoreverses = YES;
    move.repeatCount = HUGE_VALF;
    [block addAnimation:move forKey:@"move"];
    [view.layer addSublayer:block];
    window.contentView = view;
    [window setFrame:screen.frame display:YES];
    [window orderFrontRegardless];
    return window;
}

@end

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        const char* command = argc > 1 ? argv[1] : "";
        if (std::strcmp(command, "displays") == 0) return listDisplays();
        if (std::strcmp(command, "locked") == 0) return locked() ? 0 : 1;
        if (std::strcmp(command, "colors") == 0 && argc > 2) return colors(argv[2]);
        if (std::strcmp(command, "discover") == 0 && argc > 2) return discover({argv + 2, argv + argc});
        if (std::strcmp(command, "animate") != 0) {
            std::fputs("usage: wifidisplay-e2e-helper displays | locked | animate | colors <png> | discover <name=state>...\n", stderr);
            return 2;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        EDAnimator* animator = [EDAnimator new];
        NSApp.delegate = animator;
        [NSApp run];
        return 0;
    }
}
